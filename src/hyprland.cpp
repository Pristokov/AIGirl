// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "hyprland.hpp"
#include "platform.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <unordered_map>
#ifdef _WIN32
#include <dwmapi.h>
#elif defined(__APPLE__)
#include "platform/macos/macos_desktop.hpp"
#include <unistd.h>
#else
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif
#ifdef AIGIRL_HAS_XCB
#include <xcb/randr.h>
#include <xcb/xcb.h>
#endif
#ifdef AIGIRL_HAS_DBUS
#include <dbus/dbus.h>
#endif
#include <nlohmann/json.hpp>

namespace aigirl {
namespace {

std::string lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

std::string upper_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    return s;
}

bool is_own_window(const HyprWindowInfo& w) {
#ifndef _WIN32
    if (w.pid > 0 && w.pid == getpid()) return true;
#endif
    const auto cls = lower_ascii(w.wm_class);
    const auto init_cls = lower_ascii(w.initial_class);
    const auto title = lower_ascii(w.title);
    return cls == "aigirl" || cls == "ai-girl" || cls == "codexgirl" || cls == "agygirl" ||
           init_cls == "aigirl" || init_cls == "ai-girl" ||
           title == "aigirl" || title == "aigirl companion" ||
           title == "aigirl — лимиты" || title == "aigirl — второй маскот" ||
           title == "aigirl — лимиты второго маскота" ||
           title == "codexgirl" || title == "agygirl";
}

HyprWindowInfo parse_window_json(const nlohmann::json& j) {
    HyprWindowInfo info;
    info.address = j.value("address", "");
    info.wm_class = j.value("class", "");
    info.initial_class = j.value("initialClass", "");
    info.title = j.value("title", "");
    info.pid = static_cast<pid_t>(j.value("pid", 0));
    info.monitor_id = j.value("monitor", -1);
    if (j.contains("workspace") && j["workspace"].is_object()) {
        info.workspace_id = j["workspace"].value("id", -1);
    }
    info.mapped = j.value("mapped", true);
    info.hidden = j.value("hidden", false);
    return info;
}

std::string json_opt_string(const nlohmann::json& obj, const char* key) {
    if (!obj.is_object() || !obj.contains(key)) return {};
    const auto& v = obj[key];
    return v.is_string() ? v.get<std::string>() : std::string{};
}

int64_t json_opt_int64(const nlohmann::json& obj, const char* key, int64_t fallback = -1) {
    if (!obj.is_object() || !obj.contains(key)) return fallback;
    const auto& v = obj[key];
    if (v.is_number_integer()) return v.get<int64_t>();
    if (v.is_number_unsigned()) return static_cast<int64_t>(v.get<uint64_t>());
    return fallback;
}

std::string lua_quote(std::string_view text) {
    std::string out;
    out.reserve(text.size() + 2);
    out.push_back('"');
    static constexpr char hex[] = "0123456789ABCDEF";
    for (unsigned char c : text) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"': out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20 || c == 0x7f) {
                    out += "\\x";
                    out.push_back(hex[c >> 4]);
                    out.push_back(hex[c & 0x0f]);
                } else {
                    out.push_back(static_cast<char>(c));
                }
                break;
        }
    }
    out.push_back('"');
    return out;
}

std::string escape_hypr_arg(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        if (c == '#') out += "##";
        else out.push_back(c);
    }
    return out;
}

double monotonic_sec() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

constexpr unsigned kModSuper = 64;
constexpr unsigned kModCtrl = 4;
constexpr unsigned kModAlt = 8;
constexpr unsigned kModShift = 1;

} // namespace

std::string HyprlandIPC::compositor_name() const {
    switch (kind_) {
        case CompositorKind::Hyprland: return "Hyprland";
        case CompositorKind::Niri: return "Niri";
        case CompositorKind::Sway: return "Sway";
        case CompositorKind::KWin: return x11_session_ ? "KDE Plasma (X11)" : "KDE Plasma";
        case CompositorKind::Gnome: return x11_session_ ? "GNOME (X11)" : "GNOME";
        case CompositorKind::X11: return "X11";
        case CompositorKind::Win32: return "Windows";
        case CompositorKind::MacOS: return "macOS";
        case CompositorKind::Unknown: return "Wayland";
    }
    return "Wayland";
}

bool HyprlandIPC::parse_hotkey_combination(const std::string& raw, PanelBinding& out, std::string& error) {
    out = {};
    error.clear();
    if (raw.find_first_not_of(" \t") == std::string::npos) {
        return true;
    }

    constexpr std::array<std::pair<std::string_view, unsigned>, 13> masks{{
        {"SUPER", kModSuper}, {"META", kModSuper}, {"MOD4", kModSuper}, {"LOGO", kModSuper}, {"WIN", kModSuper},
        {"CMD", kModSuper}, {"COMMAND", kModSuper},
        {"CTRL", kModCtrl}, {"CONTROL", kModCtrl},
        {"ALT", kModAlt}, {"OPT", kModAlt}, {"OPTION", kModAlt},
        {"SHIFT", kModShift}
    }};

    std::string input = upper_ascii(raw);
    input.erase(std::remove_if(input.begin(), input.end(), [](unsigned char value) {
        return std::isspace(value);
    }), input.end());

    size_t index = 0;
    while ((index = input.find('+')) != std::string::npos) {
        const auto token = input.substr(0, index);
        const auto it = std::find_if(masks.begin(), masks.end(), [&](auto item) { return item.first == token; });
        if (it == masks.end() || (out.modifiers & it->second)) {
            error = "Формат клавиши: SUPER + SHIFT + G.";
            return false;
        }
        out.modifiers |= it->second;
        input.erase(0, index + 1);
    }

    static const std::regex key_re(R"(^([A-Z0-9]|F([1-9]|1[0-9]|2[0-4]))$)");
    if (!out.modifiers || !std::regex_match(input, key_re)) {
        error = "Укажите модификатор и букву, цифру или F1–F24.";
        return false;
    }

    out.key = input;
    constexpr std::array<std::pair<const char*, unsigned>, 4> labels{{
        {"SUPER", kModSuper}, {"CTRL", kModCtrl}, {"ALT", kModAlt}, {"SHIFT", kModShift}
    }};
    for (auto [modifier, mask] : labels) {
        if (out.modifiers & mask) {
            out.combination += std::string(modifier) + " + ";
        }
    }
    out.combination += out.key;
    return true;
}

std::string HyprlandIPC::to_xdg_portal_trigger(const PanelBinding& binding) {
    if (binding.key.empty() || !binding.modifiers) return {};
    std::string out;
    auto add_mod = [&](unsigned mask, const char* name) {
        if (binding.modifiers & mask) {
            if (!out.empty()) out.push_back('+');
            out += name;
        }
    };
    add_mod(kModCtrl, "CTRL");
    add_mod(kModAlt, "ALT");
    add_mod(kModShift, "SHIFT");
    add_mod(kModSuper, "LOGO");
    if (!out.empty()) out.push_back('+');
    if (binding.key.size() == 1 && binding.key[0] >= 'A' && binding.key[0] <= 'Z') {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(binding.key[0]))));
    } else {
        out += binding.key;
    }
    return out;
}

std::string HyprlandIPC::to_sway_hotkey(const PanelBinding& binding) {
    if (binding.key.empty() || !binding.modifiers) return {};
    std::string out;
    auto add_mod = [&](unsigned mask, const char* name) {
        if (binding.modifiers & mask) {
            if (!out.empty()) out.push_back('+');
            out += name;
        }
    };
    add_mod(kModSuper, "Mod4");
    add_mod(kModCtrl, "Control");
    add_mod(kModAlt, "Mod1");
    add_mod(kModShift, "Shift");
    if (!out.empty()) out.push_back('+');
    if (binding.key.size() == 1 && binding.key[0] >= 'A' && binding.key[0] <= 'Z') {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(binding.key[0]))));
    } else {
        out += binding.key;
    }
    return out;
}

std::string HyprlandIPC::to_niri_hotkey(const PanelBinding& binding) {
    if (binding.key.empty() || !binding.modifiers) return {};
    std::string out;
    auto add_mod = [&](unsigned mask, const char* name) {
        if (binding.modifiers & mask) {
            if (!out.empty()) out.push_back('+');
            out += name;
        }
    };
    add_mod(kModSuper, "Mod");
    add_mod(kModCtrl, "Ctrl");
    add_mod(kModAlt, "Alt");
    add_mod(kModShift, "Shift");
    if (!out.empty()) out.push_back('+');
    out += binding.key;
    return out;
}

#ifdef _WIN32
namespace {

constexpr int kWinPanelHotkeyId = 0x4147; // "AG"

struct WinMonitorEnumData {
    std::vector<HyprMonitorInfo> monitors;
    HMONITOR active_mon{nullptr};
};

BOOL CALLBACK enum_monitors_proc(HMONITOR hmon, HDC, LPRECT, LPARAM lparam) {
    auto* data = reinterpret_cast<WinMonitorEnumData*>(lparam);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hmon, &mi)) return TRUE;
    HyprMonitorInfo info;
    info.id = static_cast<int>(data->monitors.size());
    info.name = wide_to_utf8(mi.szDevice);
    info.x = mi.rcMonitor.left;
    info.y = mi.rcMonitor.top;
    info.width = mi.rcMonitor.right - mi.rcMonitor.left;
    info.height = mi.rcMonitor.bottom - mi.rcMonitor.top;
    info.focused = data->active_mon ? (hmon == data->active_mon) : ((mi.dwFlags & MONITORINFOF_PRIMARY) != 0);
    data->monitors.push_back(std::move(info));
    return TRUE;
}

int monitor_index_for_hwnd(HWND hwnd, const std::vector<HyprMonitorInfo>& mons) {
    HMONITOR hmon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (hmon && GetMonitorInfoW(hmon, &mi)) {
        const std::string name = wide_to_utf8(mi.szDevice);
        for (const auto& m : mons) {
            if (m.name == name) return m.id;
        }
    }
    return 0;
}

std::string process_exe_stem(DWORD pid) {
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hp) return "";
    std::wstring buf(1024, L'\0');
    DWORD len = static_cast<DWORD>(buf.size());
    std::string out;
    if (QueryFullProcessImageNameW(hp, 0, buf.data(), &len)) {
        buf.resize(len);
        out = std::filesystem::path(buf).stem().string();
        if (out.empty()) out = wide_to_utf8(std::filesystem::path(buf).stem().wstring());
    }
    CloseHandle(hp);
    return out;
}

bool fill_window_info(HWND hwnd, const std::vector<HyprMonitorInfo>& mons, HyprWindowInfo& info) {
    if (!hwnd || !IsWindowVisible(hwnd)) return false;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked != 0) {
        return false;
    }
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == 0 || pid == GetCurrentProcessId()) return false;

    wchar_t title_buf[512]{};
    const int title_len = GetWindowTextW(hwnd, title_buf, 512);
    wchar_t class_buf[256]{};
    const int class_len = GetClassNameW(hwnd, class_buf, 256);
    if (title_len <= 0 && class_len <= 0) return false;

    std::string exe_stem = process_exe_stem(pid);
    std::string win_class = class_len > 0 ? wide_to_utf8(std::wstring(class_buf, static_cast<size_t>(class_len))) : "";
    std::ostringstream addr;
    addr << "0x" << std::hex << reinterpret_cast<uintptr_t>(hwnd);
    info.address = addr.str();
    info.wm_class = !exe_stem.empty() ? exe_stem : win_class;
    info.initial_class = win_class;
    info.title = title_len > 0 ? wide_to_utf8(std::wstring(title_buf, static_cast<size_t>(title_len))) : "";
    info.pid = static_cast<pid_t>(pid);
    info.monitor_id = monitor_index_for_hwnd(hwnd, mons);
    info.mapped = true;
    info.hidden = IsIconic(hwnd) != 0;
    return !info.wm_class.empty();
}

UINT vk_for_key_token(const std::string& token) {
    if (token.size() == 1) {
        const char ch = token[0];
        if ((ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9')) return static_cast<UINT>(ch);
    }
    if (token.size() >= 2 && token[0] == 'F') {
        const int num = std::atoi(token.c_str() + 1);
        if (num >= 1 && num <= 24) return static_cast<UINT>(VK_F1 + (num - 1));
    }
    return 0;
}

} // namespace

HyprlandIPC::HyprlandIPC() : kind_(CompositorKind::Win32), socket_path_("win32") {}

bool HyprlandIPC::available() const { return true; }
bool HyprlandIPC::supports_cursor_pos() const { return true; }
bool HyprlandIPC::supports_panel_blur() const { return false; }
bool HyprlandIPC::supports_panel_dim() const { return false; }
bool HyprlandIPC::supports_panel_window_rule() const { return false; }
bool HyprlandIPC::supports_native_hotkey() const { return true; }

std::optional<std::string> HyprlandIPC::query_socket(const std::string&) const { return std::nullopt; }
std::optional<std::string> HyprlandIPC::query_niri(const std::string&) const { return std::nullopt; }
std::optional<std::string> HyprlandIPC::query_sway(uint32_t, const std::string&) const { return std::nullopt; }
std::optional<std::string> HyprlandIPC::query_gnome_windows_dbus() const { return std::nullopt; }
bool HyprlandIPC::probe_gnome_windows_dbus() const { return false; }

std::optional<std::pair<int, int>> HyprlandIPC::get_cursor_pos() const {
    POINT pt{};
    if (GetCursorPos(&pt)) return std::make_pair(static_cast<int>(pt.x), static_cast<int>(pt.y));
    return std::nullopt;
}

std::vector<HyprMonitorInfo> HyprlandIPC::list_monitors() const {
    WinMonitorEnumData data;
    if (HWND fg = GetForegroundWindow()) {
        data.active_mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    }
    EnumDisplayMonitors(nullptr, nullptr, enum_monitors_proc, reinterpret_cast<LPARAM>(&data));
    return data.monitors;
}

std::pair<int, int> HyprlandIPC::get_primary_monitor_size() const {
    const auto mons = list_monitors();
    for (const auto& mon : mons) {
        if (mon.focused && mon.width > 0 && mon.height > 0) return {mon.width, mon.height};
    }
    if (!mons.empty() && mons.front().width > 0 && mons.front().height > 0) {
        return {mons.front().width, mons.front().height};
    }
    return {GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
}

std::optional<HyprWindowInfo> HyprlandIPC::get_active_window() const {
    HWND fg = GetForegroundWindow();
    if (!fg) return std::nullopt;
    const auto mons = list_monitors();
    HyprWindowInfo info;
    if (!fill_window_info(fg, mons, info) || is_own_window(info)) return std::nullopt;
    return info;
}

std::vector<HyprWindowInfo> HyprlandIPC::list_windows() const {
    struct EnumCtx {
        std::vector<HyprMonitorInfo> mons;
        std::vector<HyprWindowInfo> out;
    } ctx{list_monitors(), {}};
    EnumWindows(+[](HWND hwnd, LPARAM lparam) -> BOOL {
        auto* c = reinterpret_cast<EnumCtx*>(lparam);
        if (GetWindow(hwnd, GW_OWNER) != nullptr) return TRUE;
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (ex & WS_EX_TOOLWINDOW) return TRUE;
        HyprWindowInfo info;
        if (fill_window_info(hwnd, c->mons, info) && !is_own_window(info)) {
            c->out.push_back(std::move(info));
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.out;
}

std::optional<HyprWindowInfo> HyprlandIPC::find_window(const WindowBinding& binding) const {
    if (binding.empty()) return std::nullopt;
    const auto windows = list_windows();
    if (!binding.address.empty()) {
        for (const auto& w : windows) {
            if (w.address == binding.address) return w;
        }
    }
    const auto want_cls = lower_ascii(binding.wm_class);
    const auto want_init = lower_ascii(binding.initial_class);
    const auto want_title = lower_ascii(binding.title_hint);
    std::optional<HyprWindowInfo> fallback;
    for (const auto& w : windows) {
        const auto cls = lower_ascii(w.wm_class);
        const auto init = lower_ascii(w.initial_class);
        const bool class_match = (!want_cls.empty() && (cls == want_cls || init == want_cls)) ||
                                 (!want_init.empty() && (cls == want_init || init == want_init));
        if (!class_match) continue;
        if (!want_title.empty() &&
            lower_ascii(w.title).find(want_title.substr(0, std::min<size_t>(16, want_title.size()))) != std::string::npos) {
            return w;
        }
        if (!fallback) fallback = w;
    }
    return fallback;
}

std::string HyprlandIPC::install_panel_binding(const std::string& raw, const std::string& command, PanelBinding& binding) const {
    PanelBinding next;
    if (raw.find_first_not_of(" \t") == std::string::npos) {
        remove_panel_binding(binding);
        binding = {};
        return "Горячая клавиша отключена.";
    }
    constexpr std::array<std::pair<std::string_view, UINT>, 5> masks{{
        {"SUPER", MOD_WIN}, {"WIN", MOD_WIN}, {"CTRL", MOD_CONTROL}, {"ALT", MOD_ALT}, {"SHIFT", MOD_SHIFT}
    }};
    std::string input = upper_ascii(raw);
    input.erase(std::remove_if(input.begin(), input.end(), [](unsigned char v) { return std::isspace(v); }), input.end());
    size_t index = 0;
    while ((index = input.find('+')) != std::string::npos) {
        const auto token = input.substr(0, index);
        const auto it = std::find_if(masks.begin(), masks.end(), [&](auto item) { return item.first == token; });
        if (it == masks.end() || (next.modifiers & it->second)) return "Формат клавиши: CTRL + SHIFT + G или SUPER + SHIFT + G.";
        next.modifiers |= it->second;
        input.erase(0, index + 1);
    }
    const UINT vk = vk_for_key_token(input);
    if (!next.modifiers || vk == 0) return "Укажите модификатор и букву, цифру или F1–F24.";
    next.key = input;
    next.command = command;
    constexpr std::array<std::pair<const char*, UINT>, 4> labels{{
        {"SUPER", MOD_WIN}, {"CTRL", MOD_CONTROL}, {"ALT", MOD_ALT}, {"SHIFT", MOD_SHIFT}
    }};
    for (auto [lbl, mask] : labels) {
        if (next.modifiers & mask) next.combination += std::string(lbl) + " + ";
    }
    next.combination += next.key;

    remove_panel_binding(binding);
    if (!RegisterHotKey(nullptr, kWinPanelHotkeyId, static_cast<UINT>(next.modifiers) | MOD_NOREPEAT, vk)) {
        return "Сочетание уже занято в Windows.";
    }
    binding = std::move(next);
    return "Горячая клавиша активна · " + binding.combination;
}

void HyprlandIPC::remove_panel_binding(const PanelBinding& binding) const {
    if (binding.key.empty()) return;
    UnregisterHotKey(nullptr, kWinPanelHotkeyId);
}

bool HyprlandIPC::set_panel_blur(bool) const { return false; }
bool HyprlandIPC::set_panel_window_rule(bool, bool, bool) const { return false; }
bool HyprlandIPC::float_panel_window() const { return false; }

int HyprlandIPC::open_events() const { return -1; }

bool HyprlandIPC::poll_hotkey_triggered() const {
    MSG msg{};
    bool hit = false;
    while (PeekMessageW(&msg, nullptr, WM_HOTKEY, WM_HOTKEY, PM_REMOVE)) {
        if (msg.wParam == static_cast<WPARAM>(kWinPanelHotkeyId)) hit = true;
    }
    return hit;
}

#elif defined(__APPLE__)

HyprlandIPC::HyprlandIPC() : kind_(CompositorKind::MacOS), socket_path_("macos") {}

bool HyprlandIPC::available() const { return true; }
bool HyprlandIPC::supports_cursor_pos() const { return true; }
bool HyprlandIPC::supports_panel_blur() const { return false; }
bool HyprlandIPC::supports_panel_dim() const { return false; }
bool HyprlandIPC::supports_panel_window_rule() const { return false; }
bool HyprlandIPC::supports_native_hotkey() const { return true; }

std::optional<std::string> HyprlandIPC::query_socket(const std::string&) const { return std::nullopt; }
std::optional<std::string> HyprlandIPC::query_niri(const std::string&) const { return std::nullopt; }
std::optional<std::string> HyprlandIPC::query_sway(uint32_t, const std::string&) const { return std::nullopt; }
std::optional<std::string> HyprlandIPC::query_gnome_windows_dbus() const { return std::nullopt; }
bool HyprlandIPC::probe_gnome_windows_dbus() const { return false; }

std::optional<std::pair<int, int>> HyprlandIPC::get_cursor_pos() const {
    return macos_get_cursor_pos();
}

std::vector<HyprMonitorInfo> HyprlandIPC::list_monitors() const {
    return macos_list_monitors();
}

std::pair<int, int> HyprlandIPC::get_primary_monitor_size() const {
    const auto mons = list_monitors();
    for (const auto& mon : mons) {
        if (mon.focused && mon.width > 0 && mon.height > 0) return {mon.width, mon.height};
    }
    if (!mons.empty() && mons.front().width > 0 && mons.front().height > 0) {
        return {mons.front().width, mons.front().height};
    }
    return {1440, 900};
}

std::optional<HyprWindowInfo> HyprlandIPC::get_active_window() const {
    auto active = macos_get_active_window();
    if (active && is_own_window(*active)) return std::nullopt;
    return active;
}

std::vector<HyprWindowInfo> HyprlandIPC::list_windows() const {
    auto wins = macos_list_windows();
    wins.erase(std::remove_if(wins.begin(), wins.end(), [](const HyprWindowInfo& w) {
        return is_own_window(w);
    }), wins.end());
    return wins;
}

std::optional<HyprWindowInfo> HyprlandIPC::find_window(const WindowBinding& binding) const {
    if (binding.empty()) return std::nullopt;
    const auto windows = list_windows();
    if (!binding.address.empty()) {
        for (const auto& w : windows) {
            if (w.address == binding.address) return w;
        }
    }
    const auto want_cls = lower_ascii(binding.wm_class);
    const auto want_init = lower_ascii(binding.initial_class);
    const auto want_title = lower_ascii(binding.title_hint);
    std::optional<HyprWindowInfo> fallback;
    for (const auto& w : windows) {
        const auto cls = lower_ascii(w.wm_class);
        const auto init = lower_ascii(w.initial_class);
        const bool class_match = (!want_cls.empty() && (cls == want_cls || init == want_cls)) ||
                                 (!want_init.empty() && (cls == want_init || init == want_init));
        if (!class_match) continue;
        if (!want_title.empty() &&
            lower_ascii(w.title).find(want_title.substr(0, std::min<size_t>(16, want_title.size()))) != std::string::npos) {
            return w;
        }
        if (!fallback) fallback = w;
    }
    return fallback;
}

std::string HyprlandIPC::install_panel_binding(const std::string& raw, const std::string& command, PanelBinding& binding) const {
    if (raw.find_first_not_of(" \t") == std::string::npos) {
        remove_panel_binding(binding);
        binding = {};
        return "Горячая клавиша отключена.";
    }
    PanelBinding parsed;
    std::string err;
    if (!parse_hotkey_combination(raw, parsed, err)) {
        return err;
    }
    parsed.command = command;
    if (!macos_install_hotkey(parsed.modifiers, parsed.key, err)) {
        return err;
    }
    binding = std::move(parsed);
    return "Горячая клавиша активна · " + binding.combination;
}

void HyprlandIPC::remove_panel_binding(const PanelBinding& binding) const {
    if (binding.key.empty()) return;
    macos_remove_hotkey();
}

bool HyprlandIPC::set_panel_blur(bool) const { return false; }
bool HyprlandIPC::set_panel_window_rule(bool, bool, bool) const { return false; }
bool HyprlandIPC::float_panel_window() const { return false; }
int HyprlandIPC::open_events() const { return -1; }

bool HyprlandIPC::poll_hotkey_triggered() const {
    return macos_poll_hotkey_triggered();
}

#else

namespace {

bool env_contains_token(const char* env_name, std::string_view needle_lower) {
    const char* raw = std::getenv(env_name);
    if (!raw || !*raw) return false;
    std::string val = lower_ascii(raw);
    size_t start = 0;
    while (start <= val.size()) {
        size_t sep = val.find_first_of(":; ", start);
        if (sep == std::string::npos) sep = val.size();
        const std::string_view token(val.data() + start, sep - start);
        if (!token.empty() && token.find(needle_lower) != std::string_view::npos) {
            return true;
        }
        if (sep >= val.size()) break;
        start = sep + 1;
    }
    return false;
}

bool send_all(int fd, const void* data, size_t len) {
    const auto* ptr = static_cast<const char*>(data);
    size_t sent = 0;
    while (sent < len) {
        const ssize_t n = send(fd, ptr + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        sent += static_cast<size_t>(n);
    }
    return true;
}

bool read_exact(int fd, void* data, size_t len) {
    auto* ptr = static_cast<char*>(data);
    size_t got = 0;
    while (got < len) {
        const ssize_t n = read(fd, ptr + got, len - got);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (n == 0) return false;
        got += static_cast<size_t>(n);
    }
    return true;
}

int connect_unix_socket(const std::string& path, int timeout_ms = 100) {
    if (path.empty()) return -1;
    struct sockaddr_un addr{};
    if (path.size() >= sizeof(addr.sun_path)) return -1;
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;

    struct timeval tv{};
    tv.tv_sec = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.c_str(), sizeof(addr.sun_path) - 1);
    if (connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

// --- Sway i3-IPC helpers ---
constexpr uint32_t kSwayIpcCommand = 0;
constexpr uint32_t kSwayIpcGetOutputs = 3;
constexpr uint32_t kSwayIpcGetTree = 4;

void walk_sway_tree(const nlohmann::json& node,
                    const std::unordered_map<std::string, int>& output_ids,
                    int cur_monitor_id,
                    int cur_workspace_id,
                    std::vector<HyprWindowInfo>& out,
                    std::optional<HyprWindowInfo>& focused_out) {
    if (!node.is_object()) return;

    const std::string type = json_opt_string(node, "type");
    if (type == "output") {
        const std::string name = json_opt_string(node, "name");
        if (name == "__i3") return; // Scratchpad pseudo-output
        if (auto it = output_ids.find(name); it != output_ids.end()) {
            cur_monitor_id = it->second;
        }
    } else if (type == "workspace") {
        const int64_t num = json_opt_int64(node, "num", -1);
        if (num >= 0) cur_workspace_id = static_cast<int>(num);
    }

    if (type == "con" || type == "floating_con") {
        const std::string app_id = json_opt_string(node, "app_id");
        std::string x_class;
        std::string x_instance;
        if (node.contains("window_properties") && node["window_properties"].is_object()) {
            x_class = json_opt_string(node["window_properties"], "class");
            x_instance = json_opt_string(node["window_properties"], "instance");
        }
        const int64_t pid = json_opt_int64(node, "pid", 0);
        const bool has_children = node.contains("nodes") && node["nodes"].is_array() && !node["nodes"].empty();
        if ((!app_id.empty() || !x_class.empty() || !x_instance.empty()) && (pid > 0 || !has_children)) {
            HyprWindowInfo info;
            info.address = "sway:" + std::to_string(json_opt_int64(node, "id", 0));
            info.wm_class = !app_id.empty() ? app_id : (!x_class.empty() ? x_class : x_instance);
            info.initial_class = !x_instance.empty() ? x_instance : info.wm_class;
            info.title = json_opt_string(node, "name");
            info.pid = static_cast<pid_t>(std::max<int64_t>(0, pid));
            info.monitor_id = cur_monitor_id;
            info.workspace_id = cur_workspace_id;
            info.mapped = true;
            info.hidden = !node.value("visible", true);

            if (node.value("focused", false) && !is_own_window(info)) {
                focused_out = info;
            }
            if (!info.wm_class.empty() && !is_own_window(info)) {
                out.push_back(std::move(info));
            }
        }
    }

    for (const char* child_key : {"nodes", "floating_nodes"}) {
        if (node.contains(child_key) && node[child_key].is_array()) {
            for (const auto& child : node[child_key]) {
                walk_sway_tree(child, output_ids, cur_monitor_id, cur_workspace_id, out, focused_out);
            }
        }
    }
}

// --- Niri JSON helpers ---
HyprWindowInfo parse_niri_window(const nlohmann::json& item,
                                 const std::unordered_map<int64_t, std::string>& ws_to_output,
                                 const std::unordered_map<std::string, int>& output_to_mon) {
    HyprWindowInfo info;
    const int64_t id = json_opt_int64(item, "id", 0);
    info.address = "niri:" + std::to_string(id);
    info.wm_class = json_opt_string(item, "app_id");
    info.initial_class = info.wm_class;
    info.title = json_opt_string(item, "title");
    info.pid = static_cast<pid_t>(std::max<int64_t>(0, json_opt_int64(item, "pid", 0)));
    const int64_t ws_id = json_opt_int64(item, "workspace_id", -1);
    info.workspace_id = static_cast<int>(ws_id);
    if (ws_id >= 0) {
        if (auto ws_it = ws_to_output.find(ws_id); ws_it != ws_to_output.end()) {
            if (auto mon_it = output_to_mon.find(ws_it->second); mon_it != output_to_mon.end()) {
                info.monitor_id = mon_it->second;
            }
        }
    }
    info.mapped = true;
    info.hidden = false;
    return info;
}

#ifdef AIGIRL_HAS_XCB
struct XcbConn {
    xcb_connection_t* conn{nullptr};
    xcb_screen_t* screen{nullptr};

    XcbConn() {
        int screen_num = 0;
        conn = xcb_connect(nullptr, &screen_num);
        if (!conn || xcb_connection_has_error(conn)) {
            if (conn) xcb_disconnect(conn);
            conn = nullptr;
            return;
        }
        const xcb_setup_t* setup = xcb_get_setup(conn);
        xcb_screen_iterator_t iter = xcb_setup_roots_iterator(setup);
        for (int i = 0; i < screen_num && iter.rem; ++i) {
            xcb_screen_next(&iter);
        }
        screen = iter.data;
    }

    ~XcbConn() {
        if (conn) xcb_disconnect(conn);
    }

    bool ok() const { return conn && screen; }
};

xcb_atom_t xcb_intern(xcb_connection_t* conn, const char* name) {
    xcb_intern_atom_cookie_t cookie = xcb_intern_atom(conn, 0, static_cast<uint16_t>(std::strlen(name)), name);
    xcb_intern_atom_reply_t* reply = xcb_intern_atom_reply(conn, cookie, nullptr);
    if (!reply) return XCB_ATOM_NONE;
    xcb_atom_t atom = reply->atom;
    std::free(reply);
    return atom;
}

std::string xcb_get_string_prop(xcb_connection_t* conn, xcb_window_t win, xcb_atom_t prop, xcb_atom_t type) {
    if (prop == XCB_ATOM_NONE) return {};
    xcb_get_property_cookie_t cookie = xcb_get_property(conn, 0, win, prop, type, 0, 1024);
    xcb_get_property_reply_t* reply = xcb_get_property_reply(conn, cookie, nullptr);
    if (!reply) return {};
    std::string out;
    const int len = xcb_get_property_value_length(reply);
    if (len > 0) {
        out.assign(static_cast<const char*>(xcb_get_property_value(reply)), static_cast<size_t>(len));
    }
    std::free(reply);
    return out;
}

std::optional<uint32_t> xcb_get_u32_prop(xcb_connection_t* conn, xcb_window_t win, xcb_atom_t prop, xcb_atom_t type) {
    if (prop == XCB_ATOM_NONE) return std::nullopt;
    xcb_get_property_cookie_t cookie = xcb_get_property(conn, 0, win, prop, type, 0, 1);
    xcb_get_property_reply_t* reply = xcb_get_property_reply(conn, cookie, nullptr);
    if (!reply) return std::nullopt;
    std::optional<uint32_t> out;
    if (xcb_get_property_value_length(reply) >= 4) {
        uint32_t val = 0;
        std::memcpy(&val, xcb_get_property_value(reply), sizeof(val));
        out = val;
    }
    std::free(reply);
    return out;
}

std::vector<HyprMonitorInfo> x11_list_monitors_with(xcb_connection_t* conn, xcb_screen_t* screen) {
    std::vector<HyprMonitorInfo> out;
    const xcb_query_extension_reply_t* ext = xcb_get_extension_data(conn, &xcb_randr_id);
    if (ext && ext->present) {
        xcb_randr_get_output_primary_cookie_t prim_c = xcb_randr_get_output_primary(conn, screen->root);
        xcb_randr_get_screen_resources_current_cookie_t res_c =
            xcb_randr_get_screen_resources_current(conn, screen->root);
        xcb_randr_get_output_primary_reply_t* prim_r = xcb_randr_get_output_primary_reply(conn, prim_c, nullptr);
        xcb_randr_output_t primary_out = prim_r ? prim_r->output : XCB_NONE;
        if (prim_r) std::free(prim_r);

        xcb_randr_get_screen_resources_current_reply_t* res =
            xcb_randr_get_screen_resources_current_reply(conn, res_c, nullptr);
        if (res) {
            const int n_outputs = xcb_randr_get_screen_resources_current_outputs_length(res);
            xcb_randr_output_t* outputs = xcb_randr_get_screen_resources_current_outputs(res);
            for (int i = 0; i < n_outputs; ++i) {
                xcb_randr_get_output_info_cookie_t oi_c =
                    xcb_randr_get_output_info(conn, outputs[i], res->config_timestamp);
                xcb_randr_get_output_info_reply_t* oi = xcb_randr_get_output_info_reply(conn, oi_c, nullptr);
                if (!oi) continue;
                if (oi->crtc != XCB_NONE && oi->connection == XCB_RANDR_CONNECTION_CONNECTED) {
                    xcb_randr_get_crtc_info_cookie_t ci_c =
                        xcb_randr_get_crtc_info(conn, oi->crtc, res->config_timestamp);
                    xcb_randr_get_crtc_info_reply_t* ci = xcb_randr_get_crtc_info_reply(conn, ci_c, nullptr);
                    if (ci && ci->width > 0 && ci->height > 0) {
                        HyprMonitorInfo mon;
                        mon.id = static_cast<int>(out.size());
                        const int name_len = xcb_randr_get_output_info_name_length(oi);
                        const uint8_t* name_ptr = xcb_randr_get_output_info_name(oi);
                        if (name_len > 0 && name_ptr) {
                            mon.name.assign(reinterpret_cast<const char*>(name_ptr), static_cast<size_t>(name_len));
                        }
                        mon.x = ci->x;
                        mon.y = ci->y;
                        mon.width = ci->width;
                        mon.height = ci->height;
                        mon.focused = (outputs[i] == primary_out);
                        out.push_back(std::move(mon));
                    }
                    if (ci) std::free(ci);
                }
                std::free(oi);
            }
            std::free(res);
        }
    }
    if (out.empty()) {
        HyprMonitorInfo mon;
        mon.id = 0;
        mon.name = "X11-0";
        mon.x = 0;
        mon.y = 0;
        mon.width = screen->width_in_pixels;
        mon.height = screen->height_in_pixels;
        mon.focused = true;
        out.push_back(std::move(mon));
    }
    return out;
}

int monitor_for_point(int x, int y, const std::vector<HyprMonitorInfo>& mons) {
    for (const auto& m : mons) {
        if (x >= m.x && x < m.x + m.width && y >= m.y && y < m.y + m.height) {
            return m.id;
        }
    }
    return mons.empty() ? -1 : mons.front().id;
}

std::optional<HyprWindowInfo> x11_read_window(xcb_connection_t* conn,
                                              xcb_screen_t* screen,
                                              xcb_window_t win,
                                              xcb_atom_t a_utf8,
                                              xcb_atom_t a_net_wm_name,
                                              xcb_atom_t a_net_wm_pid,
                                              xcb_atom_t a_net_wm_desktop,
                                              xcb_atom_t a_net_wm_state,
                                              xcb_atom_t a_state_hidden,
                                              const std::vector<HyprMonitorInfo>& mons) {
    if (win == XCB_WINDOW_NONE) return std::nullopt;

    const std::string raw_class = xcb_get_string_prop(conn, win, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING);
    std::string instance_name;
    std::string class_name;
    if (!raw_class.empty()) {
        size_t nul = raw_class.find('\0');
        if (nul == std::string::npos) {
            class_name = raw_class;
            instance_name = raw_class;
        } else {
            instance_name = raw_class.substr(0, nul);
            size_t end2 = raw_class.find('\0', nul + 1);
            if (end2 == std::string::npos) end2 = raw_class.size();
            class_name = raw_class.substr(nul + 1, end2 - nul - 1);
            if (class_name.empty()) class_name = instance_name;
        }
    }

    std::string title = xcb_get_string_prop(conn, win, a_net_wm_name, a_utf8);
    if (title.empty()) {
        title = xcb_get_string_prop(conn, win, XCB_ATOM_WM_NAME, XCB_ATOM_STRING);
    }

    if (class_name.empty() && title.empty()) return std::nullopt;

    HyprWindowInfo info;
    std::ostringstream addr;
    addr << "0x" << std::hex << win;
    info.address = addr.str();
    info.wm_class = !class_name.empty() ? class_name : instance_name;
    info.initial_class = !instance_name.empty() ? instance_name : info.wm_class;
    info.title = std::move(title);
    if (auto pid = xcb_get_u32_prop(conn, win, a_net_wm_pid, XCB_ATOM_CARDINAL)) {
        info.pid = static_cast<pid_t>(*pid);
    }
    if (auto desk = xcb_get_u32_prop(conn, win, a_net_wm_desktop, XCB_ATOM_CARDINAL)) {
        info.workspace_id = static_cast<int>(*desk);
    }

    // Check hidden state
    if (a_net_wm_state != XCB_ATOM_NONE && a_state_hidden != XCB_ATOM_NONE) {
        xcb_get_property_cookie_t sc = xcb_get_property(conn, 0, win, a_net_wm_state, XCB_ATOM_ATOM, 0, 32);
        if (xcb_get_property_reply_t* sr = xcb_get_property_reply(conn, sc, nullptr)) {
            const int count = xcb_get_property_value_length(sr) / 4;
            const auto* atoms = static_cast<const xcb_atom_t*>(xcb_get_property_value(sr));
            for (int i = 0; i < count; ++i) {
                if (atoms[i] == a_state_hidden) {
                    info.hidden = true;
                    break;
                }
            }
            std::free(sr);
        }
    }

    // Map window center to monitor
    xcb_get_geometry_cookie_t gc = xcb_get_geometry(conn, win);
    xcb_translate_coordinates_cookie_t tc = xcb_translate_coordinates(conn, win, screen->root, 0, 0);
    xcb_get_geometry_reply_t* gr = xcb_get_geometry_reply(conn, gc, nullptr);
    xcb_translate_coordinates_reply_t* tr = xcb_translate_coordinates_reply(conn, tc, nullptr);
    if (gr && tr) {
        info.monitor_id = monitor_for_point(tr->dst_x + gr->width / 2, tr->dst_y + gr->height / 2, mons);
    }
    if (gr) std::free(gr);
    if (tr) std::free(tr);

    info.mapped = true;
    return info;
}

std::vector<HyprWindowInfo> x11_list_windows() {
    std::vector<HyprWindowInfo> out;
    XcbConn x;
    if (!x.ok()) return out;

    const auto mons = x11_list_monitors_with(x.conn, x.screen);
    const xcb_atom_t a_client_list = xcb_intern(x.conn, "_NET_CLIENT_LIST");
    const xcb_atom_t a_utf8 = xcb_intern(x.conn, "UTF8_STRING");
    const xcb_atom_t a_net_wm_name = xcb_intern(x.conn, "_NET_WM_NAME");
    const xcb_atom_t a_net_wm_pid = xcb_intern(x.conn, "_NET_WM_PID");
    const xcb_atom_t a_net_wm_desktop = xcb_intern(x.conn, "_NET_WM_DESKTOP");
    const xcb_atom_t a_net_wm_state = xcb_intern(x.conn, "_NET_WM_STATE");
    const xcb_atom_t a_state_hidden = xcb_intern(x.conn, "_NET_WM_STATE_HIDDEN");

    xcb_get_property_cookie_t cookie = xcb_get_property(x.conn, 0, x.screen->root, a_client_list, XCB_ATOM_WINDOW, 0, 4096);
    xcb_get_property_reply_t* reply = xcb_get_property_reply(x.conn, cookie, nullptr);
    if (!reply) return out;
    const int count = xcb_get_property_value_length(reply) / 4;
    const auto* wins = static_cast<const xcb_window_t*>(xcb_get_property_value(reply));
    for (int i = 0; i < count; ++i) {
        if (auto info = x11_read_window(x.conn, x.screen, wins[i], a_utf8, a_net_wm_name,
                                        a_net_wm_pid, a_net_wm_desktop, a_net_wm_state, a_state_hidden, mons)) {
            if (!info->wm_class.empty() && !is_own_window(*info)) {
                out.push_back(std::move(*info));
            }
        }
    }
    std::free(reply);
    return out;
}

std::optional<HyprWindowInfo> x11_get_active_window() {
    XcbConn x;
    if (!x.ok()) return std::nullopt;
    const xcb_atom_t a_active = xcb_intern(x.conn, "_NET_ACTIVE_WINDOW");
    auto win_id = xcb_get_u32_prop(x.conn, x.screen->root, a_active, XCB_ATOM_WINDOW);
    if (!win_id || *win_id == 0) return std::nullopt;

    const auto mons = x11_list_monitors_with(x.conn, x.screen);
    const xcb_atom_t a_utf8 = xcb_intern(x.conn, "UTF8_STRING");
    const xcb_atom_t a_net_wm_name = xcb_intern(x.conn, "_NET_WM_NAME");
    const xcb_atom_t a_net_wm_pid = xcb_intern(x.conn, "_NET_WM_PID");
    const xcb_atom_t a_net_wm_desktop = xcb_intern(x.conn, "_NET_WM_DESKTOP");
    const xcb_atom_t a_net_wm_state = xcb_intern(x.conn, "_NET_WM_STATE");
    const xcb_atom_t a_state_hidden = xcb_intern(x.conn, "_NET_WM_STATE_HIDDEN");

    auto info = x11_read_window(x.conn, x.screen, *win_id, a_utf8, a_net_wm_name,
                                a_net_wm_pid, a_net_wm_desktop, a_net_wm_state, a_state_hidden, mons);
    if (!info || is_own_window(*info)) return std::nullopt;
    return info;
}

std::optional<std::pair<int, int>> x11_get_cursor_pos() {
    XcbConn x;
    if (!x.ok()) return std::nullopt;
    xcb_query_pointer_cookie_t cookie = xcb_query_pointer(x.conn, x.screen->root);
    xcb_query_pointer_reply_t* reply = xcb_query_pointer_reply(x.conn, cookie, nullptr);
    if (!reply) return std::nullopt;
    std::pair<int, int> pos{reply->root_x, reply->root_y};
    std::free(reply);
    return pos;
}
#endif

} // namespace

HyprlandIPC::HyprlandIPC() {
    const char* xdg = std::getenv("XDG_RUNTIME_DIR");
    std::string runtime_dir = (xdg && *xdg) ? xdg : ("/run/user/" + std::to_string(getuid()));
    const char* wayland_disp = std::getenv("WAYLAND_DISPLAY");
    const char* x11_disp = std::getenv("DISPLAY");
    const bool has_wayland = wayland_disp && *wayland_disp;
    const bool has_x11 = x11_disp && *x11_disp;
    x11_session_ = !has_wayland && has_x11;

    std::error_code ec;

    // 1. Hyprland
    if (const char* sig = std::getenv("HYPRLAND_INSTANCE_SIGNATURE"); sig && *sig) {
        std::string p = runtime_dir + "/hypr/" + sig + "/.socket.sock";
        if (std::filesystem::exists(p, ec)) {
            kind_ = CompositorKind::Hyprland;
            socket_path_ = std::move(p);
            return;
        }
    }

    // 2. Niri
    ec.clear();
    if (const char* niri_sock = std::getenv("NIRI_SOCKET"); niri_sock && *niri_sock) {
        if (std::filesystem::exists(niri_sock, ec)) {
            kind_ = CompositorKind::Niri;
            socket_path_ = niri_sock;
            return;
        }
    }

    // 3. Sway (or i3)
    for (const char* env_var : {"SWAYSOCK", "I3SOCK"}) {
        ec.clear();
        if (const char* sock = std::getenv(env_var); sock && *sock && std::filesystem::exists(sock, ec)) {
            kind_ = CompositorKind::Sway;
            socket_path_ = sock;
            return;
        }
    }

    // 4. KDE Plasma (KWin)
    if (env_contains_token("XDG_CURRENT_DESKTOP", "kde") ||
        env_contains_token("XDG_CURRENT_DESKTOP", "plasma") ||
        env_contains_token("XDG_SESSION_DESKTOP", "kde") ||
        env_contains_token("XDG_SESSION_DESKTOP", "plasma") ||
        env_contains_token("DESKTOP_SESSION", "plasma") ||
        (std::getenv("KDE_FULL_SESSION") && *std::getenv("KDE_FULL_SESSION"))) {
        kind_ = CompositorKind::KWin;
        return;
    }

    // 5. GNOME (Mutter)
    if (env_contains_token("XDG_CURRENT_DESKTOP", "gnome") ||
        env_contains_token("XDG_SESSION_DESKTOP", "gnome") ||
        env_contains_token("DESKTOP_SESSION", "gnome")) {
        kind_ = CompositorKind::Gnome;
        return;
    }

    // 6. Generic X11 session
    if (x11_session_) {
        kind_ = CompositorKind::X11;
        return;
    }

    kind_ = CompositorKind::Unknown;
}

bool HyprlandIPC::available() const {
    switch (kind_) {
        case CompositorKind::Hyprland:
        case CompositorKind::Niri:
        case CompositorKind::Sway:
            return !socket_path_.empty();
        case CompositorKind::KWin:
        case CompositorKind::X11:
#ifdef AIGIRL_HAS_XCB
            return x11_session_;
#else
            return false;
#endif
        case CompositorKind::Gnome:
#ifdef AIGIRL_HAS_XCB
            if (x11_session_) return true;
#endif
            return probe_gnome_windows_dbus();
        case CompositorKind::Win32:
        case CompositorKind::MacOS:
            return true;
        case CompositorKind::Unknown:
            return false;
    }
    return false;
}

bool HyprlandIPC::supports_cursor_pos() const {
    if (kind_ == CompositorKind::Hyprland && !socket_path_.empty()) return true;
#ifdef AIGIRL_HAS_XCB
    if (x11_session_) return true;
#endif
    return false;
}

bool HyprlandIPC::supports_panel_blur() const {
    return kind_ == CompositorKind::Hyprland && !socket_path_.empty();
}

bool HyprlandIPC::supports_panel_dim() const {
    return kind_ == CompositorKind::Hyprland && !socket_path_.empty();
}

bool HyprlandIPC::supports_panel_window_rule() const {
    return (kind_ == CompositorKind::Hyprland || kind_ == CompositorKind::Niri || kind_ == CompositorKind::Sway) &&
           !socket_path_.empty();
}

bool HyprlandIPC::supports_native_hotkey() const {
    return (kind_ == CompositorKind::Hyprland || kind_ == CompositorKind::Sway) && !socket_path_.empty();
}

std::optional<std::string> HyprlandIPC::query_socket(const std::string& command) const {
    if (socket_path_.empty()) return std::nullopt;
    int fd = connect_unix_socket(socket_path_, 80);
    if (fd < 0) return std::nullopt;

    if (!send_all(fd, command.data(), command.size())) {
        close(fd);
        return std::nullopt;
    }

    std::string resp;
    char buf[4096];
    for (;;) {
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n == 0) break;
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return std::nullopt;
        }
        resp.append(buf, static_cast<size_t>(n));
        if (resp.size() > 512 * 1024) break;
    }
    close(fd);
    return resp.empty() ? std::nullopt : std::make_optional(resp);
}

std::optional<std::string> HyprlandIPC::query_niri(const std::string& json_line) const {
    if (kind_ != CompositorKind::Niri || socket_path_.empty()) return std::nullopt;
    int fd = connect_unix_socket(socket_path_, 120);
    if (fd < 0) return std::nullopt;

    std::string payload = json_line;
    if (payload.empty() || payload.back() != '\n') payload.push_back('\n');
    if (!send_all(fd, payload.data(), payload.size())) {
        close(fd);
        return std::nullopt;
    }
    shutdown(fd, SHUT_WR);

    std::string resp;
    char buf[4096];
    for (;;) {
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n == 0) break;
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return std::nullopt;
        }
        resp.append(buf, static_cast<size_t>(n));
        if (const auto nl = resp.find('\n'); nl != std::string::npos) {
            resp.resize(nl);
            break;
        }
        if (resp.size() > 2 * 1024 * 1024) break;
    }
    close(fd);
    while (!resp.empty() && (resp.back() == '\r' || resp.back() == '\n')) resp.pop_back();
    return resp.empty() ? std::nullopt : std::make_optional(resp);
}

std::optional<std::string> HyprlandIPC::query_sway(uint32_t msg_type, const std::string& payload) const {
    if (kind_ != CompositorKind::Sway || socket_path_.empty()) return std::nullopt;
    int fd = connect_unix_socket(socket_path_, 120);
    if (fd < 0) return std::nullopt;

    uint8_t header[14];
    std::memcpy(header, "i3-ipc", 6);
    const uint32_t len = static_cast<uint32_t>(payload.size());
    std::memcpy(header + 6, &len, sizeof(len));
    std::memcpy(header + 10, &msg_type, sizeof(msg_type));

    if (!send_all(fd, header, sizeof(header)) || (!payload.empty() && !send_all(fd, payload.data(), payload.size()))) {
        close(fd);
        return std::nullopt;
    }

    uint8_t reply_hdr[14];
    if (!read_exact(fd, reply_hdr, sizeof(reply_hdr)) || std::memcmp(reply_hdr, "i3-ipc", 6) != 0) {
        close(fd);
        return std::nullopt;
    }

    uint32_t reply_len = 0;
    std::memcpy(&reply_len, reply_hdr + 6, sizeof(reply_len));
    if (reply_len > 4 * 1024 * 1024) {
        close(fd);
        return std::nullopt;
    }

    std::string body(reply_len, '\0');
    if (reply_len > 0 && !read_exact(fd, body.data(), reply_len)) {
        close(fd);
        return std::nullopt;
    }
    close(fd);
    return body;
}

std::optional<std::string> HyprlandIPC::query_gnome_windows_dbus() const {
#ifdef AIGIRL_HAS_DBUS
    DBusError err;
    dbus_error_init(&err);
    DBusConnection* conn = dbus_bus_get(DBUS_BUS_SESSION, &err);
    if (dbus_error_is_set(&err) || !conn) {
        dbus_error_free(&err);
        return std::nullopt;
    }

    DBusMessage* msg = dbus_message_new_method_call(
        "org.gnome.Shell",
        "/org/gnome/Shell/Extensions/Windows",
        "org.gnome.Shell.Extensions.Windows",
        "List");
    if (!msg) return std::nullopt;

    DBusMessage* reply = dbus_connection_send_with_reply_and_block(conn, msg, 60, &err);
    dbus_message_unref(msg);
    if (dbus_error_is_set(&err) || !reply) {
        dbus_error_free(&err);
        return std::nullopt;
    }

    std::optional<std::string> out;
    const char* json_str = nullptr;
    if (dbus_message_get_args(reply, &err, DBUS_TYPE_STRING, &json_str, DBUS_TYPE_INVALID) && json_str) {
        out = std::string(json_str);
    }
    dbus_error_free(&err);
    dbus_message_unref(reply);
    return out;
#else
    return std::nullopt;
#endif
}

bool HyprlandIPC::probe_gnome_windows_dbus() const {
    if (kind_ != CompositorKind::Gnome || x11_session_) return false;
    const double now = monotonic_sec();
    if (now < gnome_dbus_next_probe_) return gnome_dbus_available_;
    auto resp = query_gnome_windows_dbus();
    gnome_dbus_available_ = resp.has_value();
    gnome_dbus_next_probe_ = now + (gnome_dbus_available_ ? 2.0 : 10.0);
    return gnome_dbus_available_;
}

std::optional<std::pair<int, int>> HyprlandIPC::get_cursor_pos() const {
    if (kind_ == CompositorKind::Hyprland) {
        if (auto resp = query_socket("cursorpos")) {
            auto comma = resp->find(',');
            if (comma != std::string::npos) {
                try {
                    int x = std::stoi(resp->substr(0, comma));
                    int y = std::stoi(resp->substr(comma + 1));
                    return std::make_pair(x, y);
                } catch (...) {}
            }
        }

        if (socket_path_.empty()) return std::nullopt;
        FILE* fp = popen("hyprctl cursorpos 2>/dev/null", "r");
        if (fp) {
            char buf[128];
            if (fgets(buf, sizeof(buf), fp)) {
                pclose(fp);
                std::string resp(buf);
                auto comma = resp.find(',');
                if (comma != std::string::npos) {
                    try {
                        int x = std::stoi(resp.substr(0, comma));
                        int y = std::stoi(resp.substr(comma + 1));
                        return std::make_pair(x, y);
                    } catch (...) {}
                }
            } else {
                pclose(fp);
            }
        }
        return std::nullopt;
    }

#ifdef AIGIRL_HAS_XCB
    if (x11_session_) {
        return x11_get_cursor_pos();
    }
#endif
    return std::nullopt;
}

std::pair<int, int> HyprlandIPC::get_primary_monitor_size() const {
    const auto mons = list_monitors();
    for (const auto& mon : mons) {
        if (mon.focused && mon.width > 0 && mon.height > 0) {
            return {mon.width, mon.height};
        }
    }
    if (!mons.empty() && mons.front().width > 0 && mons.front().height > 0) {
        return {mons.front().width, mons.front().height};
    }
    return {1920, 1080};
}

std::vector<HyprMonitorInfo> HyprlandIPC::list_monitors() const {
    std::vector<HyprMonitorInfo> out;

    if (kind_ == CompositorKind::Hyprland) {
        auto raw = query_socket("j/monitors");
        if (!raw) return out;
        auto parsed = nlohmann::json::parse(*raw, nullptr, false);
        if (!parsed.is_array()) return out;
        for (const auto& item : parsed) {
            if (!item.is_object()) continue;
            HyprMonitorInfo mon;
            mon.id = item.value("id", 0);
            mon.name = item.value("name", "");
            mon.x = item.value("x", 0);
            mon.y = item.value("y", 0);
            mon.width = item.value("width", 1920);
            mon.height = item.value("height", 1080);
            mon.focused = item.value("focused", false);
            out.push_back(std::move(mon));
        }
        return out;
    }

    if (kind_ == CompositorKind::Niri) {
        auto raw = query_niri("\"Outputs\"");
        if (!raw) return out;
        auto parsed = nlohmann::json::parse(*raw, nullptr, false);
        if (!parsed.is_object() || !parsed.contains("Ok") || !parsed["Ok"].is_object() ||
            !parsed["Ok"].contains("Outputs")) {
            return out;
        }
        std::string focused_name;
        if (auto fraw = query_niri("\"FocusedOutput\"")) {
            auto fp = nlohmann::json::parse(*fraw, nullptr, false);
            if (fp.is_object() && fp.contains("Ok") && fp["Ok"].is_object() &&
                fp["Ok"].contains("FocusedOutput") && fp["Ok"]["FocusedOutput"].is_object()) {
                focused_name = json_opt_string(fp["Ok"]["FocusedOutput"], "name");
            }
        }
        const auto& outputs = parsed["Ok"]["Outputs"];
        auto push_output = [&](const std::string& fallback_name, const nlohmann::json& item) {
            if (!item.is_object() || !item.contains("logical") || !item["logical"].is_object()) return;
            const auto& logical = item["logical"];
            HyprMonitorInfo mon;
            mon.name = json_opt_string(item, "name");
            if (mon.name.empty()) mon.name = fallback_name;
            mon.x = logical.value("x", 0);
            mon.y = logical.value("y", 0);
            mon.width = logical.value("width", 1920);
            mon.height = logical.value("height", 1080);
            mon.focused = !focused_name.empty() && mon.name == focused_name;
            if (mon.width > 0 && mon.height > 0) out.push_back(std::move(mon));
        };
        if (outputs.is_object()) {
            for (auto it = outputs.begin(); it != outputs.end(); ++it) {
                push_output(it.key(), it.value());
            }
        } else if (outputs.is_array()) {
            for (const auto& item : outputs) {
                push_output("", item);
            }
        }
        std::sort(out.begin(), out.end(), [](const HyprMonitorInfo& a, const HyprMonitorInfo& b) {
            return a.name < b.name;
        });
        for (size_t i = 0; i < out.size(); ++i) out[i].id = static_cast<int>(i);
        return out;
    }

    if (kind_ == CompositorKind::Sway) {
        auto raw = query_sway(kSwayIpcGetOutputs, "");
        if (!raw) return out;
        auto parsed = nlohmann::json::parse(*raw, nullptr, false);
        if (!parsed.is_array()) return out;
        for (const auto& item : parsed) {
            if (!item.is_object() || !item.value("active", true)) continue;
            const std::string name = json_opt_string(item, "name");
            if (name.empty() || name == "__i3") continue;
            if (!item.contains("rect") || !item["rect"].is_object()) continue;
            const auto& rect = item["rect"];
            HyprMonitorInfo mon;
            mon.name = name;
            mon.x = rect.value("x", 0);
            mon.y = rect.value("y", 0);
            mon.width = rect.value("width", 1920);
            mon.height = rect.value("height", 1080);
            mon.focused = item.value("focused", false);
            if (mon.width > 0 && mon.height > 0) out.push_back(std::move(mon));
        }
        std::sort(out.begin(), out.end(), [](const HyprMonitorInfo& a, const HyprMonitorInfo& b) {
            return a.name < b.name;
        });
        for (size_t i = 0; i < out.size(); ++i) out[i].id = static_cast<int>(i);
        return out;
    }

#ifdef AIGIRL_HAS_XCB
    if (x11_session_) {
        XcbConn x;
        if (x.ok()) return x11_list_monitors_with(x.conn, x.screen);
    }
#endif
    return out;
}

std::optional<HyprWindowInfo> HyprlandIPC::get_active_window() const {
    if (kind_ == CompositorKind::Hyprland) {
        auto raw = query_socket("j/activewindow");
        if (!raw) return std::nullopt;
        auto parsed = nlohmann::json::parse(*raw, nullptr, false);
        if (!parsed.is_object() || !parsed.contains("address")) return std::nullopt;
        auto info = parse_window_json(parsed);
        if (info.address.empty() && info.wm_class.empty()) return std::nullopt;
        return info;
    }

    if (kind_ == CompositorKind::Niri) {
        auto raw = query_niri("\"FocusedWindow\"");
        if (!raw) return std::nullopt;
        auto parsed = nlohmann::json::parse(*raw, nullptr, false);
        if (!parsed.is_object() || !parsed.contains("Ok") || !parsed["Ok"].is_object() ||
            !parsed["Ok"].contains("FocusedWindow") || !parsed["Ok"]["FocusedWindow"].is_object()) {
            return std::nullopt;
        }
        const std::unordered_map<int64_t, std::string> empty_ws;
        const std::unordered_map<std::string, int> empty_mon;
        auto info = parse_niri_window(parsed["Ok"]["FocusedWindow"], empty_ws, empty_mon);
        if (info.wm_class.empty() || is_own_window(info)) return std::nullopt;
        return info;
    }

    if (kind_ == CompositorKind::Sway) {
        auto raw = query_sway(kSwayIpcGetTree, "");
        if (!raw) return std::nullopt;
        auto parsed = nlohmann::json::parse(*raw, nullptr, false);
        if (!parsed.is_object()) return std::nullopt;
        std::vector<std::string> output_names;
        if (parsed.contains("nodes") && parsed["nodes"].is_array()) {
            for (const auto& node : parsed["nodes"]) {
                const std::string name = json_opt_string(node, "name");
                if (!name.empty() && name != "__i3") output_names.push_back(name);
            }
        }
        std::sort(output_names.begin(), output_names.end());
        std::unordered_map<std::string, int> output_ids;
        for (size_t i = 0; i < output_names.size(); ++i) output_ids[output_names[i]] = static_cast<int>(i);

        std::vector<HyprWindowInfo> dummy;
        std::optional<HyprWindowInfo> focused;
        walk_sway_tree(parsed, output_ids, -1, -1, dummy, focused);
        return focused;
    }

    if (kind_ == CompositorKind::Gnome && !x11_session_) {
        if (!probe_gnome_windows_dbus()) return std::nullopt;
        auto raw = query_gnome_windows_dbus();
        if (!raw) return std::nullopt;
        auto parsed = nlohmann::json::parse(*raw, nullptr, false);
        if (!parsed.is_array()) return std::nullopt;
        for (const auto& item : parsed) {
            if (!item.is_object() || !item.value("focus", false)) continue;
            HyprWindowInfo info;
            info.address = "gnome:" + std::to_string(json_opt_int64(item, "id", 0));
            info.wm_class = json_opt_string(item, "wm_class");
            info.initial_class = json_opt_string(item, "wm_class_instance");
            if (info.initial_class.empty()) info.initial_class = info.wm_class;
            info.title = json_opt_string(item, "title");
            if (info.title.empty()) info.title = info.wm_class;
            info.pid = static_cast<pid_t>(std::max<int64_t>(0, json_opt_int64(item, "pid", 0)));
            info.workspace_id = static_cast<int>(json_opt_int64(item, "workspace", -1));
            info.mapped = true;
            if (!info.wm_class.empty() && !is_own_window(info)) return info;
        }
        return std::nullopt;
    }

#ifdef AIGIRL_HAS_XCB
    if (x11_session_) {
        return x11_get_active_window();
    }
#endif
    return std::nullopt;
}

std::vector<HyprWindowInfo> HyprlandIPC::list_windows() const {
    std::vector<HyprWindowInfo> out;

    if (kind_ == CompositorKind::Hyprland) {
        auto raw = query_socket("j/clients");
        if (!raw) return out;
        auto parsed = nlohmann::json::parse(*raw, nullptr, false);
        if (!parsed.is_array()) return out;
        for (const auto& item : parsed) {
            if (!item.is_object()) continue;
            auto info = parse_window_json(item);
            if (!info.mapped || info.wm_class.empty() || is_own_window(info)) continue;
            out.push_back(std::move(info));
        }
        return out;
    }

    if (kind_ == CompositorKind::Niri) {
        auto raw = query_niri("\"Windows\"");
        if (!raw) return out;
        auto parsed = nlohmann::json::parse(*raw, nullptr, false);
        if (!parsed.is_object() || !parsed.contains("Ok") || !parsed["Ok"].is_object() ||
            !parsed["Ok"].contains("Windows") || !parsed["Ok"]["Windows"].is_array()) {
            return out;
        }
        std::unordered_map<int64_t, std::string> ws_to_output;
        if (auto ws_raw = query_niri("\"Workspaces\"")) {
            auto ws_parsed = nlohmann::json::parse(*ws_raw, nullptr, false);
            if (ws_parsed.is_object() && ws_parsed.contains("Ok") && ws_parsed["Ok"].is_object() &&
                ws_parsed["Ok"].contains("Workspaces") && ws_parsed["Ok"]["Workspaces"].is_array()) {
                for (const auto& ws : ws_parsed["Ok"]["Workspaces"]) {
                    const int64_t id = json_opt_int64(ws, "id", -1);
                    const std::string output = json_opt_string(ws, "output");
                    if (id >= 0 && !output.empty()) ws_to_output[id] = output;
                }
            }
        }
        std::unordered_map<std::string, int> output_to_mon;
        for (const auto& mon : list_monitors()) {
            output_to_mon[mon.name] = mon.id;
        }
        for (const auto& item : parsed["Ok"]["Windows"]) {
            if (!item.is_object()) continue;
            auto info = parse_niri_window(item, ws_to_output, output_to_mon);
            if (info.wm_class.empty() || is_own_window(info)) continue;
            out.push_back(std::move(info));
        }
        return out;
    }

    if (kind_ == CompositorKind::Sway) {
        auto raw = query_sway(kSwayIpcGetTree, "");
        if (!raw) return out;
        auto parsed = nlohmann::json::parse(*raw, nullptr, false);
        if (!parsed.is_object()) return out;
        std::vector<std::string> output_names;
        if (parsed.contains("nodes") && parsed["nodes"].is_array()) {
            for (const auto& node : parsed["nodes"]) {
                const std::string name = json_opt_string(node, "name");
                if (!name.empty() && name != "__i3") output_names.push_back(name);
            }
        }
        std::sort(output_names.begin(), output_names.end());
        std::unordered_map<std::string, int> output_ids;
        for (size_t i = 0; i < output_names.size(); ++i) output_ids[output_names[i]] = static_cast<int>(i);

        std::optional<HyprWindowInfo> focused;
        walk_sway_tree(parsed, output_ids, -1, -1, out, focused);
        return out;
    }

    if (kind_ == CompositorKind::Gnome && !x11_session_) {
        if (!probe_gnome_windows_dbus()) return out;
        auto raw = query_gnome_windows_dbus();
        if (!raw) return out;
        auto parsed = nlohmann::json::parse(*raw, nullptr, false);
        if (!parsed.is_array()) return out;
        for (const auto& item : parsed) {
            if (!item.is_object()) continue;
            HyprWindowInfo info;
            info.address = "gnome:" + std::to_string(json_opt_int64(item, "id", 0));
            info.wm_class = json_opt_string(item, "wm_class");
            info.initial_class = json_opt_string(item, "wm_class_instance");
            if (info.initial_class.empty()) info.initial_class = info.wm_class;
            info.title = json_opt_string(item, "title");
            if (info.title.empty()) info.title = info.wm_class;
            info.pid = static_cast<pid_t>(std::max<int64_t>(0, json_opt_int64(item, "pid", 0)));
            info.workspace_id = static_cast<int>(json_opt_int64(item, "workspace", -1));
            info.mapped = true;
            if (!info.wm_class.empty() && !is_own_window(info)) {
                out.push_back(std::move(info));
            }
        }
        return out;
    }

#ifdef AIGIRL_HAS_XCB
    if (x11_session_) {
        return x11_list_windows();
    }
#endif
    return out;
}

std::optional<HyprWindowInfo> HyprlandIPC::find_window(const WindowBinding& binding) const {
    if (binding.empty()) return std::nullopt;
    const auto windows = list_windows();
    if (!binding.address.empty()) {
        for (const auto& w : windows) {
            if (w.address == binding.address) return w;
        }
    }

    const auto want_cls = lower_ascii(binding.wm_class);
    const auto want_init = lower_ascii(binding.initial_class);
    const auto want_title = lower_ascii(binding.title_hint);

    std::optional<HyprWindowInfo> fallback;
    for (const auto& w : windows) {
        const auto cls = lower_ascii(w.wm_class);
        const auto init = lower_ascii(w.initial_class);
        const bool class_match = (!want_cls.empty() && (cls == want_cls || init == want_cls)) ||
                                 (!want_init.empty() && (cls == want_init || init == want_init));
        if (!class_match) continue;
        if (!want_title.empty() && lower_ascii(w.title).find(want_title.substr(0, std::min<size_t>(16, want_title.size()))) != std::string::npos) {
            return w;
        }
        if (!fallback) fallback = w;
    }
    return fallback;
}

std::string HyprlandIPC::install_panel_binding(const std::string& raw, const std::string& command, PanelBinding& binding) const {
    PanelBinding next;
    if (raw.find_first_not_of(" \t") == std::string::npos) {
        remove_panel_binding(binding);
        binding = {};
        return "Горячая клавиша отключена.";
    }

    std::string parse_err;
    if (!parse_hotkey_combination(raw, next, parse_err)) {
        return parse_err;
    }
    next.command = command;

    if (kind_ == CompositorKind::Niri) {
        const auto niri_key = to_niri_hotkey(next);
        return "В Niri добавьте в ~/.config/niri/config.kdl: " + niri_key +
               " { spawn \"ai-girl\" \"--toggle-panel\"; }";
    }

    if (kind_ == CompositorKind::KWin) {
        return "В KDE Plasma используйте системную привязку клавиш (XDG Portal или Параметры системы → Комбинации клавиш).";
    }

    if (kind_ == CompositorKind::Gnome) {
        return "В GNOME назначьте «ai-girl --toggle-panel» через XDG Portal или Настройки → Клавиатура → Комбинации клавиш.";
    }

    if (kind_ == CompositorKind::Sway) {
        if (socket_path_.empty()) return "Сокет Sway недоступен.";
        if (command.empty() || command.find_first_of("\r\n;") != std::string::npos) {
            return "Исполняемый файл AIGirl недоступен.";
        }
        const auto sway_key = to_sway_hotkey(next);
        const auto old = binding;
        if (!old.key.empty() && to_sway_hotkey(old) != sway_key) {
            remove_panel_binding(old);
        }
        const auto reply = query_sway(kSwayIpcCommand, "bindsym " + sway_key + " exec " + command);
        if (!reply) return "Sway не принял сочетание клавиш.";
        const auto parsed = nlohmann::json::parse(*reply, nullptr, false);
        bool ok = parsed.is_array() && !parsed.empty();
        if (ok) {
            for (const auto& item : parsed) {
                if (!item.is_object() || !item.value("success", false)) {
                    ok = false;
                    break;
                }
            }
        }
        if (!ok) return "Sway не принял сочетание клавиш.";
        binding = std::move(next);
        return "Горячая клавиша активна · " + binding.combination;
    }

    if (kind_ != CompositorKind::Hyprland || socket_path_.empty()) {
        return "Глобальная клавиша настраивается в окружении (" + compositor_name() + ").";
    }
    if (command.empty() || command.find_first_of("\r\n") != std::string::npos) {
        return "Исполняемый файл AIGirl недоступен.";
    }

    std::string legacy;
    constexpr std::array<std::pair<const char*, unsigned>, 4> legacy_mods{{
        {"SUPER", kModSuper}, {"CTRL", kModCtrl}, {"ALT", kModAlt}, {"SHIFT", kModShift}
    }};
    for (auto [modifier, mask] : legacy_mods) {
        if (next.modifiers & mask) {
            if (!legacy.empty()) legacy += ' ';
            legacy += modifier;
        }
    }

    const auto json_request = query_socket("j/binds");
    if (!json_request) return "Не удалось проверить сочетания Hyprland.";
    const auto binds = nlohmann::json::parse(*json_request, nullptr, false);
    if (!binds.is_array()) return "Не удалось проверить сочетания Hyprland.";
    const auto old = binding;
    const auto owner = "AIGirl Companion (" + std::to_string(getpid()) + ")";
    for (const auto& item : binds) {
        if (!item.is_object() || item.value("modmask", 0u) != next.modifiers ||
            lower_ascii(item.value("key", "")) != lower_ascii(next.key)) continue;
        const bool own_lua = item.value("description", "") == owner;
        if (own_lua ||
            (item.value("dispatcher", "") == "exec" && item.value("arg", "") == next.command)) {
            if (!old.key.empty() && (old.modifiers != next.modifiers || lower_ascii(old.key) != lower_ascii(next.key))) {
                remove_panel_binding(old);
            }
            next.lua = own_lua;
            binding = std::move(next);
            return "Горячая клавиша активна · " + binding.combination;
        }
        return "Сочетание уже занято в Hyprland.";
    }
    const auto expression = "local binding = hl.bind(" + lua_quote(next.combination) +
        ", hl.dsp.exec_cmd(" + lua_quote(command) + "), { description = " + lua_quote(owner) +
        " }); _aigirl_bind_" + std::to_string(getpid()) + " = binding";
    const auto installed = query_socket("eval " + expression);
    if (installed && installed->starts_with("ok")) {
        next.lua = true;
        // A temporary handle protects the newly installed binding while removing the previous one.
        if (old.lua && !old.key.empty()) {
            const auto pid = std::to_string(getpid());
            const auto resolved = query_socket("eval local current = _aigirl_bind_" + pid +
                "; if _aigirl_previous_" + pid + " then _aigirl_previous_" + pid + ":remove() end; _aigirl_previous_" + pid + " = current");
            (void)resolved;
        } else {
            remove_panel_binding(old);
            const auto pid = std::to_string(getpid());
            query_socket("eval _aigirl_previous_" + pid + " = _aigirl_bind_" + pid);
        }
    } else {
        const auto res = query_socket("keyword bind " + legacy + "," + next.key + ",exec," + escape_hypr_arg(command));
        if (!res || !res->starts_with("ok")) return "Hyprland не принял сочетание клавиш.";
        remove_panel_binding(old);
    }
    binding = std::move(next);
    return "Горячая клавиша активна · " + binding.combination;
}

void HyprlandIPC::remove_panel_binding(const PanelBinding& binding) const {
    if (binding.key.empty()) return;
    if (kind_ == CompositorKind::Sway) {
        const auto sway_key = to_sway_hotkey(binding);
        if (!sway_key.empty()) {
            query_sway(kSwayIpcCommand, "unbindsym " + sway_key);
        }
        return;
    }
    if (kind_ != CompositorKind::Hyprland) return;
    if (binding.lua) {
        const auto handle = "_aigirl_previous_" + std::to_string(getpid());
        query_socket("eval if " + handle + " then " + handle + ":remove(); " + handle + " = nil end");
        return;
    }
    const auto data = query_socket("j/binds");
    if (!data) return;
    const auto binds = nlohmann::json::parse(*data, nullptr, false);
    if (!binds.is_array()) return;
    unsigned matching = 0, own = 0;
    for (const auto& item : binds) {
        if (!item.is_object() || item.value("modmask", 0u) != binding.modifiers ||
            lower_ascii(item.value("key", "")) != lower_ascii(binding.key)) continue;
        ++matching;
        if (item.value("dispatcher", "") == "exec" && item.value("arg", "") == binding.command) ++own;
    }
    if (matching != 1 || own != 1) return;
    auto mods = binding.combination.substr(0, binding.combination.size() - binding.key.size() - 3);
    while (mods.find(" + ") != std::string::npos) mods.replace(mods.find(" + "), 3, " ");
    query_socket("keyword unbind " + mods + "," + binding.key);
}

bool HyprlandIPC::set_panel_blur(bool enabled) const {
    if (kind_ != CompositorKind::Hyprland || socket_path_.empty()) return false;
    const auto ref = "_aigirl_panel_blur_" + std::to_string(getpid());
    const auto expression = "if not " + ref + " then " + ref + " = hl.layer_rule({ name = " + nlohmann::json(ref).dump() +
        ", match = { namespace = \"^aigirl-panel$\" }, blur = true, ignore_alpha = 0.55 }) end; " + ref +
        ":set_enabled(" + (enabled ? "true" : "false") + ")";
    const auto reply = query_socket("eval " + expression);
    return reply && reply->starts_with("ok");
}

bool HyprlandIPC::set_panel_window_rule(bool enabled, bool blur, bool dim) const {
    if (kind_ == CompositorKind::Sway) {
        if (!enabled || socket_path_.empty()) return false;
        const auto reply = query_sway(
            kSwayIpcCommand,
            "for_window [app_id=\"^aigirl$\" title=\"^AIGirl Companion$\"] floating enable, border none, move position center");
        if (!reply) return false;
        const auto parsed = nlohmann::json::parse(*reply, nullptr, false);
        return parsed.is_array() && !parsed.empty() && parsed[0].value("success", false);
    }

    if (kind_ != CompositorKind::Hyprland || socket_path_.empty()) return false;
    const auto pid = std::to_string(getpid());
    const auto base_ref = "_aigirl_panel_win_" + pid;
    const auto noblur_ref = "_aigirl_panel_noblur_" + pid;
    const auto dim_ref = "_aigirl_panel_dim_" + pid;
    const auto match = "{ class = \"^aigirl$\", title = \"^AIGirl Companion$\" }";
    const auto expression =
        "if not " + base_ref + " then " + base_ref + " = hl.window_rule({ name = " + nlohmann::json(base_ref).dump() +
        ", match = " + match + ", float = true, center = true, border_size = 0, rounding = 14 }) end; " +
        base_ref + ":set_enabled(" + (enabled ? "true" : "false") + "); " +
        "if not " + noblur_ref + " then " + noblur_ref + " = hl.window_rule({ name = " + nlohmann::json(noblur_ref).dump() +
        ", match = " + match + ", no_blur = true }) end; " +
        noblur_ref + ":set_enabled(" + ((enabled && !blur) ? "true" : "false") + "); " +
        "if not " + dim_ref + " then " + dim_ref + " = hl.window_rule({ name = " + nlohmann::json(dim_ref).dump() +
        ", match = " + match + ", dim_around = true }) end; " +
        dim_ref + ":set_enabled(" + ((enabled && dim) ? "true" : "false") + ")";
    const auto reply = query_socket("eval " + expression);
    return reply && reply->starts_with("ok");
}

bool HyprlandIPC::float_panel_window() const {
    if (kind_ == CompositorKind::Niri) {
        auto raw = query_niri("\"Windows\"");
        if (!raw) return false;
        auto parsed = nlohmann::json::parse(*raw, nullptr, false);
        if (!parsed.is_object() || !parsed.contains("Ok") || !parsed["Ok"].is_object() ||
            !parsed["Ok"].contains("Windows") || !parsed["Ok"]["Windows"].is_array()) {
            return false;
        }
        const pid_t self_pid = getpid();
        for (const auto& item : parsed["Ok"]["Windows"]) {
            if (!item.is_object()) continue;
            const std::string app_id = lower_ascii(json_opt_string(item, "app_id"));
            const std::string title = json_opt_string(item, "title");
            const pid_t pid = static_cast<pid_t>(std::max<int64_t>(0, json_opt_int64(item, "pid", 0)));
            const bool matches = (app_id == "aigirl" && title == "AIGirl Companion") ||
                                 (pid == self_pid && title == "AIGirl Companion");
            if (!matches) continue;
            if (item.value("is_floating", false)) return true;
            const int64_t id = json_opt_int64(item, "id", -1);
            if (id < 0) continue;
            const nlohmann::json req = {
                {"Action", {{"MoveWindowToFloating", {{"id", static_cast<uint64_t>(id)}}}}}
            };
            auto reply = query_niri(req.dump());
            if (!reply) return false;
            auto rjson = nlohmann::json::parse(*reply, nullptr, false);
            return rjson.is_object() && rjson.contains("Ok");
        }
        return false;
    }

    if (kind_ == CompositorKind::Sway) {
        const auto reply = query_sway(
            kSwayIpcCommand,
            "[app_id=\"^aigirl$\" title=\"^AIGirl Companion$\"] floating enable, border none, move position center");
        if (!reply) return false;
        const auto parsed = nlohmann::json::parse(*reply, nullptr, false);
        return parsed.is_array() && !parsed.empty() && parsed[0].value("success", false);
    }

    return false;
}

int HyprlandIPC::open_events() const {
    if (kind_ != CompositorKind::Hyprland || socket_path_.empty()) return -1;
    const auto path = std::filesystem::path(socket_path_).parent_path() / ".socket2.sock";
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.string().size() < sizeof(address.sun_path)) {
        std::strncpy(address.sun_path, path.c_str(), sizeof(address.sun_path) - 1);
        if (connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0) return fd;
    }
    close(fd);
    return -1;
}
#endif

} // namespace aigirl

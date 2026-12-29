#include "hyprland.hpp"

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <nlohmann/json.hpp>

using aigirl::CompositorKind;
using aigirl::HyprlandIPC;
using aigirl::WindowBinding;
namespace fs = std::filesystem;

namespace {

void expect(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error(msg);
}

void clear_compositor_env() {
    unsetenv("HYPRLAND_INSTANCE_SIGNATURE");
    unsetenv("NIRI_SOCKET");
    unsetenv("SWAYSOCK");
    unsetenv("I3SOCK");
    unsetenv("XDG_CURRENT_DESKTOP");
    unsetenv("XDG_SESSION_DESKTOP");
    unsetenv("DESKTOP_SESSION");
    unsetenv("KDE_FULL_SESSION");
    unsetenv("WAYLAND_DISPLAY");
    unsetenv("DISPLAY");
}

class MockUnixServer {
public:
    MockUnixServer(const fs::path& path, std::function<void(int)> handler)
        : path_(path), handler_(std::move(handler)) {
        std::error_code ec;
        fs::remove(path_, ec);
        fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        expect(fd_ >= 0, "socket() failed");
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        expect(path_.string().size() < sizeof(addr.sun_path), "socket path too long");
        std::strncpy(addr.sun_path, path_.c_str(), sizeof(addr.sun_path) - 1);
        expect(bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0, "bind() failed");
        expect(listen(fd_, 16) == 0, "listen() failed");
        running_ = true;
        thread_ = std::thread([this] {
            while (running_) {
                int client = accept4(fd_, nullptr, nullptr, SOCK_CLOEXEC);
                if (client < 0) {
                    if (!running_) break;
                    continue;
                }
                handler_(client);
                close(client);
            }
        });
    }

    ~MockUnixServer() {
        running_ = false;
        if (fd_ >= 0) {
            shutdown(fd_, SHUT_RDWR);
            close(fd_);
            fd_ = -1;
        }
        if (thread_.joinable()) thread_.join();
        std::error_code ec;
        fs::remove(path_, ec);
    }

private:
    fs::path path_;
    std::function<void(int)> handler_;
    int fd_{-1};
    std::atomic<bool> running_{false};
    std::thread thread_;
};

void write_all(int fd, const void* data, size_t len) {
    const auto* p = static_cast<const char*>(data);
    size_t sent = 0;
    while (sent < len) {
        ssize_t n = send(fd, p + sent, len - sent, MSG_NOSIGNAL);
        if (n <= 0) break;
        sent += static_cast<size_t>(n);
    }
}

bool read_all_exact(int fd, void* data, size_t len) {
    auto* p = static_cast<char*>(data);
    size_t got = 0;
    while (got < len) {
        ssize_t n = read(fd, p + got, len - got);
        if (n <= 0) return false;
        got += static_cast<size_t>(n);
    }
    return true;
}

void test_hotkey_conversions() {
    HyprlandIPC::PanelBinding b;
    std::string err;
    expect(HyprlandIPC::parse_hotkey_combination("meta + shift + g", b, err), "parse meta+shift+g");
    expect(b.combination == "SUPER + SHIFT + G", "canonical combination");
    expect(HyprlandIPC::to_xdg_portal_trigger(b) == "SHIFT+LOGO+g", "portal trigger: " + HyprlandIPC::to_xdg_portal_trigger(b));
    expect(HyprlandIPC::to_sway_hotkey(b) == "Mod4+Shift+g", "sway hotkey: " + HyprlandIPC::to_sway_hotkey(b));
    expect(HyprlandIPC::to_niri_hotkey(b) == "Mod+Shift+G", "niri hotkey: " + HyprlandIPC::to_niri_hotkey(b));

    expect(HyprlandIPC::parse_hotkey_combination("control + alt + F12", b, err), "parse ctrl+alt+F12");
    expect(b.combination == "CTRL + ALT + F12", "canonical F12");
    expect(HyprlandIPC::to_xdg_portal_trigger(b) == "CTRL+ALT+F12", "portal F12");
    expect(HyprlandIPC::to_sway_hotkey(b) == "Control+Mod1+F12", "sway F12");

    expect(!HyprlandIPC::parse_hotkey_combination("G", b, err), "reject missing modifier");
    expect(!HyprlandIPC::parse_hotkey_combination("SUPER + INVALID", b, err), "reject invalid key");
}

void test_niri_backend(const fs::path& tmp_dir) {
    clear_compositor_env();
    setenv("WAYLAND_DISPLAY", "wayland-1", 1);

    const fs::path sock_path = tmp_dir / "niri.mock.sock";
    std::mutex mu;
    uint64_t floated_id = 0;

    MockUnixServer server(sock_path, [&](int fd) {
        std::string line;
        char ch = 0;
        while (read(fd, &ch, 1) == 1) {
            if (ch == '\n') break;
            line.push_back(ch);
        }
        auto req = nlohmann::json::parse(line, nullptr, false);
        nlohmann::json reply;
        if (req.is_string() && req == "Outputs") {
            reply = {
                {"Ok", {{"Outputs", {
                    {"HDMI-A-1", {{"name", "HDMI-A-1"}, {"logical", {{"x", 1920}, {"y", 0}, {"width", 2560}, {"height", 1440}}}}},
                    {"DP-1", {{"name", "DP-1"}, {"logical", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1080}}}}},
                    {"DP-2", {{"name", "DP-2"}, {"logical", nullptr}}}
                }}}}
            };
        } else if (req.is_string() && req == "FocusedOutput") {
            reply = {{"Ok", {{"FocusedOutput", {{"name", "HDMI-A-1"}}}}}};
        } else if (req.is_string() && req == "Workspaces") {
            reply = {{"Ok", {{"Workspaces", nlohmann::json::array({
                {{"id", 10}, {"idx", 1}, {"output", "DP-1"}},
                {{"id", 20}, {"idx", 2}, {"output", "HDMI-A-1"}}
            })}}}};
        } else if (req.is_string() && req == "Windows") {
            reply = {{"Ok", {{"Windows", nlohmann::json::array({
                {{"id", 7}, {"title", "AIGirl — Antigravity"}, {"app_id", "antigravity"}, {"pid", 1234}, {"workspace_id", 20}, {"is_focused", true}, {"is_floating", false}},
                {{"id", 42}, {"title", "AIGirl Companion"}, {"app_id", "aigirl"}, {"pid", static_cast<int>(getpid())}, {"workspace_id", 20}, {"is_focused", false}, {"is_floating", false}}
            })}}}};
        } else if (req.is_string() && req == "FocusedWindow") {
            reply = {{"Ok", {{"FocusedWindow", {
                {"id", 7}, {"title", "AIGirl — Antigravity"}, {"app_id", "antigravity"}, {"pid", 1234}, {"workspace_id", 20}, {"is_focused", true}
            }}}}};
        } else if (req.is_object() && req.contains("Action") && req["Action"].contains("MoveWindowToFloating")) {
            std::lock_guard<std::mutex> lock(mu);
            floated_id = req["Action"]["MoveWindowToFloating"].value("id", uint64_t{0});
            reply = {{"Ok", "Handled"}};
        } else {
            reply = {{"Err", "unknown request"}};
        }
        const std::string out = reply.dump() + "\n";
        write_all(fd, out.data(), out.size());
    });

    setenv("NIRI_SOCKET", sock_path.c_str(), 1);
    HyprlandIPC ipc;
    expect(ipc.kind() == CompositorKind::Niri, "detect Niri");
    expect(ipc.compositor_name() == "Niri", "name Niri");
    expect(ipc.available(), "Niri available");
    expect(ipc.supports_panel_window_rule(), "Niri supports float panel");
    expect(!ipc.supports_native_hotkey(), "Niri has no runtime hotkey IPC");

    const auto mons = ipc.list_monitors();
    expect(mons.size() == 2, "Niri active monitors count");
    expect(mons[0].name == "DP-1" && mons[0].id == 0 && !mons[0].focused, "Niri DP-1");
    expect(mons[1].name == "HDMI-A-1" && mons[1].id == 1 && mons[1].focused && mons[1].width == 2560, "Niri HDMI-A-1");
    const auto sz = ipc.get_primary_monitor_size();
    expect(sz.first == 2560 && sz.second == 1440, "Niri primary size from focused output");

    const auto wins = ipc.list_windows();
    expect(wins.size() == 1, "Niri filters own aigirl window");
    expect(wins[0].address == "niri:7", "Niri window address");
    expect(wins[0].wm_class == "antigravity", "Niri app_id");
    expect(wins[0].pid == 1234, "Niri pid");
    expect(wins[0].monitor_id == 1, "Niri maps workspace 20 -> HDMI-A-1 -> monitor 1");

    const auto active = ipc.get_active_window();
    expect(active.has_value() && active->wm_class == "antigravity", "Niri focused window");

    WindowBinding wb;
    wb.wm_class = "antigravity";
    const auto found = ipc.find_window(wb);
    expect(found.has_value() && found->address == "niri:7", "Niri find_window");

    expect(ipc.float_panel_window(), "Niri float_panel_window succeeds");
    {
        std::lock_guard<std::mutex> lock(mu);
        expect(floated_id == 42, "Niri floated panel window id 42");
    }

    HyprlandIPC::PanelBinding binding;
    const auto msg = ipc.install_panel_binding("SUPER + SHIFT + G", "ai-girl --toggle-panel", binding);
    expect(msg.find("config.kdl") != std::string::npos && msg.find("Mod+Shift+G") != std::string::npos,
           "Niri hotkey hint mentions config.kdl and Mod+Shift+G");
}

void test_sway_backend(const fs::path& tmp_dir) {
    clear_compositor_env();
    setenv("WAYLAND_DISPLAY", "wayland-1", 1);

    const fs::path sock_path = tmp_dir / "sway-ipc.mock.sock";
    std::mutex mu;
    std::vector<std::string> commands;

    MockUnixServer server(sock_path, [&](int fd) {
        uint8_t hdr[14];
        if (!read_all_exact(fd, hdr, sizeof(hdr))) return;
        if (std::memcmp(hdr, "i3-ipc", 6) != 0) return;
        uint32_t plen = 0, mtype = 0;
        std::memcpy(&plen, hdr + 6, sizeof(plen));
        std::memcpy(&mtype, hdr + 10, sizeof(mtype));
        std::string payload(plen, '\0');
        if (plen > 0 && !read_all_exact(fd, payload.data(), plen)) return;

        nlohmann::json reply;
        if (mtype == 3) { // GET_OUTPUTS
            reply = nlohmann::json::array({
                {{"name", "eDP-1"}, {"active", true}, {"focused", false}, {"rect", {{"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1080}}}},
                {{"name", "DP-1"}, {"active", true}, {"focused", true}, {"rect", {{"x", 1920}, {"y", 0}, {"width", 2560}, {"height", 1440}}}}
            });
        } else if (mtype == 4) { // GET_TREE
            reply = {
                {"type", "root"},
                {"nodes", nlohmann::json::array({
                    {{"type", "output"}, {"name", "__i3"}, {"nodes", nlohmann::json::array()}},
                    {{"type", "output"}, {"name", "DP-1"}, {"nodes", nlohmann::json::array({
                        {{"type", "workspace"}, {"num", 1}, {"nodes", nlohmann::json::array({
                            {{"type", "con"}, {"id", 101}, {"name", "Code — project"}, {"app_id", "code"}, {"pid", 2222}, {"focused", true}, {"visible", true}, {"nodes", nlohmann::json::array()}},
                            {{"type", "con"}, {"id", 102}, {"name", "XWayland Term"}, {"app_id", nullptr}, {"window_properties", {{"class", "Alacritty"}, {"instance", "alacritty"}}}, {"pid", 3333}, {"focused", false}, {"visible", true}, {"nodes", nlohmann::json::array()}}
                        })}, {"floating_nodes", nlohmann::json::array({
                            {{"type", "floating_con"}, {"id", 103}, {"name", "AIGirl Companion"}, {"app_id", "aigirl"}, {"pid", static_cast<int>(getpid())}, {"focused", false}, {"visible", true}, {"nodes", nlohmann::json::array()}}
                        })}}
                    })}},
                    {{"type", "output"}, {"name", "eDP-1"}, {"nodes", nlohmann::json::array()}}
                })}
            };
        } else if (mtype == 0) { // RUN_COMMAND
            {
                std::lock_guard<std::mutex> lock(mu);
                commands.push_back(payload);
            }
            reply = nlohmann::json::array({{{"success", true}}});
        }

        const std::string body = reply.dump();
        uint8_t rhdr[14];
        std::memcpy(rhdr, "i3-ipc", 6);
        const uint32_t rlen = static_cast<uint32_t>(body.size());
        std::memcpy(rhdr + 6, &rlen, sizeof(rlen));
        std::memcpy(rhdr + 10, &mtype, sizeof(mtype));
        write_all(fd, rhdr, sizeof(rhdr));
        write_all(fd, body.data(), body.size());
    });

    setenv("SWAYSOCK", sock_path.c_str(), 1);
    HyprlandIPC ipc;
    expect(ipc.kind() == CompositorKind::Sway, "detect Sway");
    expect(ipc.compositor_name() == "Sway", "name Sway");
    expect(ipc.available(), "Sway available");
    expect(ipc.supports_native_hotkey(), "Sway supports native hotkey");
    expect(ipc.supports_panel_window_rule(), "Sway supports window rule");

    const auto mons = ipc.list_monitors();
    expect(mons.size() == 2, "Sway monitors");
    expect(mons[0].name == "DP-1" && mons[0].id == 0 && mons[0].focused, "Sway DP-1 sorted first");
    expect(mons[1].name == "eDP-1" && mons[1].id == 1, "Sway eDP-1");

    const auto wins = ipc.list_windows();
    expect(wins.size() == 2, "Sway lists Wayland + XWayland windows and excludes own aigirl");
    expect(wins[0].address == "sway:101" && wins[0].wm_class == "code" && wins[0].monitor_id == 0, "Sway Wayland app_id");
    expect(wins[1].address == "sway:102" && wins[1].wm_class == "Alacritty" && wins[1].initial_class == "alacritty", "Sway XWayland window_properties");

    const auto active = ipc.get_active_window();
    expect(active.has_value() && active->wm_class == "code", "Sway focused window");

    expect(ipc.set_panel_window_rule(true, false, false), "Sway for_window rule");
    expect(ipc.float_panel_window(), "Sway float_panel_window");

    HyprlandIPC::PanelBinding binding;
    const auto status = ipc.install_panel_binding("SUPER + SHIFT + G", "'ai-girl' --toggle-panel", binding);
    expect(status == "Горячая клавиша активна · SUPER + SHIFT + G", "Sway bindsym status: " + status);
    ipc.remove_panel_binding(binding);

    {
        std::lock_guard<std::mutex> lock(mu);
        expect(commands.size() == 4, "Sway received 4 commands");
        expect(commands[0].find("for_window") != std::string::npos, "cmd 0 for_window");
        expect(commands[1].find("floating enable") != std::string::npos, "cmd 1 floating enable");
        expect(commands[2] == "bindsym Mod4+Shift+g exec 'ai-girl' --toggle-panel", "cmd 2 bindsym: " + commands[2]);
        expect(commands[3] == "unbindsym Mod4+Shift+g", "cmd 3 unbindsym: " + commands[3]);
    }
}

void test_desktop_detection() {
    clear_compositor_env();
    setenv("XDG_CURRENT_DESKTOP", "KDE", 1);
    setenv("WAYLAND_DISPLAY", "wayland-0", 1);
    {
        HyprlandIPC ipc;
        expect(ipc.kind() == CompositorKind::KWin, "detect KDE Wayland");
        expect(ipc.compositor_name() == "KDE Plasma", "name KDE Plasma");
        expect(!ipc.is_x11_session(), "KDE Wayland not x11");
        expect(!ipc.available(), "KDE Wayland window listing restricted -> process fallback");
    }

    clear_compositor_env();
    setenv("XDG_CURRENT_DESKTOP", "KDE", 1);
    setenv("DISPLAY", ":0", 1);
    {
        HyprlandIPC ipc;
        expect(ipc.kind() == CompositorKind::KWin, "detect KDE X11");
        expect(ipc.compositor_name() == "KDE Plasma (X11)", "name KDE Plasma (X11)");
        expect(ipc.is_x11_session(), "KDE X11 detected");
#ifdef AIGIRL_HAS_XCB
        expect(ipc.available(), "KDE X11 EWMH available");
#endif
    }

    clear_compositor_env();
    setenv("XDG_CURRENT_DESKTOP", "ubuntu:GNOME", 1);
    setenv("WAYLAND_DISPLAY", "wayland-0", 1);
    {
        HyprlandIPC ipc;
        expect(ipc.kind() == CompositorKind::Gnome, "detect GNOME Wayland");
        expect(ipc.compositor_name() == "GNOME", "name GNOME");
        expect(!ipc.is_x11_session(), "GNOME Wayland not x11");
    }

    clear_compositor_env();
    setenv("XDG_CURRENT_DESKTOP", "GNOME", 1);
    setenv("DISPLAY", ":0", 1);
    {
        HyprlandIPC ipc;
        expect(ipc.kind() == CompositorKind::Gnome, "detect GNOME X11");
        expect(ipc.compositor_name() == "GNOME (X11)", "name GNOME (X11)");
        expect(ipc.is_x11_session(), "GNOME X11 detected");
#ifdef AIGIRL_HAS_XCB
        expect(ipc.available(), "GNOME X11 EWMH available");
#endif
    }
}

void test_hyprland_backend(const fs::path& tmp_dir) {
    clear_compositor_env();
    const fs::path hypr_dir = tmp_dir / "hypr" / "mock-sig";
    fs::create_directories(hypr_dir);
    const fs::path sock_path = hypr_dir / ".socket.sock";

    MockUnixServer server(sock_path, [](int fd) {
        char buf[512]{};
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        if (n <= 0) return;
        std::string req(buf, static_cast<size_t>(n));
        std::string reply;
        if (req == "cursorpos") {
            reply = "640, 480";
        } else if (req == "j/monitors") {
            reply = nlohmann::json::array({
                {{"id", 0}, {"name", "DP-1"}, {"x", 0}, {"y", 0}, {"width", 1920}, {"height", 1080}, {"focused", true}}
            }).dump();
        } else if (req == "j/clients") {
            reply = nlohmann::json::array({
                {{"address", "0xabc"}, {"class", "kitty"}, {"initialClass", "kitty"}, {"title", "codex"}, {"pid", 555}, {"monitor", 0}, {"workspace", {{"id", 1}}}, {"mapped", true}, {"hidden", false}}
            }).dump();
        } else if (req == "j/activewindow") {
            reply = nlohmann::json({
                {"address", "0xabc"}, {"class", "kitty"}, {"initialClass", "kitty"}, {"title", "codex"}, {"pid", 555}, {"monitor", 0}, {"workspace", {{"id", 1}}}
            }).dump();
        }
        write_all(fd, reply.data(), reply.size());
    });

    setenv("XDG_RUNTIME_DIR", tmp_dir.c_str(), 1);
    setenv("HYPRLAND_INSTANCE_SIGNATURE", "mock-sig", 1);
    setenv("WAYLAND_DISPLAY", "wayland-1", 1);
    HyprlandIPC ipc;
    expect(ipc.kind() == CompositorKind::Hyprland, "detect Hyprland");
    expect(ipc.available(), "Hyprland available");
    expect(ipc.supports_cursor_pos(), "Hyprland cursorpos");
    expect(ipc.supports_panel_blur() && ipc.supports_panel_dim(), "Hyprland blur+dim");
    const auto pos = ipc.get_cursor_pos();
    expect(pos.has_value() && pos->first == 640 && pos->second == 480, "Hyprland cursorpos reply");
    const auto wins = ipc.list_windows();
    expect(wins.size() == 1 && wins[0].wm_class == "kitty", "Hyprland clients");
    const auto active = ipc.get_active_window();
    expect(active.has_value() && active->address == "0xabc", "Hyprland activewindow");
}

} // namespace

int main() {
    char pattern[] = "/tmp/aigirl-compositor-XXXXXX";
    char* dir = mkdtemp(pattern);
    if (!dir) return 1;
    const fs::path tmp_dir(dir);

    int rc = 0;
    try {
        test_hotkey_conversions();
        test_niri_backend(tmp_dir);
        test_sway_backend(tmp_dir);
        test_desktop_detection();
        test_hyprland_backend(tmp_dir);
        std::cout << "compositor_test: all assertions passed\n";
    } catch (const std::exception& e) {
        std::cerr << "compositor_test FAILED: " << e.what() << "\n";
        rc = 1;
    }

    std::error_code ec;
    fs::remove_all(tmp_dir, ec);
    return rc;
}

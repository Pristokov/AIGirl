// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <sys/types.h>
#include <utility>
#include <vector>
#include "binding.hpp"

namespace aigirl {

enum class CompositorKind {
    Hyprland,
    Niri,
    Sway,
    KWin,
    Gnome,
    X11,
    Win32,
    MacOS,
    Unknown,
};

struct HyprWindowInfo {
    std::string address;
    std::string wm_class;
    std::string initial_class;
    std::string title;
    pid_t pid{0};
    int monitor_id{-1};
    int workspace_id{-1};
    bool mapped{true};
    bool hidden{false};
};

struct HyprMonitorInfo {
    int id{0};
    std::string name;
    int x{0};
    int y{0};
    int width{1920};
    int height{1080};
    bool focused{false};
};

class HyprlandIPC {
public:
    HyprlandIPC();

    CompositorKind kind() const { return kind_; }
    std::string compositor_name() const;
    bool available() const;
    bool is_x11_session() const { return x11_session_; }
    bool supports_cursor_pos() const;
    bool supports_panel_blur() const;
    bool supports_panel_dim() const;
    bool supports_panel_window_rule() const;
    bool supports_native_hotkey() const;

    std::optional<std::pair<int, int>> get_cursor_pos() const;
    std::pair<int, int> get_primary_monitor_size() const;
    std::optional<HyprWindowInfo> get_active_window() const;
    std::vector<HyprWindowInfo> list_windows() const;
    std::vector<HyprMonitorInfo> list_monitors() const;
    std::optional<HyprWindowInfo> find_window(const WindowBinding& binding) const;

    struct PanelBinding {
        std::string combination, key, command;
        unsigned modifiers{};
        bool lua{};
    };

    static bool parse_hotkey_combination(const std::string& raw, PanelBinding& out, std::string& error);
    static std::string to_xdg_portal_trigger(const PanelBinding& binding);
    static std::string to_sway_hotkey(const PanelBinding& binding);
    static std::string to_niri_hotkey(const PanelBinding& binding);

    std::string install_panel_binding(const std::string& combination, const std::string& command, PanelBinding& binding) const;
    void remove_panel_binding(const PanelBinding& binding) const;
    bool set_panel_blur(bool enabled) const;
    bool set_panel_window_rule(bool enabled, bool blur, bool dim) const;
    bool float_panel_window() const;
    int open_events() const;
#if defined(_WIN32) || defined(__APPLE__)
    bool poll_hotkey_triggered() const;
#endif

private:
    CompositorKind kind_{CompositorKind::Unknown};
    std::string socket_path_;
    bool x11_session_{false};
    mutable double gnome_dbus_next_probe_{0.0};
    mutable bool gnome_dbus_available_{false};

    std::optional<std::string> query_socket(const std::string& command) const;
    std::optional<std::string> query_niri(const std::string& json_line) const;
    std::optional<std::string> query_sway(uint32_t msg_type, const std::string& payload) const;
    std::optional<std::string> query_gnome_windows_dbus() const;
    bool probe_gnome_windows_dbus() const;
};

using CompositorIPC = HyprlandIPC;

} // namespace aigirl

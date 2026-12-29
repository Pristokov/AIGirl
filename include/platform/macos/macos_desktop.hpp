// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#ifdef __APPLE__

#include "hyprland.hpp"

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace aigirl {

struct MacOSPermissionsInfo {
    bool accessibility_trusted{false};
    bool screen_recording_granted{false};
    bool sm_app_service_available{false};
    bool running_from_app_bundle{false};
    std::string macos_version;
    std::string architecture;
};

// Display, cursor, and active window inspection via Cocoa / CoreGraphics (no root, no mandatory prompts).
std::vector<HyprMonitorInfo> macos_list_monitors();
std::optional<std::pair<int, int>> macos_get_cursor_pos();
std::optional<HyprWindowInfo> macos_get_active_window();
std::vector<HyprWindowInfo> macos_list_windows();

// Global hotkey via Carbon RegisterEventHotKey (works on macOS without Accessibility permission).
bool macos_install_hotkey(unsigned modifiers, const std::string& key, std::string& error);
void macos_remove_hotkey();
bool macos_poll_hotkey_triggered();

// Native low-overhead audio playback via NSSound (no subprocess fork).
bool macos_play_sound(const std::string& wav_path);

// Autostart via SMAppService (macOS 13+ when running from .app) or LaunchAgent plist (macOS 12+ fallback).
bool macos_is_autostart_enabled();
bool macos_set_autostart_enabled(bool enabled, const std::string& monitor_exe, std::string* status_out);

// Power / sleep / workspace lifecycle observers for low background resource usage.
bool macos_is_on_battery();
void macos_register_system_observers(std::function<void()> on_sleep,
                                     std::function<void()> on_wake,
                                     std::function<void()> on_app_activity);
void macos_unregister_system_observers();

// Non-intrusive permission checks and deep links into System Settings / System Preferences.
MacOSPermissionsInfo macos_permissions_diagnostics();
bool macos_open_privacy_settings(const std::string& section);

} // namespace aigirl

#endif // __APPLE__

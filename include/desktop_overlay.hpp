// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <QRect>
#include <QScreen>
#include <QWidget>
#include <vector>

namespace aigirl {

// Probes the live Wayland display registry for zwlr_layer_shell_v1.
// Safe to call before QApplication is constructed.
bool overlay_wayland_has_layer_shell();

// True when wlr-layer-shell (Wayland) or native Win32 overlay is active.
bool overlay_is_supported();

// True when Qt is running on X11 / XWayland (xcb).
bool overlay_is_x11();

// True when mascot surfaces can be positioned at arbitrary (x, y) coordinates
// (Wayland wlr-layer-shell, X11/XWayland, or Win32).
bool overlay_can_position();

bool overlay_is_overlay_window(QWidget* widget);

void overlay_init(QWidget* widget,
                  const char* ns,
                  QScreen* screen,
                  bool top_layer,
                  bool fullscreen = false,
                  bool keyboard_exclusive = false,
                  bool click_through = false);

void overlay_set_size(QWidget* widget, int width, int height);
void overlay_set_monitor(QWidget* widget, QScreen* screen);
QScreen* overlay_get_monitor(QWidget* widget);
void overlay_set_layer(QWidget* widget, bool top_layer);
void overlay_set_position(QWidget* widget, int monitor_x, int monitor_y, int x, int y);
void overlay_set_keyboard_exclusive(QWidget* widget, bool exclusive);
void overlay_set_click_through(QWidget* widget);
void overlay_set_input_rects(QWidget* widget, const std::vector<QRect>& rects);

// Re-applies X11 EWMH hints (skip taskbar/pager, sticky, above/below) after show().
void overlay_post_show(QWidget* widget, bool top_layer, bool click_through = false);

} // namespace aigirl

// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#ifdef __APPLE__

class QWidget;

namespace aigirl {

// Applies native Cocoa NSWindow/NSPanel configuration for transparent desktop mascot overlays:
// - transparent clearColor background, no window shadow, no titlebar/chrome
// - NSFloatingWindowLevel (top_layer=true) or desktop-icon level (top_layer=false)
// - NSWindowCollectionBehavior across all Spaces, Mission Control, Stage Manager, and FullScreenAuxiliary
// - non-activating panel behavior when keyboard_exclusive=false
// - click-through (ignoresMouseEvents) when click_through=true
void macos_overlay_configure_window(QWidget* widget,
                                    bool top_layer,
                                    bool keyboard_exclusive,
                                    bool click_through);

void macos_overlay_set_layer(QWidget* widget, bool top_layer);
void macos_overlay_set_click_through(QWidget* widget, bool click_through);
void macos_overlay_set_keyboard_exclusive(QWidget* widget, bool exclusive);
void macos_overlay_post_show(QWidget* widget, bool top_layer, bool click_through);

// Controls Dock presence cleanly:
// - regular_dock_icon=false -> NSApplicationActivationPolicyAccessory (menu bar app, no Dock clutter)
// - regular_dock_icon=true  -> NSApplicationActivationPolicyRegular (visible in Dock while panel is open)
void macos_set_activation_policy(bool regular_dock_icon);

// Brings the control panel / welcome window to front reliably even when the app runs in Accessory mode.
void macos_raise_window_and_activate(QWidget* widget);

} // namespace aigirl

#endif // __APPLE__

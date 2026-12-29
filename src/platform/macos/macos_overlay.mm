// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#ifdef __APPLE__

#include "platform/macos/macos_overlay.hpp"

#include <QWidget>
#include <QWindow>

#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>

namespace aigirl {
namespace {

NSWindow* nswindow_for_widget(QWidget* widget) {
    if (!widget) return nil;
    WId wid = widget->winId();
    if (!wid) return nil;
    NSView* view = (__bridge NSView*)reinterpret_cast<void*>(wid);
    if (!view) return nil;
    return [view window];
}

NSWindowLevel overlay_level_for(bool top_layer) {
    if (top_layer) {
        // Floating level stays above regular application windows (IDEs, terminals, browsers)
        // without obscuring macOS system alerts, Spotlight, or critical system dialogs.
        return NSFloatingWindowLevel;
    }
    // Just above desktop wallpaper icons, beneath regular app windows.
    return (NSWindowLevel)(kCGDesktopWindowLevel + 1);
}

NSWindowCollectionBehavior overlay_collection_behavior(bool top_layer) {
    NSWindowCollectionBehavior behavior =
        NSWindowCollectionBehaviorCanJoinAllSpaces |
        NSWindowCollectionBehaviorStationary |
        NSWindowCollectionBehaviorIgnoresCycle;
    if (top_layer) {
        // Allows overlay companion to coexist cleanly with full-screen spaces within macOS rules.
        behavior |= NSWindowCollectionBehaviorFullScreenAuxiliary;
    }
    return behavior;
}

void apply_overlay_attributes(NSWindow* window,
                              bool top_layer,
                              bool keyboard_exclusive,
                              bool click_through) {
    if (!window) return;

    [window setOpaque:NO];
    [window setBackgroundColor:[NSColor clearColor]];
    [window setHasShadow:NO];
    [window setMovable:NO];
    [window setMovableByWindowBackground:NO];
    [window setHidesOnDeactivate:NO];
    [window setReleasedWhenClosed:NO];
    [window setLevel:overlay_level_for(top_layer)];
    [window setCollectionBehavior:overlay_collection_behavior(top_layer)];
    [window setIgnoresMouseEvents:(click_through ? YES : NO)];

    // Ensure non-activating behavior for NSPanel windows when not requiring keyboard focus.
    if ([window isKindOfClass:[NSPanel class]]) {
        NSPanel* panel = (NSPanel*)window;
        [panel setBecomesKeyOnlyIfNeeded:(!keyboard_exclusive ? YES : NO)];
        [panel setFloatingPanel:(top_layer ? YES : NO)];
        NSWindowStyleMask mask = [panel styleMask];
        if (!keyboard_exclusive) {
            mask |= NSWindowStyleMaskNonactivatingPanel;
        } else {
            mask &= ~NSWindowStyleMaskNonactivatingPanel;
        }
        [panel setStyleMask:mask];
    }

    // Ensure the backing view does not paint an opaque background behind transparent PNGs.
    NSView* contentView = [window contentView];
    if (contentView) {
        [contentView setWantsLayer:YES];
        if (contentView.layer) {
            contentView.layer.opaque = NO;
            contentView.layer.backgroundColor = CGColorGetConstantColor(kCGColorClear);
        }
    }
}

} // namespace

void macos_overlay_configure_window(QWidget* widget,
                                    bool top_layer,
                                    bool keyboard_exclusive,
                                    bool click_through) {
    @autoreleasepool {
        NSWindow* window = nswindow_for_widget(widget);
        apply_overlay_attributes(window, top_layer, keyboard_exclusive, click_through);
    }
}

void macos_overlay_set_layer(QWidget* widget, bool top_layer) {
    @autoreleasepool {
        NSWindow* window = nswindow_for_widget(widget);
        if (!window) return;
        [window setLevel:overlay_level_for(top_layer)];
        [window setCollectionBehavior:overlay_collection_behavior(top_layer)];
        if ([window isKindOfClass:[NSPanel class]]) {
            [(NSPanel*)window setFloatingPanel:(top_layer ? YES : NO)];
        }
        if (top_layer) {
            [window orderFrontRegardless];
        } else {
            [window orderBack:nil];
        }
    }
}

void macos_overlay_set_click_through(QWidget* widget, bool click_through) {
    @autoreleasepool {
        NSWindow* window = nswindow_for_widget(widget);
        if (!window) return;
        [window setIgnoresMouseEvents:(click_through ? YES : NO)];
    }
}

void macos_overlay_set_keyboard_exclusive(QWidget* widget, bool exclusive) {
    @autoreleasepool {
        NSWindow* window = nswindow_for_widget(widget);
        if (!window) return;
        if ([window isKindOfClass:[NSPanel class]]) {
            NSPanel* panel = (NSPanel*)window;
            [panel setBecomesKeyOnlyIfNeeded:(!exclusive ? YES : NO)];
            NSWindowStyleMask mask = [panel styleMask];
            if (!exclusive) {
                mask |= NSWindowStyleMaskNonactivatingPanel;
            } else {
                mask &= ~NSWindowStyleMaskNonactivatingPanel;
            }
            [panel setStyleMask:mask];
        }
    }
}

void macos_overlay_post_show(QWidget* widget, bool top_layer, bool click_through) {
    @autoreleasepool {
        NSWindow* window = nswindow_for_widget(widget);
        if (!window) return;
        const bool kbd_excl = widget->property("aigirl_overlay_kbd_excl").toBool();
        apply_overlay_attributes(window, top_layer, kbd_excl, click_through);
        if (!kbd_excl) {
            if (top_layer) {
                [window orderFrontRegardless];
            } else {
                [window orderBack:nil];
            }
        }
    }
}

void macos_set_activation_policy(bool regular_dock_icon) {
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        if (!app) return;
        const NSApplicationActivationPolicy target = regular_dock_icon
            ? NSApplicationActivationPolicyRegular
            : NSApplicationActivationPolicyAccessory;
        if ([app activationPolicy] != target) {
            [app setActivationPolicy:target];
        }
    }
}

void macos_raise_window_and_activate(QWidget* widget) {
    @autoreleasepool {
        NSApplication* app = [NSApplication sharedApplication];
        if (app) {
            if (@available(macOS 14.0, *)) {
                [app activate];
            } else {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
                [app activateIgnoringOtherApps:YES];
#pragma clang diagnostic pop
            }
        }
        NSWindow* window = nswindow_for_widget(widget);
        if (window) {
            [window makeKeyAndOrderFront:nil];
        }
    }
}

} // namespace aigirl

#endif // __APPLE__

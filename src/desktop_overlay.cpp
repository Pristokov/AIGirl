// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "desktop_overlay.hpp"

#include <QGuiApplication>
#include <QMargins>
#include <QRegion>
#include <QSize>
#include <QWindow>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <dwmapi.h>
#include <windows.h>
#elif defined(__APPLE__)
#include "platform/macos/macos_overlay.hpp"
#else
#include <LayerShellQt/Window>
#endif

#ifdef AIGIRL_HAS_WAYLAND_CLIENT
#include <wayland-client.h>
#endif

#ifdef AIGIRL_HAS_XCB
#include <xcb/xcb.h>
#ifdef AIGIRL_HAS_XCB_SHAPE
#include <xcb/shape.h>
#endif
#endif

namespace aigirl {

namespace {

#ifdef _WIN32
void enforce_win32_overlay_styles(QWidget* widget, bool top_layer, bool keyboard_exclusive, bool click_through) {
    if (!widget) return;
    HWND hwnd = reinterpret_cast<HWND>(widget->winId());
    if (!hwnd) return;

    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    const LONG_PTR next_style =
        (style & ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX |
                   WS_SYSMENU | WS_BORDER | WS_DLGFRAME | WS_OVERLAPPED)) | WS_POPUP;
    if (next_style != style) {
        SetWindowLongPtrW(hwnd, GWL_STYLE, next_style);
    }

    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    LONG_PTR next_ex = (ex & ~WS_EX_APPWINDOW) | WS_EX_TOOLWINDOW;
    if (!keyboard_exclusive) next_ex |= WS_EX_NOACTIVATE;
    else next_ex &= ~WS_EX_NOACTIVATE;
    if (click_through) next_ex |= WS_EX_TRANSPARENT;
    else next_ex &= ~WS_EX_TRANSPARENT;
    if (next_ex != ex) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, next_ex);
    }

    // Disable Windows 11 DWM rounded border / outline on transparent overlay windows.
    constexpr DWORD kDwmwaWindowCornerPreference = 33;
    constexpr DWORD kDwmwcpDoNotRound = 1;
    const DWORD corner_pref = kDwmwcpDoNotRound;
    DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &corner_pref, sizeof(corner_pref));

    constexpr DWORD kDwmwaBorderColor = 34;
    constexpr COLORREF kDwmwaColorNone = 0xFFFFFFFEu;
    const COLORREF border_none = kDwmwaColorNone;
    DwmSetWindowAttribute(hwnd, kDwmwaBorderColor, &border_none, sizeof(border_none));

    SetWindowPos(hwnd,
                 top_layer ? HWND_TOPMOST : HWND_BOTTOM,
                 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
}
#endif

#if !defined(_WIN32) && !defined(__APPLE__) && defined(AIGIRL_HAS_XCB)
struct OverlayXcbConn {
    xcb_connection_t* conn{nullptr};
    xcb_screen_t* screen{nullptr};

    OverlayXcbConn() {
        int screen_num = 0;
        conn = xcb_connect(nullptr, &screen_num);
        if (!conn || xcb_connection_has_error(conn)) {
            if (conn) xcb_disconnect(conn);
            conn = nullptr;
            return;
        }
        const xcb_setup_t* setup = xcb_get_setup(conn);
        xcb_screen_iterator_t iter = xcb_setup_roots_iterator(setup);
        for (int i = 0; i < screen_num && iter.rem; ++i) xcb_screen_next(&iter);
        screen = iter.data;
    }

    ~OverlayXcbConn() {
        if (conn) xcb_disconnect(conn);
    }

    bool ok() const { return conn && screen; }
};

xcb_atom_t intern_atom(xcb_connection_t* conn, const char* name) {
    xcb_intern_atom_cookie_t cookie = xcb_intern_atom(conn, 0, static_cast<uint16_t>(std::strlen(name)), name);
    xcb_intern_atom_reply_t* reply = xcb_intern_atom_reply(conn, cookie, nullptr);
    if (!reply) return XCB_ATOM_NONE;
    xcb_atom_t atom = reply->atom;
    std::free(reply);
    return atom;
}

void send_wm_state_event(xcb_connection_t* conn,
                         xcb_window_t root,
                         xcb_window_t win,
                         xcb_atom_t net_wm_state,
                         uint32_t action,
                         xcb_atom_t state1,
                         xcb_atom_t state2 = XCB_ATOM_NONE) {
    if (net_wm_state == XCB_ATOM_NONE || state1 == XCB_ATOM_NONE) return;
    xcb_client_message_event_t ev{};
    ev.response_type = XCB_CLIENT_MESSAGE;
    ev.format = 32;
    ev.window = win;
    ev.type = net_wm_state;
    ev.data.data32[0] = action; // 0=remove, 1=add, 2=toggle
    ev.data.data32[1] = state1;
    ev.data.data32[2] = state2;
    ev.data.data32[3] = 1; // normal application source
    xcb_send_event(conn, 0, root,
                   XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
                   reinterpret_cast<const char*>(&ev));
}

void apply_x11_ewmh_hints(QWidget* widget, bool top_layer) {
    if (!widget) return;
    const xcb_window_t win = static_cast<xcb_window_t>(widget->winId());
    if (!win) return;

    OverlayXcbConn x;
    if (!x.ok()) return;

    const xcb_atom_t a_wm_state = intern_atom(x.conn, "_NET_WM_STATE");
    const xcb_atom_t a_above = intern_atom(x.conn, "_NET_WM_STATE_ABOVE");
    const xcb_atom_t a_below = intern_atom(x.conn, "_NET_WM_STATE_BELOW");
    const xcb_atom_t a_skip_taskbar = intern_atom(x.conn, "_NET_WM_STATE_SKIP_TASKBAR");
    const xcb_atom_t a_skip_pager = intern_atom(x.conn, "_NET_WM_STATE_SKIP_PAGER");
    const xcb_atom_t a_sticky = intern_atom(x.conn, "_NET_WM_STATE_STICKY");
    const xcb_atom_t a_desktop = intern_atom(x.conn, "_NET_WM_DESKTOP");

    // Set initial property (effective before mapping) and also send client messages (effective while mapped).
    xcb_atom_t states[4];
    uint32_t n = 0;
    if (top_layer && a_above != XCB_ATOM_NONE) states[n++] = a_above;
    if (!top_layer && a_below != XCB_ATOM_NONE) states[n++] = a_below;
    if (a_skip_taskbar != XCB_ATOM_NONE) states[n++] = a_skip_taskbar;
    if (a_skip_pager != XCB_ATOM_NONE) states[n++] = a_skip_pager;
    if (a_sticky != XCB_ATOM_NONE) states[n++] = a_sticky;

    if (a_wm_state != XCB_ATOM_NONE && n > 0) {
        if (!widget->isVisible()) {
            xcb_change_property(x.conn, XCB_PROP_MODE_REPLACE, win, a_wm_state, XCB_ATOM_ATOM, 32, n, states);
        } else {
            send_wm_state_event(x.conn, x.screen->root, win, a_wm_state, 1, a_skip_taskbar, a_skip_pager);
            send_wm_state_event(x.conn, x.screen->root, win, a_wm_state, 1, a_sticky);
            send_wm_state_event(x.conn, x.screen->root, win, a_wm_state, top_layer ? 1 : 0, a_above);
            send_wm_state_event(x.conn, x.screen->root, win, a_wm_state, top_layer ? 0 : 1, a_below);
        }
    }

    // Show on all virtual desktops / workspaces (0xFFFFFFFF per EWMH spec).
    if (a_desktop != XCB_ATOM_NONE) {
        const uint32_t all_desktops = 0xFFFFFFFFu;
        xcb_change_property(x.conn, XCB_PROP_MODE_REPLACE, win, a_desktop, XCB_ATOM_CARDINAL, 32, 1, &all_desktops);
    }

    xcb_flush(x.conn);
}

#ifdef AIGIRL_HAS_XCB_SHAPE
bool apply_x11_input_shape(QWidget* widget, const std::vector<QRect>& rects) {
    if (!widget) return false;
    const xcb_window_t win = static_cast<xcb_window_t>(widget->winId());
    if (!win) return false;

    OverlayXcbConn x;
    if (!x.ok()) return false;
    const xcb_query_extension_reply_t* ext = xcb_get_extension_data(x.conn, &xcb_shape_id);
    if (!ext || !ext->present) return false;

    const double dpr = std::max(1.0, widget->devicePixelRatioF());
    std::vector<xcb_rectangle_t> xrects;
    xrects.reserve(rects.size());
    for (const auto& r : rects) {
        if (r.isEmpty()) continue;
        xcb_rectangle_t xr{};
        xr.x = static_cast<int16_t>(std::lround(r.x() * dpr));
        xr.y = static_cast<int16_t>(std::lround(r.y() * dpr));
        xr.width = static_cast<uint16_t>(std::max<long>(1, std::lround(r.width() * dpr)));
        xr.height = static_cast<uint16_t>(std::max<long>(1, std::lround(r.height() * dpr)));
        xrects.push_back(xr);
    }

    xcb_shape_rectangles(
        x.conn,
        XCB_SHAPE_SO_SET,
        XCB_SHAPE_SK_INPUT,
        0,
        win,
        0,
        0,
        static_cast<uint32_t>(xrects.size()),
        xrects.empty() ? nullptr : xrects.data());
    xcb_flush(x.conn);
    return true;
}
#endif
#endif

} // namespace

bool overlay_wayland_has_layer_shell() {
#if defined(_WIN32) || defined(__APPLE__)
    return false;
#elif defined(AIGIRL_HAS_WAYLAND_CLIENT)
    static const bool supported = []() {
        const char* wd = std::getenv("WAYLAND_DISPLAY");
        if (!wd || !*wd) return false;
        wl_display* display = wl_display_connect(nullptr);
        if (!display) return false;
        bool found = false;
        wl_registry* registry = wl_display_get_registry(display);
        if (registry) {
            static const wl_registry_listener listener = {
                [](void* data, wl_registry*, uint32_t, const char* interface, uint32_t) {
                    if (interface && std::strcmp(interface, "zwlr_layer_shell_v1") == 0) {
                        *static_cast<bool*>(data) = true;
                    }
                },
                [](void*, wl_registry*, uint32_t) {}
            };
            wl_registry_add_listener(registry, &listener, &found);
            wl_display_roundtrip(display);
            wl_registry_destroy(registry);
        }
        wl_display_disconnect(display);
        return found;
    }();
    return supported;
#else
    const char* wd = std::getenv("WAYLAND_DISPLAY");
    if (!wd || !*wd) return false;
    const char* desk = std::getenv("XDG_CURRENT_DESKTOP");
    if (desk && std::strstr(desk, "GNOME")) return false;
    return true;
#endif
}

bool overlay_is_x11() {
#if defined(_WIN32) || defined(__APPLE__)
    return false;
#else
    return QGuiApplication::platformName() == QLatin1String("xcb");
#endif
}

bool overlay_is_supported() {
#if defined(_WIN32) || defined(__APPLE__)
    return true;
#else
    static const bool supported = []() {
        if (!QGuiApplication::platformName().startsWith(QStringLiteral("wayland"))) {
            return false;
        }
        return overlay_wayland_has_layer_shell();
    }();
    return supported;
#endif
}

bool overlay_can_position() {
#if defined(_WIN32) || defined(__APPLE__)
    return true;
#else
    return overlay_is_supported() || overlay_is_x11();
#endif
}

bool overlay_is_overlay_window(QWidget* widget) {
    if (!widget) return false;
    return widget->property("aigirl_overlay").toBool();
}

void overlay_init(QWidget* widget,
                  const char* ns,
                  QScreen* screen,
                  bool top_layer,
                  bool fullscreen,
                  bool keyboard_exclusive,
                  bool click_through) {
    if (!widget) return;
    widget->setProperty("aigirl_overlay", true);
    widget->setProperty("aigirl_overlay_kbd_excl", keyboard_exclusive);
    widget->setProperty("aigirl_overlay_click_through", click_through);
    widget->setAttribute(Qt::WA_TranslucentBackground, true);
    widget->setAttribute(Qt::WA_NoSystemBackground, true);
    widget->setAttribute(Qt::WA_ShowWithoutActivating, !keyboard_exclusive);
    if (click_through) widget->setAttribute(Qt::WA_TransparentForMouseEvents, true);

#if defined(_WIN32) || defined(__APPLE__)
    Qt::WindowFlags flags = Qt::FramelessWindowHint | Qt::Tool | Qt::NoDropShadowWindowHint;
#else
    Qt::WindowFlags flags = overlay_is_x11()
        ? (Qt::Tool | Qt::FramelessWindowHint)
        : (Qt::Window | Qt::FramelessWindowHint);
#endif
    if (!keyboard_exclusive) flags |= Qt::WindowDoesNotAcceptFocus;
    if (click_through) flags |= Qt::WindowTransparentForInput;
    if (top_layer) flags |= Qt::WindowStaysOnTopHint;
    else flags |= Qt::WindowStaysOnBottomHint;
    // IMPORTANT: setWindowFlags MUST run before WA_NativeWindow / winId(), otherwise Qt creates
    // a default framed WS_OVERLAPPEDWINDOW HWND on Windows before applying FramelessWindowHint!
    widget->setWindowFlags(flags);

    widget->setAttribute(Qt::WA_NativeWindow, true);
    widget->winId();
    QWindow* handle = widget->windowHandle();
    if (!handle) return;

#ifdef _WIN32
    (void)ns;
    (void)fullscreen;
    if (screen) handle->setScreen(screen);
    enforce_win32_overlay_styles(widget, top_layer, keyboard_exclusive, click_through);
#elif defined(__APPLE__)
    (void)ns;
    (void)fullscreen;
    if (screen) handle->setScreen(screen);
    macos_overlay_configure_window(widget, top_layer, keyboard_exclusive, click_through);
#else
    if (overlay_is_supported()) {
        if (auto* layer = LayerShellQt::Window::get(handle)) {
            if (ns && *ns) layer->setScope(QString::fromUtf8(ns));
            layer->setLayer(top_layer ? LayerShellQt::Window::LayerOverlay : LayerShellQt::Window::LayerBottom);
            // Ignore exclusive zones of top/bottom panels (Quickshell, Waybar, Plasma panel)
            // so monitor coordinates match screen_w_ x screen_h_ and never clip below the screen.
            layer->setExclusiveZone(-1);
            if (fullscreen) {
                layer->setAnchors(LayerShellQt::Window::Anchors(
                    LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorBottom |
                    LayerShellQt::Window::AnchorLeft | LayerShellQt::Window::AnchorRight));
                layer->setMargins(QMargins(0, 0, 0, 0));
                layer->setDesiredSize(QSize(0, 0));
            } else {
                layer->setAnchors(LayerShellQt::Window::Anchors(
                    LayerShellQt::Window::AnchorTop | LayerShellQt::Window::AnchorLeft));
                layer->setDesiredSize(widget->size());
            }
            layer->setKeyboardInteractivity(keyboard_exclusive
                ? LayerShellQt::Window::KeyboardInteractivityExclusive
                : LayerShellQt::Window::KeyboardInteractivityNone);
            layer->setActivateOnShow(keyboard_exclusive);
            layer->setCloseOnDismissed(false);
            if (screen) {
                layer->setScreen(screen);
                handle->setScreen(screen);
            }
        }
    } else {
        if (screen) handle->setScreen(screen);
#ifdef AIGIRL_HAS_XCB
        if (overlay_is_x11()) {
            apply_x11_ewmh_hints(widget, top_layer);
        }
#endif
    }
#endif
}

void overlay_post_show(QWidget* widget, bool top_layer, bool click_through) {
    if (!widget) return;
#ifdef _WIN32
    const bool kbd_excl = widget->property("aigirl_overlay_kbd_excl").toBool();
    enforce_win32_overlay_styles(widget, top_layer, kbd_excl, click_through);
#elif defined(__APPLE__)
    macos_overlay_post_show(widget, top_layer, click_through);
#elif defined(AIGIRL_HAS_XCB)
    if (overlay_is_x11()) {
        apply_x11_ewmh_hints(widget, top_layer);
#ifdef AIGIRL_HAS_XCB_SHAPE
        if (click_through) {
            apply_x11_input_shape(widget, {});
        }
#else
        (void)click_through;
#endif
    }
#else
    (void)top_layer;
    (void)click_through;
#endif
}

void overlay_set_size(QWidget* widget, int width, int height) {
    if (!widget) return;
    widget->setFixedSize(width, height);
#if !defined(_WIN32) && !defined(__APPLE__)
    if (overlay_is_supported() && widget->windowHandle()) {
        if (auto* layer = LayerShellQt::Window::get(widget->windowHandle())) {
            layer->setDesiredSize(QSize(width, height));
        }
    }
#endif
}

void overlay_set_monitor(QWidget* widget, QScreen* screen) {
    if (!widget || !screen) return;
    QWindow* handle = widget->windowHandle();
    if (!handle) {
        widget->winId();
        handle = widget->windowHandle();
    }
    if (!handle) return;
#if defined(_WIN32) || defined(__APPLE__)
    handle->setScreen(screen);
#else
    if (overlay_is_supported()) {
        const bool was_visible = widget->isVisible();
        if (auto* layer = LayerShellQt::Window::get(handle)) {
            if (layer->screen() == screen) return;
            if (was_visible) widget->hide();
            layer->setScreen(screen);
            handle->setScreen(screen);
            if (was_visible) widget->show();
        }
    } else {
        handle->setScreen(screen);
    }
#endif
}

QScreen* overlay_get_monitor(QWidget* widget) {
    if (!widget) return nullptr;
#if !defined(_WIN32) && !defined(__APPLE__)
    if (overlay_is_supported() && widget->windowHandle()) {
        if (auto* layer = LayerShellQt::Window::get(widget->windowHandle())) {
            if (auto* s = layer->screen()) return s;
        }
    }
#endif
    return widget->screen();
}

void overlay_set_layer(QWidget* widget, bool top_layer) {
    if (!widget) return;
#ifdef _WIN32
    const bool was_visible = widget->isVisible();
    Qt::WindowFlags flags = widget->windowFlags();
    flags |= Qt::FramelessWindowHint | Qt::Tool | Qt::NoDropShadowWindowHint;
    if (top_layer) {
        flags |= Qt::WindowStaysOnTopHint;
        flags &= ~Qt::WindowStaysOnBottomHint;
    } else {
        flags &= ~Qt::WindowStaysOnTopHint;
        flags |= Qt::WindowStaysOnBottomHint;
    }
    widget->setWindowFlags(flags);
    const bool kbd_excl = widget->property("aigirl_overlay_kbd_excl").toBool();
    const bool click_through = widget->property("aigirl_overlay_click_through").toBool();
    enforce_win32_overlay_styles(widget, top_layer, kbd_excl, click_through);
    if (was_visible) {
        widget->show();
        enforce_win32_overlay_styles(widget, top_layer, kbd_excl, click_through);
    }
#elif defined(__APPLE__)
    widget->setWindowFlag(Qt::WindowStaysOnTopHint, top_layer);
    widget->setWindowFlag(Qt::WindowStaysOnBottomHint, !top_layer);
    macos_overlay_set_layer(widget, top_layer);
#else
    if (overlay_is_supported() && widget->windowHandle()) {
        if (auto* layer = LayerShellQt::Window::get(widget->windowHandle())) {
            layer->setLayer(top_layer ? LayerShellQt::Window::LayerOverlay : LayerShellQt::Window::LayerBottom);
        }
    } else {
        const bool was_visible = widget->isVisible();
        widget->setWindowFlag(Qt::WindowStaysOnTopHint, top_layer);
        widget->setWindowFlag(Qt::WindowStaysOnBottomHint, !top_layer);
        if (was_visible) widget->show();
#ifdef AIGIRL_HAS_XCB
        if (overlay_is_x11()) {
            apply_x11_ewmh_hints(widget, top_layer);
        }
#endif
    }
#endif
}

void overlay_set_position(QWidget* widget, int monitor_x, int monitor_y, int x, int y) {
    if (!widget) return;
#if defined(_WIN32) || defined(__APPLE__)
    const QPoint target(monitor_x + x, monitor_y + y);
    if (widget->pos() != target) {
        widget->move(target);
    }
#else
    if (overlay_is_supported() && widget->windowHandle()) {
        if (auto* layer = LayerShellQt::Window::get(widget->windowHandle())) {
            const QMargins next(x, y, 0, 0);
            if (layer->margins() != next) {
                layer->setMargins(next);
                if (widget->isVisible()) widget->update();
            }
            return;
        }
    }
    if (overlay_is_x11()) {
        const QPoint target(monitor_x + x, monitor_y + y);
        if (widget->pos() != target) {
            widget->move(target);
        }
    }
#endif
}

void overlay_set_keyboard_exclusive(QWidget* widget, bool exclusive) {
    if (!widget) return;
    widget->setProperty("aigirl_overlay_kbd_excl", exclusive);
#ifdef _WIN32
    widget->setWindowFlag(Qt::WindowDoesNotAcceptFocus, !exclusive);
#elif defined(__APPLE__)
    widget->setWindowFlag(Qt::WindowDoesNotAcceptFocus, !exclusive);
    macos_overlay_set_keyboard_exclusive(widget, exclusive);
#else
    if (overlay_is_supported() && widget->windowHandle()) {
        if (auto* layer = LayerShellQt::Window::get(widget->windowHandle())) {
            layer->setKeyboardInteractivity(exclusive
                ? LayerShellQt::Window::KeyboardInteractivityExclusive
                : LayerShellQt::Window::KeyboardInteractivityNone);
            layer->setActivateOnShow(exclusive);
        }
    }
#endif
}

void overlay_set_click_through(QWidget* widget) {
    if (!widget) return;
    widget->setProperty("aigirl_overlay_click_through", true);
    widget->setAttribute(Qt::WA_TransparentForMouseEvents, true);
#ifdef _WIN32
    if (HWND hwnd = reinterpret_cast<HWND>(widget->winId())) {
        LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if ((ex & WS_EX_TRANSPARENT) == 0) {
            SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_TRANSPARENT);
        }
    }
    return;
#elif defined(__APPLE__)
    macos_overlay_set_click_through(widget, true);
    return;
#endif
    if (!(widget->windowFlags() & Qt::WindowTransparentForInput)) {
        const bool was_visible = widget->isVisible();
        widget->setWindowFlag(Qt::WindowTransparentForInput, true);
        if (was_visible) widget->show();
    }
    if (QWindow* handle = widget->windowHandle()) {
        handle->setFlags(handle->flags() | Qt::WindowTransparentForInput);
    }
#if !defined(_WIN32) && !defined(__APPLE__) && defined(AIGIRL_HAS_XCB) && defined(AIGIRL_HAS_XCB_SHAPE)
    if (overlay_is_x11()) {
        apply_x11_input_shape(widget, {});
    }
#endif
}

void overlay_set_input_rects(QWidget* widget, const std::vector<QRect>& rects) {
    if (!widget) return;
#if defined(_WIN32) || defined(__APPLE__)
    // On Windows and macOS (Cocoa clearColor non-opaque NSWindow), transparent overlay
    // windows natively pass mouse clicks through alpha=0 pixels to windows underneath.
    // Leaving QWindow::mask empty avoids clipping sprite edges or antialiased halos.
    if (QWindow* handle = widget->windowHandle(); handle && !handle->mask().isEmpty()) {
        handle->setMask(QRegion());
    }
    (void)rects;
    return;
#endif
#if !defined(_WIN32) && !defined(__APPLE__) && defined(AIGIRL_HAS_XCB) && defined(AIGIRL_HAS_XCB_SHAPE)
    if (overlay_is_x11()) {
        std::vector<QRect> non_empty;
        non_empty.reserve(rects.size());
        for (const auto& r : rects) {
            if (!r.isEmpty()) non_empty.push_back(r);
        }
        if (non_empty.empty()) non_empty.emplace_back(0, 0, 1, 1);
        if (apply_x11_input_shape(widget, non_empty)) {
            return;
        }
    }
#endif
    QRegion region;
    for (const auto& r : rects) {
        if (!r.isEmpty()) region += r;
    }
    if (region.isEmpty()) {
        // Fallback minimal pixel so Qt does not interpret empty QRegion as "unmasked full window".
        region = QRegion(0, 0, 1, 1);
    }
    if (QWindow* handle = widget->windowHandle()) {
        if (handle->mask() != region) {
            handle->setMask(region);
        }
    }
}

} // namespace aigirl

// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "window.hpp"
#include "audio.hpp"
#include "autostart.hpp"
#include "characters/catalog.hpp"
#include "characters/registry.hpp"
#include "characters/sprite.hpp"
#include "desktop_overlay.hpp"
#include "ipc.hpp"
#include "metrics.hpp"
#include "panel_ui.hpp"
#include "platform.hpp"
#include "portal_shortcuts.hpp"
#include "process.hpp"
#include "terminal_log.hpp"
#include "thread_status_client.hpp"
#include "updater.hpp"
#include "welcome_window.hpp"
#include "whats_new.hpp"
#ifdef __APPLE__
#include "platform/macos/macos_desktop.hpp"
#endif

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <numbers>
#include <random>

#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QCoreApplication>
#include <QCursor>
#include <QDialog>
#include <QEvent>
#include <QFont>
#include <QFontDatabase>
#include <QFontMetricsF>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QMenu>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QSystemTrayIcon>
#include <QVBoxLayout>
#include <QWindow>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace aigirl {
namespace {

constexpr int limits_width = 52;
constexpr int limits_height = 104;
constexpr double completion_duration = 2.0;
constexpr double pi = std::numbers::pi_v<double>;

QRect screen_work_rect(QScreen* s) {
    if (!s) return QRect(0, 0, 1920, 1080);
#if defined(_WIN32) || defined(__APPLE__)
    return s->availableGeometry();
#else
    return s->geometry();
#endif
}

std::string short_screen_name(QScreen* s) {
    if (!s) return {};
    std::string raw = s->name().toStdString();
    if (raw.rfind("\\\\.\\", 0) == 0) raw = raw.substr(4);
    return raw;
}

double get_time_sec() {
    auto now = std::chrono::steady_clock::now().time_since_epoch();
    return std::chrono::duration<double>(now).count();
}

std::optional<std::pair<int, int>> get_global_cursor_pos(HyprlandIPC& hypr) {
#if defined(_WIN32) || defined(__APPLE__)
    const QPoint pt = QCursor::pos();
    return std::make_pair(pt.x(), pt.y());
#else
    if (overlay_is_x11()) {
        const QPoint pt = QCursor::pos();
        return std::make_pair(pt.x(), pt.y());
    }
    if (const char* force_wl = std::getenv("AIGIRL_FORCE_WAYLAND_DRAG"); force_wl && *force_wl) {
        return std::nullopt;
    }
    return hypr.get_cursor_pos();
#endif
}

QString menu_stylesheet(const Palette& p) {
    const std::string c_surface = color_hex(p[Token::Surface]);
    const std::string c_text = color_hex(p[Token::TextPrimary]);
    const std::string c_border = color_hex(p[Token::Border]);
    const std::string c_accent = color_hex(p[Token::Accent]);
    const std::string c_on_accent = color_hex(p[Token::TextOnAccent]);
    const std::string cache_key = c_surface + "|" + c_text + "|" + c_border + "|" + c_accent + "|" + c_on_accent;
    static std::string last_key;
    static QString last_qss;
    if (cache_key == last_key && !last_qss.isEmpty()) return last_qss;

    last_key = cache_key;
#ifdef _WIN32
    // Use native Windows UI font to avoid DirectWrite scanning for missing Linux fonts on every popup.
    constexpr const char* kMenuFont = "\"Segoe UI\", sans-serif";
#else
    constexpr const char* kMenuFont = "\"Inter\", \"Adwaita Sans\", \"Noto Sans\", sans-serif";
#endif
    last_qss = QString::fromStdString(
        "QMenu {"
        "  background-color: " + c_surface + ";"
        "  color: " + c_text + ";"
        "  border: 1px solid " + c_border + ";"
        "  border-radius: 10px;"
        "  padding: 5px;"
        "  font-family: " + kMenuFont + ";"
        "  font-size: 13px;"
        "}"
        "QMenu::item {"
        "  padding: 6px 22px 6px 12px;"
        "  border-radius: 6px;"
        "}"
        "QMenu::item:selected {"
        "  background-color: " + c_accent + ";"
        "  color: " + c_on_accent + ";"
        "}"
        "QMenu::item:disabled {"
        "  color: " + color_hex(p[Token::TextSecondary]) + ";"
        "}"
        "QMenu::separator {"
        "  height: 1px;"
        "  background: " + c_border + ";"
        "  margin: 4px 8px;"
        "}");
    return last_qss;
}

class OverlayCanvasWidget : public QWidget {
public:
    std::function<void(QPainter&)> on_paint;
    std::function<bool(QMouseEvent*)> on_press;
    std::function<bool(QMouseEvent*)> on_move;
    std::function<bool(QMouseEvent*)> on_release;
    std::function<void()> on_cancel_drag;
    std::function<void(int, int)> on_resize;
    std::function<void()> on_close;

    explicit OverlayCanvasWidget(QWidget* parent = nullptr)
#if defined(_WIN32) || defined(__APPLE__)
        : QWidget(parent, Qt::FramelessWindowHint | Qt::Tool | Qt::NoDropShadowWindowHint) {
#else
        : QWidget(parent) {
#endif
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setMouseTracking(false);
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        QPainter painter(this);
        const QRect clip = event ? event->rect() : rect();
        painter.setClipRect(clip);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(clip, Qt::transparent);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
        if (on_paint) on_paint(painter);
    }

    void mousePressEvent(QMouseEvent* event) override {
        if (on_press && on_press(event)) {
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (on_move && on_move(event)) {
            event->accept();
            return;
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (on_release && on_release(event)) {
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void hideEvent(QHideEvent* event) override {
        if (on_cancel_drag) on_cancel_drag();
        QWidget::hideEvent(event);
    }

    void resizeEvent(QResizeEvent* ev) override {
        if (on_resize && ev) {
            on_resize(ev->size().width(), ev->size().height());
        }
        QWidget::resizeEvent(ev);
    }

    void closeEvent(QCloseEvent* event) override {
        if (on_close) {
            on_close();
            event->accept();
            return;
        }
        QWidget::closeEvent(event);
    }
};

} // namespace

std::filesystem::path resolve_app_icon_path() {
    std::error_code ec;
    std::vector<std::filesystem::path> icon_candidates;
#ifdef __APPLE__
    if (const auto res = macos_bundle_resources_dir(); !res.empty()) {
        icon_candidates.push_back(res / "assets/icon.png");
        icon_candidates.push_back(res / "icon.png");
    }
#endif
    if (auto exe = current_executable_path(); !exe.empty()) {
        const auto exe_dir = exe.parent_path();
        icon_candidates.push_back(exe_dir / "icon.png");
        icon_candidates.push_back(exe_dir / "assets/icon.png");
        const auto root = exe_dir.parent_path();
        icon_candidates.push_back(root / "icon.png");
        icon_candidates.push_back(root / "assets/icon.png");
    }
    icon_candidates.emplace_back("icon.png");
    icon_candidates.emplace_back("assets/icon.png");
    if (const auto home = user_home_dir(); !home.empty()) {
        const auto h = utf8_to_path(home);
        icon_candidates.push_back(h / "AIGirl/icon.png");
        icon_candidates.push_back(h / "AIGirl/assets/icon.png");
        icon_candidates.push_back(h / ".local/share/ai-girl/icon.png");
        icon_candidates.push_back(h / ".local/share/icons/hicolor/512x512/apps/aigirl.png");
    }
    for (const auto& icon_path : icon_candidates) {
        if (std::filesystem::is_regular_file(icon_path, ec)) {
            return icon_path;
        }
    }
    return {};
}

PetWindow::PetWindow(
    std::shared_ptr<ModelWatcher> watcher,
    float scale,
    bool layer_overlay,
    bool watch_env
) : watcher_(std::move(watcher)),
    scale_(scale),
    layer_overlay_(layer_overlay),
    watch_env_(watch_env) {

    set_thread_name("ai-girl");

    if (watcher_) {
        const auto& cfg = watcher_->get_config();
        wander_enabled_ = cfg.wander_enabled;
        sound_enabled_ = cfg.sound_enabled;
    }

    win_w_ = static_cast<int>(460 * scale_);
    win_h_ = static_cast<int>(420 * scale_);

#if !defined(_WIN32) && !defined(__APPLE__)
    fullscreen_canvas_ = overlay_is_supported();
#endif

    time_start_ = get_time_sec();
    last_tick_ = time_start_;
    next_blink_time_ = time_start_ + 3.0;
    if (watch_env_) watch_grace_until_ = time_start_ + 4.0;

    current_char_key_ = watcher_ ? watcher_->get_current_character() : character_for_model("", EnvKind::ANTIGRAVITY_APP);
    current_display_name_ = character_display_name(current_char_key_);
    character_ = get_character(current_char_key_);
    primary_slot_env_ = watcher_ ? watcher_->get_active_env() : EnvKind::ANTIGRAVITY_APP;
    themes_.set_appearance(appearance());
    themes_.select_character(current_char_key_);
    themes_.tick(get_time_sec(), false);

    apply_display_monitor_config(false);
    const QRect primary_mon = primary_workspace_rect();
    floor_y_ = floor_y_in(primary_mon);
    pos_x_ = primary_mon.left() + (primary_mon.width() - win_w_) * 0.5;
    pos_y_ = floor_y_;
    clamp_mascot_pos(pos_x_, pos_y_);
    if (watcher_) {
        const auto& cfg = watcher_->get_config();
        if (cfg.mascot_pos_x && std::isfinite(*cfg.mascot_pos_x)) {
            pos_x_ = *cfg.mascot_pos_x;
        }
        if (cfg.mascot_pos_y && std::isfinite(*cfg.mascot_pos_y)) {
            pos_y_ = *cfg.mascot_pos_y;
        }
        clamp_mascot_pos(pos_x_, pos_y_);
    }

    build_window();
    build_limits_window();
    setup_screen_watchers();
    setup_macos_tray();

    const char* no_agy_limits = std::getenv("AIGIRL_NO_AGY_LIMITS");
    if (!no_agy_limits || !*no_agy_limits) {
        agy_limits_client_ = std::make_unique<AntigravityLimitsClient>();
    }

    if (watcher_) {
        const char* custom_socket = std::getenv("AIGIRL_CODEX_APP_SERVER_SOCKET");
        const auto codex_home_path = std::filesystem::path(watcher_->get_codex_home());
        const auto socket_path = codex_home_path / "app-server-control/app-server-control.sock";
        thread_status_client_ = std::make_shared<ThreadStatusClient>(
            custom_socket && *custom_socket ? custom_socket : socket_path.string());

        const char* no_codex_limits = std::getenv("AIGIRL_NO_CODEX_LIMITS");
        if ((!no_codex_limits || !*no_codex_limits) && (!custom_socket || !*custom_socket)) {
            codex_limits_client_ = std::make_unique<LimitsClient>("", 20.0);
        }
        watcher_->set_on_model_changed([this](const std::string& key, const std::string& name, const std::string& ann) {
            on_model_changed(key, name, ann);
        });
        watcher_->set_on_activity_changed([this](PetState act, const std::string& reason) {
            on_activity_changed(act, reason);
        });
        watcher_->set_on_env_changed([this](EnvKind env) {
            on_env_changed(env);
        });
        watcher_->set_on_completed([this] {
            if (is_demo_running_ || !watcher_) return;
            const auto env = watcher_->get_active_env();
            for (auto& comp : companions_) {
                if (comp.active && comp.env && same_env_provider(*comp.env, env)) {
                    comp.completion_pending = true;
                    return;
                }
            }
            completion_pending_ = true;
        });
        watcher_->set_on_companion_completed([this](EnvKind sec) {
            if (is_demo_running_ || !watcher_) return;
            if (has_companion() && same_env_provider(primary_slot_env_, sec)) {
                completion_pending_ = true;
                return;
            }
            for (auto& comp : companions_) {
                if (comp.active && comp.env && same_env_provider(*comp.env, sec)) {
                    comp.completion_pending = true;
                    return;
                }
            }
        });
        watcher_->poll(true);
        sync_companion();
    }

    generate_sounds();
    start_async_process_monitor(current_process_id());

#ifndef AIGIRL_VERSION
#define AIGIRL_VERSION "v0.1.0-OB"
#endif
    updater_ = std::make_unique<UpdateManager>(AIGIRL_VERSION);
    if (watcher_) {
        const auto& cfg = watcher_->get_config();
        updater_->configure(cfg.update_repo, cfg.update_github_token, cfg.auto_check_updates);
    }
    updater_->on_changed = [this] { refresh_welcome(); };
    updater_->on_request_quit = [this] { quit(false); };
    updater_->should_relaunch_welcome = [this] { return is_welcome_visible(); };
    updater_->start_periodic_checks();

    config_save_timer_ = std::make_unique<QTimer>();
    config_save_timer_->setSingleShot(true);
    QObject::connect(config_save_timer_.get(), &QTimer::timeout, [this] {
        if (watcher_) save_config(watcher_->get_config());
    });

    // Warm character catalog cache so the first right-click context menu opens instantaneously.
    (void)list_character_infos();

    tick_timer_ = std::make_unique<QTimer>();
    tick_timer_->setTimerType(Qt::PreciseTimer);
    QObject::connect(tick_timer_.get(), &QTimer::timeout, [this] {
        if (!on_tick() && tick_timer_) tick_timer_->stop();
    });
    tick_timer_->start(16);

#ifdef __APPLE__
    macos_register_system_observers(
        [this] {
            system_sleeping_ = true;
            if (tick_timer_) tick_timer_->stop();
            terminal_log("INFO", "POWER", "macOS entering sleep; pausing timers");
        },
        [this] {
            system_sleeping_ = false;
            last_tick_ = get_time_sec();
            last_watch_check_ = 0.0;
            if (watcher_) watcher_->poll(true);
            if (!quitting_ && tick_timer_ && !tick_timer_->isActive()) {
                tick_timer_->start(on_battery_ ? 33 : 16);
            }
            terminal_log("INFO", "POWER", "macOS woke from sleep; resuming timers");
        },
        [this] {
            // NSWorkspace launch/terminate notification wakes process detection immediately.
            last_watch_check_ = 0.0;
        });
#endif
}

PetWindow::~PetWindow() {
    quitting_ = true;
#ifdef __APPLE__
    macos_unregister_system_observers();
#endif
    QObject::disconnect(screen_geom_conn_);
    for (auto& conn : screen_geom_conns_) QObject::disconnect(conn);
    screen_geom_conns_.clear();
    if (whats_new_popup_) {
        whats_new_popup_->close();
        whats_new_popup_.clear();
    }
    tray_icon_.reset();
    tray_menu_.reset();
    updater_.reset();
    stop_async_process_monitor();
    flush_appearance();
    if (tick_timer_) tick_timer_->stop();
    hypr_events_notifier_.reset();
#ifndef _WIN32
    if (hypr_events_fd_ >= 0) {
        close(hypr_events_fd_);
        hypr_events_fd_ = -1;
    }
#endif
    hyprland_.remove_panel_binding(panel_shortcut_);
    portal_shortcuts_.reset();
    if (panel_rules_applied_) hyprland_.set_panel_window_rule(false, false, false);
    if (watcher_) {
        watcher_->set_on_model_changed({});
        watcher_->set_on_activity_changed({});
        watcher_->set_on_env_changed({});
        watcher_->set_on_completed({});
        watcher_->set_on_secondary_completed({});
        watcher_->set_on_companion_completed({});
    }
    welcome_window_.reset();
    for (auto& comp : companions_) {
        delete comp.limits_win;
        comp.limits_win = nullptr;
        delete comp.win;
        comp.win = nullptr;
    }
    delete limits_win_;
    limits_win_ = nullptr;
    delete win_;
    win_ = nullptr;
    set_monitor(nullptr);
}

void PetWindow::watch_all_screens() {
    QObject::disconnect(screen_geom_conn_);
    for (auto& conn : screen_geom_conns_) QObject::disconnect(conn);
    screen_geom_conns_.clear();
    if (!win_) return;
    for (QScreen* s : QGuiApplication::screens()) {
        if (!s) continue;
        auto on_geom = [this](const QRect&) {
            if (quitting_) return;
            apply_display_monitor_config(true);
            refresh_welcome();
        };
#if defined(_WIN32) || defined(__APPLE__)
        screen_geom_conns_.push_back(QObject::connect(s, &QScreen::availableGeometryChanged, win_, on_geom));
#else
        screen_geom_conns_.push_back(QObject::connect(s, &QScreen::geometryChanged, win_, on_geom));
#endif
    }
}

void PetWindow::set_monitor(QScreen* mon) {
    QObject::disconnect(screen_geom_conn_);
    monitor_ = mon;
    if (monitor_ && win_ && !multi_monitor_span_) {
        auto on_geom = [this](const QRect&) {
            if (!monitor_ || quitting_) return;
            apply_display_monitor_config(true);
        };
#if defined(_WIN32) || defined(__APPLE__)
        screen_geom_conn_ = QObject::connect(monitor_, &QScreen::availableGeometryChanged, win_, on_geom);
#else
        screen_geom_conn_ = QObject::connect(monitor_, &QScreen::geometryChanged, win_, on_geom);
#endif
    }
}

void PetWindow::setup_screen_watchers() {
    auto* gui_app = qobject_cast<QGuiApplication*>(QCoreApplication::instance());
    if (!gui_app || !win_) return;
    watch_all_screens();
    auto resync_screens = [this](QScreen*) {
        if (quitting_) return;
        watch_all_screens();
        apply_display_monitor_config(true);
        refresh_welcome();
    };
    QObject::connect(gui_app, &QGuiApplication::screenAdded, win_, resync_screens);
    QObject::connect(gui_app, &QGuiApplication::screenRemoved, win_, resync_screens);
    QObject::connect(gui_app, &QGuiApplication::primaryScreenChanged, win_, resync_screens);
}

QRectF PetWindow::get_visible_char_bounds(const BaseCharacter* ch) const {
    const double cx = win_w_ / 2.0;
    const double char_cy = win_h_ - 140.0 * scale_;
    const double draw_dim = 270.0 * scale_;
    const double draw_x = cx - draw_dim / 2.0;
    const double draw_y = char_cy - draw_dim / 2.0;
    const BaseCharacter* target = ch ? ch : character_.get();
    const QRectF nb = target ? target->visible_sprite_bounds() : QRectF(0.25, 0.03, 0.50, 0.94);
    return QRectF(draw_x + nb.left() * draw_dim,
                  draw_y + nb.top() * draw_dim,
                  std::max(16.0, nb.width() * draw_dim),
                  std::max(16.0, nb.height() * draw_dim));
}

QRect PetWindow::primary_workspace_rect() const {
    if (!workspace_rects_.empty()) {
        if (QScreen* p = QGuiApplication::primaryScreen()) {
            const QRect pr = screen_work_rect(p).translated(-monitor_x_, -monitor_y_);
            for (const auto& r : workspace_rects_) {
                if (r == pr) return r;
            }
        }
        return workspace_rects_.front();
    }
    return QRect(0, 0, std::max(1, screen_w_), std::max(1, screen_h_));
}

QRect PetWindow::monitor_rect_for_pos(double x, double y, const BaseCharacter* ch) const {
    if (workspace_rects_.empty()) {
        return QRect(0, 0, std::max(1, screen_w_), std::max(1, screen_h_));
    }
    if (workspace_rects_.size() == 1) {
        return workspace_rects_.front();
    }
    const QRectF vis = get_visible_char_bounds(ch);
    const double vx = x + vis.center().x();
    const double vy = y + vis.center().y();

    for (const auto& r : workspace_rects_) {
        if (vx >= r.left() && vx < r.left() + r.width() &&
            vy >= r.top() && vy < r.top() + r.height()) {
            return r;
        }
    }

    QRect best = workspace_rects_.front();
    double best_dist2 = 1e30;
    for (const auto& r : workspace_rects_) {
        const double cx = std::clamp(vx, static_cast<double>(r.left()), static_cast<double>(r.left() + r.width() - 1));
        const double cy = std::clamp(vy, static_cast<double>(r.top()), static_cast<double>(r.top() + r.height() - 1));
        const double dx = vx - cx;
        const double dy = vy - cy;
        const double d2 = dx * dx + dy * dy;
        if (d2 < best_dist2) {
            best_dist2 = d2;
            best = r;
        }
    }
    return best;
}

bool PetWindow::has_neighbor_rect(const QRect& mon, int dx, int dy, double ref_x, double ref_y) const {
    if (workspace_rects_.size() <= 1) return false;
    constexpr int kSeamTol = 12;
    for (const auto& r : workspace_rects_) {
        if (r == mon) continue;
        if (dx < 0) {
            if (r.left() + r.width() <= mon.left() + kSeamTol &&
                r.left() + r.width() >= mon.left() - kSeamTol &&
                ref_y >= r.top() - 8.0 && ref_y <= r.top() + r.height() + 8.0) {
                return true;
            }
        } else if (dx > 0) {
            if (r.left() >= mon.left() + mon.width() - kSeamTol &&
                r.left() <= mon.left() + mon.width() + kSeamTol &&
                ref_y >= r.top() - 8.0 && ref_y <= r.top() + r.height() + 8.0) {
                return true;
            }
        } else if (dy < 0) {
            if (r.top() + r.height() <= mon.top() + kSeamTol &&
                r.top() + r.height() >= mon.top() - kSeamTol &&
                ref_x >= r.left() - 8.0 && ref_x <= r.left() + r.width() + 8.0) {
                return true;
            }
        } else if (dy > 0) {
            if (r.top() >= mon.top() + mon.height() - kSeamTol &&
                r.top() <= mon.top() + mon.height() + kSeamTol &&
                ref_x >= r.left() - 8.0 && ref_x <= r.left() + r.width() + 8.0) {
                return true;
            }
        }
    }
    return false;
}

double PetWindow::min_x_in(const QRect& mon, const BaseCharacter* ch) const {
    const QRectF vis = get_visible_char_bounds(ch);
    const double edge_pad = 2.0 * scale_;
    return static_cast<double>(mon.left()) - vis.left() + edge_pad;
}

double PetWindow::max_x_in(const QRect& mon, const BaseCharacter* ch) const {
    const QRectF vis = get_visible_char_bounds(ch);
    const double edge_pad = 2.0 * scale_;
    const double lo = static_cast<double>(mon.left()) - vis.left() + edge_pad;
    const double hi = static_cast<double>(mon.left() + mon.width()) - vis.right() - edge_pad;
    return std::max(lo, hi);
}

double PetWindow::min_y_in(const QRect& mon, const BaseCharacter* ch) const {
    const QRectF vis = get_visible_char_bounds(ch);
    const double edge_pad = 2.0 * scale_;
    return static_cast<double>(mon.top()) - vis.top() + edge_pad;
}

double PetWindow::floor_y_in(const QRect& mon, const BaseCharacter* ch) const {
    const QRectF vis = get_visible_char_bounds(ch);
    const double floor_pad = 4.0 * scale_;
    const double lo = min_y_in(mon, ch);
    const double hi = static_cast<double>(mon.top() + mon.height()) - vis.bottom() - floor_pad;
    return std::max(lo, hi);
}

double PetWindow::floor_y_for(double x, double y, const BaseCharacter* ch) const {
    return floor_y_in(monitor_rect_for_pos(x, y, ch), ch);
}

void PetWindow::clamp_mascot_pos(double& x, double& y, const BaseCharacter* ch) const {
    const QRect mon = monitor_rect_for_pos(x, y, ch);
    const QRectF vis = get_visible_char_bounds(ch);
    const double vx = x + vis.center().x();
    const double vy = y + vis.center().y();

    if (workspace_rects_.size() <= 1) {
        x = std::clamp(x, min_x_in(mon, ch), max_x_in(mon, ch));
        y = std::clamp(y, min_y_in(mon, ch), floor_y_in(mon, ch));
        return;
    }

    const bool has_left = has_neighbor_rect(mon, -1, 0, vx, vy);
    const bool has_right = has_neighbor_rect(mon, 1, 0, vx, vy);
    const bool has_top = has_neighbor_rect(mon, 0, -1, vx, vy);
    const bool has_bottom = has_neighbor_rect(mon, 0, 1, vx, vy);

    if (!has_left) x = std::max(x, min_x_in(mon, ch));
    if (!has_right) x = std::min(x, max_x_in(mon, ch));
    if (!has_top) y = std::max(y, min_y_in(mon, ch));
    if (!has_bottom) y = std::min(y, floor_y_in(mon, ch));

    // Ensure visual center never lands in dead space outside all monitors.
    const double nvx = x + vis.center().x();
    const double nvy = y + vis.center().y();
    bool inside_any = false;
    for (const auto& r : workspace_rects_) {
        if (nvx >= r.left() && nvx < r.left() + r.width() &&
            nvy >= r.top() && nvy < r.top() + r.height()) {
            inside_any = true;
            break;
        }
    }
    if (!inside_any) {
        x = std::clamp(x, min_x_in(mon, ch), max_x_in(mon, ch));
        y = std::clamp(y, min_y_in(mon, ch), floor_y_in(mon, ch));
    }
}

std::pair<double, double> PetWindow::walk_x_bounds_for(double x, double y, const BaseCharacter* ch) const {
    const QRect start = monitor_rect_for_pos(x, y, ch);
    const double pad = 6.0 * scale_;
    if (workspace_rects_.size() <= 1) {
        const double lo = min_x_in(start, ch) + pad;
        const double hi = std::max(lo, max_x_in(start, ch) - pad);
        return {lo, hi};
    }

    // Walk across all monitors horizontally connected to `start` (overlapping vertically).
    std::vector<QRect> chain = {start};
    bool expanded = true;
    while (expanded) {
        expanded = false;
        for (const auto& cand : workspace_rects_) {
            const bool already = std::any_of(chain.begin(), chain.end(), [&](const QRect& r) { return r == cand; });
            if (already) continue;
            for (const auto& cur : chain) {
                const int overlap_top = std::max(cur.top(), cand.top());
                const int overlap_bot = std::min(cur.top() + cur.height(), cand.top() + cand.height());
                if (overlap_bot - overlap_top < 40) continue;
                const bool touches_left = std::abs((cand.left() + cand.width()) - cur.left()) <= 16;
                const bool touches_right = std::abs(cand.left() - (cur.left() + cur.width())) <= 16;
                if (touches_left || touches_right) {
                    chain.push_back(cand);
                    expanded = true;
                    break;
                }
            }
        }
    }

    QRect leftmost = start;
    QRect rightmost = start;
    for (const auto& r : chain) {
        if (r.left() < leftmost.left()) leftmost = r;
        if (r.left() + r.width() > rightmost.left() + rightmost.width()) rightmost = r;
    }
    const double lo = min_x_in(leftmost, ch) + pad;
    const double hi = std::max(lo, max_x_in(rightmost, ch) - pad);
    return {lo, hi};
}

QScreen* PetWindow::find_neighbor_screen(QScreen* from, int dx, int dy) const {
    if (!from) return nullptr;
    const QRect fg = from->geometry();
    QScreen* best = nullptr;
    int best_gap = 1000000;
    for (QScreen* s : QGuiApplication::screens()) {
        if (!s || s == from) continue;
        const QRect g = s->geometry();
        if (dx < 0) {
            const int overlap = std::min(fg.bottom(), g.bottom()) - std::max(fg.top(), g.top());
            if (overlap < 40) continue;
            const int gap = fg.left() - (g.left() + g.width());
            if (gap >= -16 && gap <= 64 && std::abs(gap) < best_gap) {
                best_gap = std::abs(gap);
                best = s;
            }
        } else if (dx > 0) {
            const int overlap = std::min(fg.bottom(), g.bottom()) - std::max(fg.top(), g.top());
            if (overlap < 40) continue;
            const int gap = g.left() - (fg.left() + fg.width());
            if (gap >= -16 && gap <= 64 && std::abs(gap) < best_gap) {
                best_gap = std::abs(gap);
                best = s;
            }
        } else if (dy < 0) {
            const int overlap = std::min(fg.right(), g.right()) - std::max(fg.left(), g.left());
            if (overlap < 40) continue;
            const int gap = fg.top() - (g.top() + g.height());
            if (gap >= -16 && gap <= 64 && std::abs(gap) < best_gap) {
                best_gap = std::abs(gap);
                best = s;
            }
        } else if (dy > 0) {
            const int overlap = std::min(fg.right(), g.right()) - std::max(fg.left(), g.left());
            if (overlap < 40) continue;
            const int gap = g.top() - (fg.top() + fg.height());
            if (gap >= -16 && gap <= 64 && std::abs(gap) < best_gap) {
                best_gap = std::abs(gap);
                best = s;
            }
        }
    }
    return best;
}

bool PetWindow::try_wayland_screen_transfer(double& x, double& y, int dx, int dy, bool dragging, size_t comp_idx) {
    if (!fullscreen_canvas_ || !multi_monitor_span_ || !monitor_) return false;
    QScreen* next = find_neighbor_screen(monitor_, dx, dy);
    if (!next) return false;
    const QRect next_geom = screen_work_rect(next);
    set_monitor(next);
    monitor_x_ = next_geom.x();
    monitor_y_ = next_geom.y();
    screen_w_ = next_geom.width();
    screen_h_ = next_geom.height();
    workspace_rects_ = {QRect(0, 0, screen_w_, screen_h_)};
    const BaseCharacter* ch = (comp_idx < kMaxCompanions) ? companions_[comp_idx].character.get() : character_.get();
    floor_y_ = floor_y_in(workspace_rects_.front());
    if (dx > 0) x = min_x_in(workspace_rects_.front(), ch) + (dragging ? 4.0 : 8.0) * scale_;
    else if (dx < 0) x = max_x_in(workspace_rects_.front(), ch) - (dragging ? 4.0 : 8.0) * scale_;
    if (!dragging) {
        y = floor_y_in(workspace_rects_.front(), ch);
    } else {
        clamp_mascot_pos(x, y, ch);
    }
    prev_dirty_rect_ = QRect();
    if (win_) {
        overlay_set_monitor(win_, monitor_);
        if (comp_idx >= kMaxCompanions) {
            pos_x_ = x;
            pos_y_ = y;
        } else {
            clamp_mascot_pos(pos_x_, pos_y_);
        }
        reposition_primary();
    }
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        auto& comp = companions_[i];
        if (!comp.win) continue;
        comp.prev_dirty_rect = QRect();
        overlay_set_monitor(comp.win, monitor_);
        if (i == comp_idx) {
            comp.pos_x = x;
            comp.pos_y = y;
        } else {
            clamp_mascot_pos(comp.pos_x, comp.pos_y, comp.character.get());
            comp.pos_y = floor_y_for(comp.pos_x, comp.pos_y, comp.character.get());
        }
        reposition_companion(i);
    }
    return true;
}

void PetWindow::apply_display_monitor_config(bool preserve_global_pos) {
    const auto screens = QGuiApplication::screens();
    if (screens.isEmpty()) {
        workspace_rects_ = {QRect(0, 0, std::max(1, screen_w_), std::max(1, screen_h_))};
        floor_y_ = floor_y_in(workspace_rects_.front());
        return;
    }

    const std::string mode = watcher_ ? watcher_->get_config().display_monitor : "all";
    const bool want_all = (mode.empty() || mode == "all");
    const bool want_auto = (mode == "auto");

    const double old_gx = monitor_x_ + pos_x_;
    const double old_gy = monitor_y_ + pos_y_;
    const double old_floor = floor_y_for(pos_x_, pos_y_);
    const bool primary_on_floor = std::abs(pos_y_ - old_floor) < 6.0;
    const double old_ratio = screen_w_ > 0 ? std::clamp((pos_x_ + win_w_ * 0.5) / screen_w_, 0.05, 0.95) : 0.5;
    QScreen* old_monitor = monitor_.data();
    const bool old_span = multi_monitor_span_;

    struct SavedComp {
        double gx{0.0}, gy{0.0}, ratio{0.5};
        bool on_floor{true};
    };
    std::array<SavedComp, kMaxCompanions> saved_comps{};
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        const auto& c = companions_[i];
        saved_comps[i].gx = monitor_x_ + c.pos_x;
        saved_comps[i].gy = monitor_y_ + c.pos_y;
        saved_comps[i].on_floor = std::abs(c.pos_y - floor_y_for(c.pos_x, c.pos_y, c.character.get())) < 6.0;
        saved_comps[i].ratio = screen_w_ > 0 ? std::clamp((c.pos_x + win_w_ * 0.5) / screen_w_, 0.05, 0.95) : 0.5;
    }

    QScreen* primary = QGuiApplication::primaryScreen();
    if (!primary) primary = screens.front();

    QScreen* target_screen = primary;
    if (want_all && !fullscreen_canvas_) {
        multi_monitor_span_ = (screens.size() > 1);
        QRect union_rect;
        std::vector<QRect> raw_rects;
        raw_rects.reserve(static_cast<size_t>(screens.size()));
        for (QScreen* s : screens) {
            if (!s) continue;
            const QRect r = screen_work_rect(s);
            if (r.isEmpty()) continue;
            raw_rects.push_back(r);
            union_rect = union_rect.isEmpty() ? r : union_rect.united(r);
        }
        if (union_rect.isEmpty()) union_rect = screen_work_rect(primary);
        monitor_x_ = union_rect.x();
        monitor_y_ = union_rect.y();
        screen_w_ = union_rect.width();
        screen_h_ = union_rect.height();
        workspace_rects_.clear();
        for (const auto& r : raw_rects) {
            workspace_rects_.push_back(r.translated(-monitor_x_, -monitor_y_));
        }
        if (workspace_rects_.empty()) workspace_rects_.emplace_back(0, 0, screen_w_, screen_h_);
        std::sort(workspace_rects_.begin(), workspace_rects_.end(), [](const QRect& a, const QRect& b) {
            return a.left() != b.left() ? a.left() < b.left() : a.top() < b.top();
        });
        target_screen = primary;
        set_monitor(target_screen);
    } else {
        multi_monitor_span_ = want_all && fullscreen_canvas_ && (screens.size() > 1);
        if (want_all || want_auto) {
            if (monitor_ && screens.contains(monitor_.data())) {
                target_screen = monitor_.data();
            } else {
                target_screen = primary;
            }
        } else {
            QScreen* matched = nullptr;
            for (QScreen* s : screens) {
                if (s && s->name().toStdString() == mode) {
                    matched = s;
                    break;
                }
            }
            target_screen = matched ? matched : primary;
        }
        const QRect g = screen_work_rect(target_screen);
        monitor_x_ = g.x();
        monitor_y_ = g.y();
        screen_w_ = g.width();
        screen_h_ = g.height();
        workspace_rects_ = {QRect(0, 0, screen_w_, screen_h_)};
        set_monitor(target_screen);
    }

    floor_y_ = floor_y_in(primary_workspace_rect());

    if (!preserve_global_pos) return;

    const bool switched_single_monitor = !multi_monitor_span_ && !old_span && old_monitor && target_screen != old_monitor;
    if (switched_single_monitor) {
        const QRect mon = primary_workspace_rect();
        pos_x_ = mon.left() + mon.width() * old_ratio - win_w_ * 0.5;
        pos_y_ = floor_y_in(mon);
        clamp_mascot_pos(pos_x_, pos_y_);
    } else {
        pos_x_ = old_gx - monitor_x_;
        pos_y_ = old_gy - monitor_y_;
        clamp_mascot_pos(pos_x_, pos_y_);
        if (primary_on_floor) pos_y_ = floor_y_for(pos_x_, pos_y_);
    }

    prev_dirty_rect_ = QRect();
    if (win_) {
        if (!multi_monitor_span_ || fullscreen_canvas_) {
            overlay_set_monitor(win_, monitor_);
        }
        reposition_primary();
        update_input_shape();
    }
    if (limits_win_) {
        if (!multi_monitor_span_) overlay_set_monitor(limits_win_, monitor_);
        update_limits_window();
    }
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        auto& comp = companions_[i];
        if (!comp.win) continue;
        if (switched_single_monitor) {
            const QRect mon = primary_workspace_rect();
            comp.pos_x = mon.left() + mon.width() * saved_comps[i].ratio - win_w_ * 0.5;
            comp.pos_y = floor_y_in(mon, comp.character.get());
            clamp_mascot_pos(comp.pos_x, comp.pos_y, comp.character.get());
        } else {
            comp.pos_x = saved_comps[i].gx - monitor_x_;
            comp.pos_y = saved_comps[i].gy - monitor_y_;
            clamp_mascot_pos(comp.pos_x, comp.pos_y, comp.character.get());
            if (saved_comps[i].on_floor) comp.pos_y = floor_y_for(comp.pos_x, comp.pos_y, comp.character.get());
        }
        comp.prev_dirty_rect = QRect();
        if (!multi_monitor_span_ || fullscreen_canvas_) {
            overlay_set_monitor(comp.win, monitor_);
        }
        reposition_companion(i);
        update_companion_input_shape(i);
        if (comp.limits_win) {
            if (!multi_monitor_span_) overlay_set_monitor(comp.limits_win, monitor_);
            update_companion_limits_window(i);
        }
    }
    persist_mascot_position(false);
}

void PetWindow::set_display_monitor(const std::string& monitor_mode) {
    if (!watcher_) return;
    auto cfg = watcher_->get_config();
    const std::string normalized = monitor_mode.empty() ? "all" : monitor_mode;
    if (cfg.display_monitor == normalized) return;
    cfg.display_monitor = normalized;
    current_monitor_id_ = -1;
    watcher_->set_config(cfg);
    save_config(cfg);
    apply_display_monitor_config(true);
    if (normalized == "auto") {
        sync_monitor_to_bound_window();
    }
    refresh_welcome();
    if (terminal_log_enabled()) {
        terminal_log("EVENT", "DISPLAY", "display_monitor=" + normalized +
                     " | span=" + (multi_monitor_span_ ? "multi" : "single") +
                     " | rects=" + std::to_string(workspace_rects_.size()));
    }
}

void PetWindow::setup_macos_tray() {
#ifdef __APPLE__
    if (!QSystemTrayIcon::isSystemTrayAvailable()) return;
    tray_icon_ = std::make_unique<QSystemTrayIcon>();
    const auto icon_path = resolve_app_icon_path();
    if (!icon_path.empty()) {
        tray_icon_->setIcon(QIcon(QString::fromStdString(path_utf8(icon_path))));
    } else {
        tray_icon_->setIcon(QApplication::windowIcon());
    }
    tray_icon_->setToolTip(QStringLiteral("AIGirl"));

    tray_menu_ = std::make_unique<QMenu>();
    auto* open_panel = tray_menu_->addAction(QStringLiteral("Открыть панель управления"));
    QObject::connect(open_panel, &QAction::triggered, [this] { show_welcome(); });

    auto* toggle_mascot = tray_menu_->addAction(QStringLiteral("Показать / скрыть маскота"));
    QObject::connect(toggle_mascot, &QAction::triggered, [this] {
        if (is_mascot_visible()) {
            if (win_) win_->hide();
            if (limits_win_) limits_win_->hide();
            hide_all_companions();
        } else {
            if (is_welcome_visible()) hide_welcome();
            else show();
        }
    });

    auto* demo_action = tray_menu_->addAction(QStringLiteral("Демо"));
    QObject::connect(demo_action, &QAction::triggered, [this] { start_demo(); });

    tray_menu_->addSeparator();

    auto* autostart_action = tray_menu_->addAction(QStringLiteral("Автозапуск при входе"));
    autostart_action->setCheckable(true);
    autostart_action->setChecked(is_autostart_enabled());
    QObject::connect(autostart_action, &QAction::triggered, [this, autostart_action](bool checked) {
        if (!set_autostart_enabled(checked)) {
            autostart_action->setChecked(is_autostart_enabled());
        }
    });

    auto* diag_action = tray_menu_->addAction(QStringLiteral("Диагностика"));
    QObject::connect(diag_action, &QAction::triggered, [this] { show_diagnostics(); });

    auto* privacy_action = tray_menu_->addAction(QStringLiteral("Настройки конфиденциальности macOS…"));
    QObject::connect(privacy_action, &QAction::triggered, [] {
        macos_open_privacy_settings("screen_recording");
    });

    tray_menu_->addSeparator();

    auto* quit_action = tray_menu_->addAction(QStringLiteral("Выход"));
    QObject::connect(quit_action, &QAction::triggered, [this] { quit(true); });

    QObject::connect(tray_menu_.get(), &QMenu::aboutToShow, [this, autostart_action] {
        autostart_action->setChecked(is_autostart_enabled());
    });

    tray_icon_->setContextMenu(tray_menu_.get());
    tray_icon_->show();
#endif
}

void PetWindow::persist_mascot_position(bool immediate) {
    if (!watcher_) return;
    auto cfg = watcher_->get_config();
    cfg.mascot_pos_x = pos_x_;
    cfg.mascot_pos_y = pos_y_;
    watcher_->set_config(cfg);
    if (immediate) {
        if (config_save_timer_) config_save_timer_->stop();
        save_config(cfg);
    } else if (config_save_timer_) {
        config_save_timer_->start(600);
    }
}

void PetWindow::on_canvas_resized(int w, int h) {
    if (!fullscreen_canvas_ || w <= 0 || h <= 0) return;
    if (w == screen_w_ && h == screen_h_) return;
    const bool primary_on_floor = std::abs(pos_y_ - floor_y_for(pos_x_, pos_y_)) < 4.0;
    std::array<bool, kMaxCompanions> companions_on_floor{};
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        companions_on_floor[i] = std::abs(companions_[i].pos_y - floor_y_for(companions_[i].pos_x, companions_[i].pos_y, companions_[i].character.get())) < 4.0;
    }
    screen_w_ = w;
    screen_h_ = h;
    workspace_rects_ = {QRect(0, 0, screen_w_, screen_h_)};
    floor_y_ = floor_y_in(workspace_rects_.front());
    clamp_mascot_pos(pos_x_, pos_y_);
    if (primary_on_floor) pos_y_ = floor_y_for(pos_x_, pos_y_);
    prev_dirty_rect_ = QRect();
    update_input_shape();
    update_limits_window();
    invalidate_primary();
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        auto& comp = companions_[i];
        if (!comp.win) continue;
        clamp_mascot_pos(comp.pos_x, comp.pos_y, comp.character.get());
        if (companions_on_floor[i]) comp.pos_y = floor_y_for(comp.pos_x, comp.pos_y, comp.character.get());
        comp.prev_dirty_rect = QRect();
        update_companion_input_shape(i);
        update_companion_limits_window(i);
        invalidate_companion(i);
    }
    if (terminal_log_enabled()) {
        char buf[160];
        std::snprintf(buf, sizeof(buf), "canvas resized: %dx%d | floor_y=%.0f | pos=(%.0f,%.0f)",
                      screen_w_, screen_h_, floor_y_, pos_x_, pos_y_);
        terminal_log("INFO", "DISPLAY", buf);
    }
}

void PetWindow::invalidate_primary() {
    if (!win_) return;
    if (!fullscreen_canvas_) {
        win_->update();
        return;
    }
    const int pad = static_cast<int>(std::ceil(48.0 * scale_));
    QRect curr(static_cast<int>(std::floor(pos_x_)) - pad,
               static_cast<int>(std::floor(pos_y_)) - pad,
               win_w_ + pad * 2,
               win_h_ + pad * 2);
    if (limits_shown_) {
        const QPointF lp = limits_origin_for(pos_x_, pos_y_);
        const int lw = static_cast<int>(std::ceil(limits_width * scale_));
        const int lh = static_cast<int>(std::ceil(limits_height * scale_));
        curr = curr.united(QRect(static_cast<int>(std::floor(lp.x())) - 8,
                                 static_cast<int>(std::floor(lp.y())) - 8,
                                 lw + 16, lh + 16));
    }
    const QRect dirty = prev_dirty_rect_.isEmpty() ? win_->rect() : prev_dirty_rect_.united(curr);
    prev_dirty_rect_ = curr;
    win_->update(dirty.intersected(win_->rect()));
}

void PetWindow::invalidate_companion(size_t idx) {
    if (idx >= kMaxCompanions) return;
    auto& comp = companions_[idx];
    if (!comp.win) return;
    if (!fullscreen_canvas_) {
        comp.win->update();
        return;
    }
    const int pad = static_cast<int>(std::ceil(48.0 * scale_));
    QRect curr(static_cast<int>(std::floor(comp.pos_x)) - pad,
               static_cast<int>(std::floor(comp.pos_y)) - pad,
               win_w_ + pad * 2,
               win_h_ + pad * 2);
    if (comp.limits_shown) {
        const QPointF lp = limits_origin_for(comp.pos_x, comp.pos_y);
        const int lw = static_cast<int>(std::ceil(limits_width * scale_));
        const int lh = static_cast<int>(std::ceil(limits_height * scale_));
        curr = curr.united(QRect(static_cast<int>(std::floor(lp.x())) - 8,
                                 static_cast<int>(std::floor(lp.y())) - 8,
                                 lw + 16, lh + 16));
    }
    const QRect dirty = comp.prev_dirty_rect.isEmpty()
        ? comp.win->rect()
        : comp.prev_dirty_rect.united(curr);
    comp.prev_dirty_rect = curr;
    comp.win->update(dirty.intersected(comp.win->rect()));
}

void PetWindow::reposition_primary() {
    if (!win_) return;
    if (fullscreen_canvas_) {
        if (!is_dragging_) update_input_shape();
        invalidate_primary();
        return;
    }
    overlay_set_position(win_, monitor_x_, monitor_y_, static_cast<int>(std::lround(pos_x_)), static_cast<int>(std::lround(pos_y_)));
    if (limits_win_ && limits_shown_) {
        const QPointF lp = limits_origin_for(pos_x_, pos_y_);
        overlay_set_position(limits_win_, monitor_x_, monitor_y_,
                             static_cast<int>(std::lround(lp.x())),
                             static_cast<int>(std::lround(lp.y())));
    }
}

void PetWindow::reposition_companion(size_t idx) {
    if (idx >= kMaxCompanions) return;
    auto& comp = companions_[idx];
    if (!comp.win) return;
    if (fullscreen_canvas_) {
        if (!comp.is_dragging) update_companion_input_shape(idx);
        invalidate_companion(idx);
        return;
    }
    overlay_set_position(comp.win, monitor_x_, monitor_y_,
                         static_cast<int>(std::lround(comp.pos_x)), static_cast<int>(std::lround(comp.pos_y)));
    if (comp.limits_win && comp.limits_shown) {
        const QPointF lp = limits_origin_for(comp.pos_x, comp.pos_y);
        overlay_set_position(comp.limits_win, monitor_x_, monitor_y_,
                             static_cast<int>(std::lround(lp.x())),
                             static_cast<int>(std::lround(lp.y())));
    }
}

void PetWindow::set_watch_enabled(bool e) {
    watch_env_ = e;
    env_miss_count_ = 0;
    target_miss_count_ = 0;
    auto_close_pending_ = false;
    watch_grace_until_ = e ? (get_time_sec() + 4.0) : 0.0;
    if (e && is_watched_env_running()) {
        saw_running_agent_ = true;
    } else if (!e) {
        saw_running_agent_ = false;
    }
    if (terminal_log_enabled()) {
        terminal_log("EVENT", "WATCH", std::string("auto_close=") + (e ? "on" : "off") +
                     " | saw_agent=" + (saw_running_agent_ ? "true" : "false"));
    }
}

void PetWindow::cancel_primary_drag() {
    if (!press_pending_ && !is_dragging_) return;
    const bool was_dragging = is_dragging_;
    press_pending_ = false;
    is_dragging_ = false;
    prev_cursor_x_.reset();
    prev_cursor_y_.reset();
    if (was_dragging && state_ == PetState::DRAG) {
        const double cur_floor = floor_y_for(pos_x_, pos_y_);
        const double height_above_floor = cur_floor - pos_y_;
        if (height_above_floor > 25.0 * scale_) {
            fall_height_ = height_above_floor;
            fall_start_y_ = pos_y_;
            state_ = PetState::FALL;
            vy_ = 0.0;
        } else {
            pos_y_ = cur_floor;
            reposition_primary();
            state_ = watcher_ ? watcher_->get_display_activity_for(primary_slot_env_) : PetState::IDLE;
            vy_ = 0.0;
        }
    }
    update_input_shape();
}

void PetWindow::cancel_companion_drag(size_t idx) {
    if (idx >= kMaxCompanions) return;
    auto& comp = companions_[idx];
    if (!comp.press_pending && !comp.is_dragging) return;
    const bool was_dragging = comp.is_dragging;
    comp.press_pending = false;
    comp.is_dragging = false;
    comp.prev_cursor_x.reset();
    comp.prev_cursor_y.reset();
    if (was_dragging && comp.state == PetState::DRAG) {
        const double cur_floor = floor_y_for(comp.pos_x, comp.pos_y, comp.character.get());
        const double height_above_floor = cur_floor - comp.pos_y;
        if (height_above_floor > 25.0 * scale_) {
            comp.fall_height = height_above_floor;
            comp.fall_start_y = comp.pos_y;
            comp.state = PetState::FALL;
            comp.vy = 0.0;
        } else {
            comp.pos_y = cur_floor;
            reposition_companion(idx);
            comp.state = (watcher_ && comp.env) ? watcher_->get_display_activity_for(*comp.env) : PetState::IDLE;
            comp.vy = 0.0;
        }
    }
    update_companion_input_shape(idx);
}

void PetWindow::show() {
    if (win_) {
        prev_dirty_rect_ = QRect();
        win_->show();
        overlay_post_show(win_, layer_overlay_, false);
        update_limits_window();
        update_input_shape();
        invalidate_primary();
        if (has_companion() && is_multi_agent_enabled() && !panel_open_ && !is_demo_running_) {
            show_active_companions();
        }
    }
}

void PetWindow::show_welcome() {
    if (!welcome_window_) {
        welcome_window_ = std::make_unique<WelcomeWindow>(this);
    }
    welcome_window_->show();
    terminal_log("EVENT", "UI", "panel=open");
}

void PetWindow::set_watch_preference(bool enabled) {
    set_watch_enabled(enabled);
    watcher_->set_watch_preference(enabled);
    save_config(watcher_->get_config());
}

bool PetWindow::is_autostart_enabled() const {
    return aigirl::is_autostart_enabled();
}

bool PetWindow::set_autostart_enabled(bool enabled) {
    return aigirl::set_autostart_enabled(enabled);
}

void PetWindow::select_character(const std::optional<std::string>& key) {
    if (has_companion()) {
        select_character_for(primary_slot_env_, key);
        return;
    }
    watcher_->set_forced_character(key);
    save_config(watcher_->get_config());
    sync_companion();
    refresh_welcome();
}

void PetWindow::select_character_for(EnvKind env, const std::optional<std::string>& key) {
    watcher_->set_forced_character_for(env, key);
    save_config(watcher_->get_config());
    sync_companion();
    if (key.has_value()) play_sound("switch", sound_enabled_);
    refresh_welcome();
}

void PetWindow::hide_welcome() {
    if (welcome_window_) welcome_window_->hide();
    terminal_log("EVENT", "UI", "panel=closed");
}

void PetWindow::toggle_welcome() {
    if (is_welcome_visible()) hide_welcome();
    else show_welcome();
}

bool PetWindow::select_panel_page(std::string_view page) {
    show_welcome();
    return welcome_window_->select_page(page);
}

nlohmann::json PetWindow::panel_status() const {
    auto state = welcome_window_ ? welcome_window_->status() : nlohmann::json{{"visible", false}};
    state["hotkey"] = panel_hotkey_status_;
    return state;
}

bool PetWindow::is_mascot_visible() const { return win_ && win_->isVisible(); }

void PetWindow::set_panel_open(bool open) {
    if (panel_open_ == open) return;
    panel_open_ = open;
    apply_blur();
    if (open) {
        cancel_primary_drag();
        if (win_) win_->hide();
        if (limits_win_) limits_win_->hide();
        limits_shown_ = false;
        hide_all_companions();
    } else if (!quitting_ && win_) {
        prev_dirty_rect_ = QRect();
        win_->show();
        overlay_post_show(win_, layer_overlay_, false);
        update_input_shape();
        update_limits_window();
        invalidate_primary();
        if (has_companion() && !is_demo_running_) show_active_companions();
    }
}

void PetWindow::resize_mascot(double scale) {
    if (std::abs(scale - scale_) < 0.001 || !win_) return;
    const double old_win_w = win_w_;
    const double old_primary_floor = floor_y_for(pos_x_, pos_y_);
    const double center = pos_x_ + win_w_ / 2.0;
    const double lift = std::max(0.0, old_primary_floor - pos_y_);
    std::array<double, kMaxCompanions> sec_centers{};
    std::array<double, kMaxCompanions> sec_lifts{};
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        sec_centers[i] = companions_[i].pos_x + old_win_w / 2.0;
        sec_lifts[i] = std::max(0.0, floor_y_for(companions_[i].pos_x, companions_[i].pos_y, companions_[i].character.get()) - companions_[i].pos_y);
    }
    scale_ = static_cast<float>(scale);
    win_w_ = static_cast<int>(460 * scale_);
    win_h_ = static_cast<int>(420 * scale_);
    floor_y_ = floor_y_in(primary_workspace_rect());
    pos_x_ = center - win_w_ / 2.0;
    pos_y_ = floor_y_for(pos_x_, pos_y_) - lift;
    clamp_mascot_pos(pos_x_, pos_y_);
    if (!fullscreen_canvas_) {
        overlay_set_size(win_, win_w_, win_h_);
    } else {
        prev_dirty_rect_ = QRect();
    }
    reposition_primary();
    if (limits_win_) {
        overlay_set_size(limits_win_, static_cast<int>(limits_width * scale_), static_cast<int>(limits_height * scale_));
    }
    update_input_shape();
    update_limits_window();
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        auto& comp = companions_[i];
        if (!comp.win) continue;
        comp.pos_x = sec_centers[i] - win_w_ / 2.0;
        comp.pos_y = floor_y_for(comp.pos_x, comp.pos_y, comp.character.get()) - sec_lifts[i];
        clamp_mascot_pos(comp.pos_x, comp.pos_y, comp.character.get());
        if (!fullscreen_canvas_) {
            overlay_set_size(comp.win, win_w_, win_h_);
        } else {
            comp.prev_dirty_rect = QRect();
        }
        reposition_companion(i);
        if (comp.limits_win) {
            overlay_set_size(comp.limits_win, static_cast<int>(limits_width * scale_), static_cast<int>(limits_height * scale_));
        }
        update_companion_input_shape(i);
        update_companion_limits_window(i);
    }
}

void PetWindow::set_appearance(const AppearanceConfig& value) {
    const auto old = appearance();
    if (old == value) return;
    watcher_->set_appearance(value);
    themes_.set_appearance(value);
    if (value.mascot_scale != old.mascot_scale) resize_mascot(value.mascot_scale);
    if (value.mascot_opacity != old.mascot_opacity) {
        invalidate_primary();
        if (limits_win_) limits_win_->update();
        for (size_t i = 0; i < kMaxCompanions; ++i) {
            invalidate_companion(i);
            if (companions_[i].limits_win) companions_[i].limits_win->update();
        }
    }
    if (value.blur != old.blur || value.power_save != old.power_save || value.dim != old.dim) apply_blur();
    if (config_save_timer_) config_save_timer_->start(320);
    refresh_welcome();
}

void PetWindow::flush_appearance() {
    if (config_save_timer_ && config_save_timer_->isActive()) {
        config_save_timer_->stop();
        if (watcher_) save_config(watcher_->get_config());
    }
}

void PetWindow::apply_blur() {
    const auto& a = appearance();
    const bool blur = panel_open_ && a.blur && !a.power_save;
    const bool dim = panel_open_ && a.dim;
    if (!panel_rules_applied_ || blur != blur_applied_ || dim != dim_applied_) {
        if (hyprland_.set_panel_window_rule(true, blur, dim)) {
            panel_rules_applied_ = true;
            blur_applied_ = blur;
            dim_applied_ = dim;
        }
    }
}

std::tuple<float, float, float> PetWindow::theme_accent() const {
    const auto color = themes_.palette()[Token::Accent];
    return {static_cast<float>(color.r), static_cast<float>(color.g), static_cast<float>(color.b)};
}

void PetWindow::install_panel_shortcut(bool interactive) {
    (void)interactive;
    if (portal_shortcuts_) portal_shortcuts_->clear();
    hyprland_.remove_panel_binding(panel_shortcut_);
    panel_shortcut_ = {};
    panel_hotkey_status_ = "Горячая клавиша отключена.";
}

void PetWindow::init_panel_shortcut() {
    install_panel_shortcut(false);
    apply_blur();
#ifndef _WIN32
    hypr_events_fd_ = hyprland_.open_events();
    if (hypr_events_fd_ < 0) return;
    hypr_events_notifier_ = std::make_unique<QSocketNotifier>(hypr_events_fd_, QSocketNotifier::Read);
    QObject::connect(hypr_events_notifier_.get(), &QSocketNotifier::activated, [this] {
        auto close_events = [&]() {
            hypr_events_notifier_.reset();
            if (hypr_events_fd_ >= 0) {
                close(hypr_events_fd_);
                hypr_events_fd_ = -1;
            }
        };
        char buffer[2048];
        for (;;) {
            const auto size = read(hypr_events_fd_, buffer, sizeof(buffer));
            if (size == 0) {
                close_events();
                return;
            }
            if (size < 0) {
                if (errno == EINTR) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                close_events();
                return;
            }
            hypr_events_data_.append(buffer, static_cast<size_t>(size));
            if (hypr_events_data_.size() > 16384) hypr_events_data_.clear();
        }
        size_t end;
        while ((end = hypr_events_data_.find('\n')) != std::string::npos) {
            if (hypr_events_data_.starts_with("configreloaded>>")) {
                panel_rules_applied_ = false;
                blur_applied_ = false;
                dim_applied_ = false;
                apply_blur();
            }
            hypr_events_data_.erase(0, end + 1);
        }
    });
#endif
}

std::string PetWindow::set_panel_hotkey(const std::string& key) {
    auto a = appearance();
    const auto old = a.hotkey;
    a.hotkey = key;
    watcher_->set_appearance(a);
    install_panel_shortcut(true);
    if (!panel_hotkey_status_.starts_with("Горячая клавиша")) {
        a.hotkey = old;
        watcher_->set_appearance(a);
    } else {
        if (!panel_shortcut_.combination.empty()) a.hotkey = panel_shortcut_.combination;
        watcher_->set_appearance(a);
        save_config(watcher_->get_config());
    }
    return panel_hotkey_status_;
}

bool PetWindow::select_codex_session(std::string_view id) {
    if (!watcher_->select_session(id)) return false;
    save_config(watcher_->get_config());
    sync_companion();
    refresh_welcome();
    return true;
}

void PetWindow::show_diagnostics() {
    if (is_welcome_visible()) {
        welcome_window_->open_diagnostics();
        return;
    }
    auto* dialog = new QDialog();
    dialog->setAttribute(Qt::WA_DeleteOnClose, true);
    dialog->setWindowTitle(QStringLiteral("Диагностика AIGirl"));
    dialog->resize(760, 540);
    dialog->setStyleSheet(panel::stylesheet(themes_.palette()));
    auto* layout = new QVBoxLayout(dialog);
    auto* text = new QPlainTextEdit(dialog);
    text->setReadOnly(true);
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    layout->addWidget(text, 1);
    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    auto* refresh_btn = new QPushButton(QStringLiteral("Обновить"), dialog);
    auto* close_btn = new QPushButton(QStringLiteral("Закрыть"), dialog);
    buttons->addWidget(refresh_btn);
    buttons->addWidget(close_btn);
    layout->addLayout(buttons);

    auto load_snapshot = [this, text] {
        const auto snapshot = watcher_->diagnostics().dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
        text->setPlainText(QString::fromStdString(snapshot));
    };
    QObject::connect(refresh_btn, &QPushButton::clicked, dialog, load_snapshot);
    QObject::connect(close_btn, &QPushButton::clicked, dialog, &QDialog::close);
    load_snapshot();
    dialog->show();
}

void PetWindow::show_whats_new(const std::string& previous_version) {
    if (quitting_) return;
    if (std::string_view(AIGIRL_VERSION) == "v0.1.0-OB") return;
    if (!previous_version.empty()) {
        whats_new_previous_version_ = previous_version;
    }
    if (whats_new_popup_) {
        whats_new_popup_->raise();
        whats_new_popup_->activateWindow();
        return;
    }
    QWidget* anchor = (welcome_window_ && welcome_window_->is_visible()) ? welcome_window_->window_widget() : nullptr;
    whats_new_popup_ = create_whats_new_popup(AIGIRL_VERSION, themes_.palette(), anchor, whats_new_previous_version_);
}

void PetWindow::refresh_welcome() {
    if (welcome_window_ && welcome_window_->is_visible()) {
        welcome_window_->refresh();
    }
}

bool PetWindow::is_welcome_visible() const {
    return welcome_window_ && welcome_window_->is_visible();
}

void PetWindow::quit(bool user_initiated) {
    if (quitting_) return;
    quitting_ = true;
    persist_mascot_position(true);
    if (user_initiated) {
        mark_monitor_dismissed();
    } else {
        clear_monitor_dismissed();
    }
    terminal_log("INFO", "SHUTDOWN",
                 user_initiated
                     ? "PetWindow::quit() requested by user; suppressing monitor relaunch until AI apps close"
                     : "PetWindow::quit() automatic/signal shutdown; stopping timers and clients");
    if (tick_timer_) tick_timer_->stop();
    if (agy_limits_client_) agy_limits_client_->stop();
    if (codex_limits_client_) codex_limits_client_->stop();
    is_demo_running_ = false;
    if (whats_new_popup_) {
        whats_new_popup_->close();
        whats_new_popup_.clear();
    }
    if (welcome_window_) welcome_window_->hide(false);
    for (auto& comp : companions_) {
        if (comp.limits_win) comp.limits_win->hide();
        if (comp.win) comp.win->hide();
    }
    if (limits_win_) limits_win_->hide();
    if (win_) win_->hide();
    QCoreApplication::exit(0);
}

void PetWindow::build_window() {
    auto* canvas = new OverlayCanvasWidget();
    canvas->setWindowTitle(QStringLiteral("AIGirl"));
    if (fullscreen_canvas_) {
        canvas->resize(screen_w_, screen_h_);
    } else {
        canvas->setFixedSize(win_w_, win_h_);
    }

    const auto icon_path = resolve_app_icon_path();
    if (!icon_path.empty()) {
        canvas->setWindowIcon(QIcon(QString::fromStdString(path_utf8(icon_path))));
    } else {
        canvas->setWindowIcon(QIcon::fromTheme(QStringLiteral("aigirl")));
    }

    canvas->on_paint = [this](QPainter& painter) { on_draw(painter); };
    canvas->on_press = [this](QMouseEvent* ev) { return on_button_press(ev); };
    canvas->on_move = [this](QMouseEvent* ev) { return on_motion_notify(ev); };
    canvas->on_release = [this](QMouseEvent* ev) { return on_button_release(ev); };
    canvas->on_cancel_drag = [this] { cancel_primary_drag(); };
    canvas->on_resize = [this](int w, int h) { on_canvas_resized(w, h); };
    canvas->on_close = [this] { quit(); };

    win_ = canvas;
    overlay_init(win_, "aigirl", monitor_, layer_overlay_, fullscreen_canvas_, false, false);
    if (!fullscreen_canvas_) {
        overlay_set_position(win_, monitor_x_, monitor_y_, static_cast<int>(pos_x_), static_cast<int>(pos_y_));
    }
}

void PetWindow::apply_monitor_geometry(QScreen* mon, const QRect& geom) {
    if (!mon || (mon == monitor_ && !multi_monitor_span_ && geom.width() == screen_w_ && geom.height() == screen_h_)) return;
    multi_monitor_span_ = false;
    set_monitor(mon);
    monitor_x_ = geom.x();
    monitor_y_ = geom.y();
    screen_w_ = geom.width();
    screen_h_ = geom.height();
    workspace_rects_ = {QRect(0, 0, screen_w_, screen_h_)};
    floor_y_ = floor_y_in(workspace_rects_.front());
    clamp_mascot_pos(pos_x_, pos_y_);
    pos_y_ = floor_y_for(pos_x_, pos_y_);
    prev_dirty_rect_ = QRect();
    if (win_) {
        overlay_set_monitor(win_, monitor_);
        reposition_primary();
    }
    if (limits_win_) {
        overlay_set_monitor(limits_win_, monitor_);
        update_limits_window();
    }
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        auto& comp = companions_[i];
        if (comp.win) {
            clamp_mascot_pos(comp.pos_x, comp.pos_y, comp.character.get());
            comp.pos_y = floor_y_for(comp.pos_x, comp.pos_y, comp.character.get());
            comp.prev_dirty_rect = QRect();
            overlay_set_monitor(comp.win, monitor_);
            reposition_companion(i);
        }
        if (comp.limits_win) {
            overlay_set_monitor(comp.limits_win, monitor_);
            update_companion_limits_window(i);
        }
    }
}

void PetWindow::sync_monitor_to_bound_window() {
    if (!watcher_) return;
    const auto& cfg = watcher_->get_config();
    if (cfg.display_monitor != "auto") return;
    if (!cfg.follow_bound_monitor || cfg.target != BindingTarget::BOUND_WINDOW) return;
    const int target_mon_id = watcher_->get_environment_context().bound_monitor_id;
    if (target_mon_id < 0 || target_mon_id == current_monitor_id_) return;

    const auto hypr_mons = hyprland_.list_monitors();
    for (const auto& hm : hypr_mons) {
        if (hm.id != target_mon_id) continue;
        if (!hm.name.empty()) {
            const QString qname = QString::fromStdString(hm.name);
            for (QScreen* qmon : QGuiApplication::screens()) {
                if (qmon->name() == qname) {
                    current_monitor_id_ = target_mon_id;
#if defined(_WIN32) || defined(__APPLE__)
                    apply_monitor_geometry(qmon, qmon->availableGeometry());
#else
                    apply_monitor_geometry(qmon, qmon->geometry());
#endif
                    return;
                }
            }
        }
        for (QScreen* qmon : QGuiApplication::screens()) {
            const QRect rect = qmon->geometry();
            const double dpr = std::max(1.0, qmon->devicePixelRatio());
            if ((rect.x() == hm.x && rect.y() == hm.y) ||
                (static_cast<int>(std::lround(rect.x() * dpr)) == hm.x &&
                 static_cast<int>(std::lround(rect.y() * dpr)) == hm.y)) {
                current_monitor_id_ = target_mon_id;
#if defined(_WIN32) || defined(__APPLE__)
                apply_monitor_geometry(qmon, qmon->availableGeometry());
#else
                apply_monitor_geometry(qmon, rect);
#endif
                return;
            }
        }
    }
}

std::tuple<int, int, int, int> PetWindow::get_char_rect() const {
    float cx = win_w_ / 2.0f;
    float char_cy = win_h_ - 140.0f * scale_;
    float draw_w = 270.0f * scale_;
    float draw_h = 270.0f * scale_;
    float draw_y = char_cy - draw_h / 2.0f;

    int char_w = static_cast<int>(draw_w * 0.80f);
    int char_h = static_cast<int>(draw_h * 1.00f) + static_cast<int>(20.0f * scale_);
    int char_x = static_cast<int>(cx - char_w / 2.0f);
    int char_y = static_cast<int>(draw_y) - static_cast<int>(20.0f * scale_);
    return {char_x, char_y, char_w, char_h};
}

bool PetWindow::is_inside_char(double x, double y) const {
    auto [cx, cy, cw, ch] = get_char_rect();
    return (x >= cx && x <= cx + cw && y >= cy && y <= cy + ch);
}

void PetWindow::update_input_shape() {
    if (!win_) return;
    if (fullscreen_canvas_ && is_dragging_) {
        overlay_set_input_rects(win_, {QRect(0, 0, std::max(1, screen_w_), std::max(1, screen_h_))});
        return;
    }
    const int ox = fullscreen_canvas_ ? static_cast<int>(std::lround(pos_x_)) : 0;
    const int oy = fullscreen_canvas_ ? static_cast<int>(std::lround(pos_y_)) : 0;
    const QRect surface_bounds(0, 0, std::max(1, screen_w_), std::max(1, screen_h_));
    std::vector<QRect> rects;
    auto add_rect = [&](QRect r) {
        if (fullscreen_canvas_) r = r.intersected(surface_bounds);
        if (!r.isEmpty()) rects.push_back(r);
    };
    auto [cx, cy, cw, ch] = get_char_rect();
    add_rect(QRect(ox + cx, oy + cy, cw, ch));

    if (bubble_.is_visible()) {
        auto brect = bubble_.get_rect();
        if (!brect.is_empty()) {
            add_rect(QRect(ox + brect.x, oy + brect.y, brect.w, brect.h));
        }
    }

    input_bubble_rect_ = bubble_.get_rect();
    overlay_set_input_rects(win_, rects);
}

void PetWindow::set_wander_enabled(bool e) {
    wander_enabled_ = e;
    if (watcher_) {
        auto cfg = watcher_->get_config();
        cfg.wander_enabled = e;
        watcher_->set_config(cfg);
        save_config(cfg);
    }
}

void PetWindow::set_sound_enabled(bool e) {
    sound_enabled_ = e;
    if (watcher_) {
        auto cfg = watcher_->get_config();
        cfg.sound_enabled = e;
        watcher_->set_config(cfg);
        save_config(cfg);
    }
}

void PetWindow::apply_binding(const AppConfig& new_config, bool persist) {
    if (!watcher_) return;
    current_monitor_id_ = -1;
    watcher_->set_config(new_config);
    if (updater_) {
        updater_->configure(new_config.update_repo, new_config.update_github_token, new_config.auto_check_updates);
        updater_->start_periodic_checks();
    }
    if (persist) save_config(new_config);
    sync_monitor_to_bound_window();
    sync_companion();
    update_limits_window();
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        update_companion_limits_window(i);
    }
    refresh_welcome();
    if (terminal_log_enabled()) {
        std::string msg = "target=" + binding_target_to_string(new_config.target) +
                          " | persist=" + (persist ? "true" : "false") +
                          " | multi_agent=" + (new_config.multi_agent_mascots ? "on" : "off") +
                          " | tracks=[" +
                          (new_config.track_antigravity_app ? "agy-app," : "") +
                          (new_config.track_antigravity_cli ? "agy-cli," : "") +
                          (new_config.track_codex_app ? "codex-app," : "") +
                          (new_config.track_codex_cli ? "codex-cli," : "") +
                          (new_config.track_claude_cli ? "claude-cli," : "") +
                          (new_config.track_deepseek_harness ? "deepseek-harness" : "") + "]";
        if (!new_config.window.wm_class.empty()) msg += " | win=" + new_config.window.wm_class;
        if (!new_config.window.workspace_path.empty()) msg += " | ws=" + new_config.window.workspace_path;
        terminal_log("EVENT", "CONFIG", msg);
    }
}

void PetWindow::set_follow_bound_monitor(bool follow) {
    if (!watcher_) return;
    auto cfg = watcher_->get_config();
    cfg.follow_bound_monitor = follow;
    apply_binding(cfg, true);
}

void PetWindow::set_limits_visibility(LimitsVisibility vis) {
    if (!watcher_) return;
    auto cfg = watcher_->get_config();
    cfg.limits_visibility = vis;
    apply_binding(cfg, true);
}

bool PetWindow::is_multi_agent_enabled() const {
    return watcher_ ? watcher_->get_config().multi_agent_mascots : true;
}

void PetWindow::set_multi_agent_enabled(bool enabled) {
    if (!watcher_) return;
    auto cfg = watcher_->get_config();
    if (cfg.multi_agent_mascots == enabled) return;
    cfg.multi_agent_mascots = enabled;
    apply_binding(cfg, true);
}

const PetWindow::Companion* PetWindow::first_active_companion() const {
    for (const auto& comp : companions_) {
        if (comp.active && comp.env.has_value()) return &comp;
    }
    return nullptr;
}

bool PetWindow::has_companion() const {
    return first_active_companion() != nullptr;
}

size_t PetWindow::companion_count() const {
    size_t count = 0;
    for (const auto& comp : companions_) {
        if (comp.active && comp.env.has_value()) ++count;
    }
    return count;
}

std::optional<EnvKind> PetWindow::get_companion_env() const {
    if (const auto* comp = first_active_companion()) return comp->env;
    return std::nullopt;
}

std::vector<EnvKind> PetWindow::get_companion_envs() const {
    std::vector<EnvKind> out;
    for (const auto& comp : companions_) {
        if (comp.active && comp.env.has_value()) out.push_back(*comp.env);
    }
    return out;
}

const std::string& PetWindow::get_companion_char_key() const {
    static const std::string kEmpty;
    if (const auto* comp = first_active_companion()) return comp->char_key;
    return kEmpty;
}

std::vector<std::string> PetWindow::get_companion_char_keys() const {
    std::vector<std::string> out;
    for (const auto& comp : companions_) {
        if (comp.active && comp.env.has_value()) out.push_back(comp.char_key);
    }
    return out;
}

std::string PetWindow::get_companion_pose() const {
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        if (companions_[i].active && companions_[i].env.has_value()) {
            return sprite_state_key(get_companion_state(i), companions_[i].walk_dir);
        }
    }
    return sprite_state_key(PetState::IDLE, 1);
}

std::vector<PetWindow::ActiveSlotInfo> PetWindow::active_slots() const {
    std::vector<ActiveSlotInfo> out;
    const EnvKind p_env = has_companion() ? primary_slot_env_ : (watcher_ ? watcher_->get_active_env() : primary_slot_env_);
    out.push_back({p_env, current_char_key_, current_display_name_, true});
    for (const auto& comp : companions_) {
        if (comp.active && comp.env.has_value()) {
            out.push_back({*comp.env, comp.char_key, comp.display_name, false});
        }
    }
    return out;
}

nlohmann::json PetWindow::companion_status_json(size_t idx) const {
    if (idx >= kMaxCompanions || !watcher_) return {{"visible", false}};
    const auto& comp = companions_[idx];
    if (!comp.active || !comp.env) return {{"visible", false}};
    const EnvKind env = *comp.env;
    return {
        {"visible", comp.visible},
        {"env", env_kind_to_string(env)},
        {"env_label", env_kind_label(env)},
        {"character", comp.char_key},
        {"display_name", comp.display_name},
        {"raw_model", watcher_->environment_session(env).model},
        {"state", state_to_string(get_companion_state(idx))},
        {"activity", state_to_string(watcher_->get_activity_for(env))},
        {"position", {{"x", comp.pos_x}, {"y", comp.pos_y}}},
        {"limits_visible", comp.limits_shown},
        {"rate_limits", watcher_->get_rate_limits_for(env)},
        {"session_file", watcher_->get_session_path_for(env)}
    };
}

nlohmann::json PetWindow::secondary_status() const {
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        if (companions_[i].active && companions_[i].env.has_value()) {
            return companion_status_json(i);
        }
    }
    return {{"visible", false}};
}

nlohmann::json PetWindow::companions_status() const {
    nlohmann::json list = nlohmann::json::array();
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        if (companions_[i].active && companions_[i].env.has_value()) {
            list.push_back(companion_status_json(i));
        }
    }
    return list;
}

PetState PetWindow::get_state() const {
    if (completion_started_at_ > 0 && (panel_open_ ||
        (!is_dragging_ && state_ != PetState::FALL && state_ != PetState::BOUNCE)))
        return PetState::TASK_COMPLETE;
    return state_;
}

void PetWindow::force_petted(bool show_thanks) {
    completion_pending_ = false;
    completion_started_at_ = 0;
    state_ = PetState::PETTED;
    state_timer_ = show_thanks ? 1.3 : 4.0;
    pet_factor_ = 1.0;
    play_sound("petted", sound_enabled_);
    particle_system_.spawn_hearts(win_w_ / 2.0f, win_h_ - 240.0f * scale_, scale_);
    if (show_thanks) {
        bubble_.say(get_quote(current_char_key_, "thanks"), theme_accent(), 2.5f);
    }
    update_input_shape();
}

void PetWindow::on_petted() {
    state_ = PetState::PETTED;
    state_timer_ = 1.3;
    pet_factor_ = 1.0;
    play_sound("petted", sound_enabled_);
    particle_system_.spawn_hearts(win_w_ / 2.0f, win_h_ - 240.0f * scale_, scale_);
}

void PetWindow::on_env_changed(EnvKind new_env) {
    if (quitting_ || auto_close_pending_) return;
    if (terminal_log_enabled()) {
        const auto& ctx = watcher_->get_environment_context();
        std::string msg = "active=" + env_kind_to_string(new_env) + " (" + env_kind_label(new_env) + ")" +
                          " | focus=" + (ctx.focused_env ? env_kind_to_string(*ctx.focused_env) : "none") +
                          " | procs=[agy-app:" + (ctx.processes.antigravity_app ? "1" : "0") +
                          ", agy-cli:" + (ctx.processes.antigravity_cli ? "1" : "0") +
                          ", codex-app:" + (ctx.processes.codex_app ? "1" : "0") +
                          ", codex-cli:" + (ctx.processes.codex_cli ? "1" : "0") +
                          ", claude-cli:" + (ctx.processes.claude_cli ? "1" : "0") +
                          ", deepseek:" + (ctx.processes.deepseek_harness ? "1" : "0") + "]";
        terminal_log("EVENT", "ENV", msg);
    }
    if (!has_companion()) {
        primary_slot_env_ = new_env;
        completion_pending_ = false;
        completion_started_at_ = 0;
    }
    if (agy_limits_client_ && is_antigravity_env(new_env)) {
        agy_limits_client_->trigger_refresh();
    }
    if (is_codex_env(new_env)) {
        if (thread_status_client_) thread_status_client_->trigger_limits_refresh();
        if (codex_limits_client_) codex_limits_client_->trigger_refresh();
    }
    update_limits_window();
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        update_companion_limits_window(i);
    }
    refresh_welcome();
}

void PetWindow::on_model_changed(const std::string& char_key, const std::string& display_name, const std::string& announcement) {
    (void)announcement;
    if (quitting_ || auto_close_pending_) return;
    if (terminal_log_enabled() && watcher_) {
        const auto& sess = watcher_->current_session();
        std::string sid = sess.id.size() > 12 ? sess.id.substr(0, 12) + "..." : (sess.id.empty() ? "-" : sess.id);
        std::string msg = "char=" + char_key + " (\"" + display_name + "\")" +
                          " | raw=" + (watcher_->get_current_raw_model().empty() ? "-" : watcher_->get_current_raw_model()) +
                          " | effort=" + (sess.effort.empty() ? "-" : sess.effort) +
                          " | env=" + env_kind_to_string(watcher_->get_active_env()) +
                          " | mode=" + (sess.mode.empty() ? "-" : sess.mode) +
                          " | session=" + sid;
        if (const auto forced = watcher_->get_forced_character()) msg += " | forced=" + *forced;
        terminal_log("EVENT", "MODEL", msg);
    }
    themes_.select_character(char_key);
    if (has_companion()) {
        refresh_welcome();
        return;
    }
    const bool changed = current_char_key_ != char_key;
    const bool label_changed = current_display_name_ != display_name;
    current_char_key_ = char_key;
    current_display_name_ = display_name;
    if (changed) {
        const bool was_on_floor = std::abs(pos_y_ - floor_y_for(pos_x_, pos_y_)) < 4.0;
        character_ = get_character(char_key);
        floor_y_ = floor_y_in(primary_workspace_rect());
        clamp_mascot_pos(pos_x_, pos_y_);
        if (was_on_floor && !is_dragging_) {
            pos_y_ = floor_y_for(pos_x_, pos_y_);
            reposition_primary();
        }
        if (watcher_->get_forced_character())
            play_sound("switch", sound_enabled_);
        update_input_shape();
        if (win_) win_->update();
    }
    if (changed || label_changed) refresh_welcome();
}

void PetWindow::on_activity_changed(PetState new_activity, const std::string& reason) {
    if (terminal_log_enabled() && watcher_) {
        const auto& sess = watcher_->current_session();
        const auto forced_opt = watcher_->get_forced_activity();
        std::string msg = state_to_string(state_) + " -> " + state_to_string(new_activity) +
                          " | pose=" + get_pose() +
                          " | reason=" + (reason.empty() ? "-" : reason) +
                          " | event=" + (sess.last_event.empty() ? "-" : sess.last_event) +
                          " | forced=" + (forced_opt ? state_to_string(*forced_opt) : "none");
        terminal_log("EVENT", "STATE", msg);
    }
    const auto forced_act = watcher_ ? watcher_->get_forced_activity() : std::nullopt;
    const bool is_forced = forced_act.has_value() && *forced_act == new_activity;
    if (has_companion()) {
        sync_companion();
        return;
    }
    const bool busy = new_activity == PetState::THINKING || new_activity == PetState::READING ||
                      new_activity == PetState::WORKING || new_activity == PetState::NOTIFY;
    if (busy || (is_forced && new_activity != PetState::TASK_COMPLETE)) {
        completion_pending_ = false;
        completion_started_at_ = 0;
    }
    if (is_dragging_ || is_demo_running_) {
        return;
    }
    if (!is_forced && (state_ == PetState::FALL || state_ == PetState::BOUNCE)) {
        return;
    }

    const bool was_busy = (state_ == PetState::THINKING || state_ == PetState::READING ||
                           state_ == PetState::WORKING || state_ == PetState::NOTIFY);
    if (was_busy && (new_activity == PetState::IDLE || new_activity == PetState::PETTED) && watcher_) {
        if (agy_limits_client_ && is_antigravity_env(watcher_->get_active_env())) {
            agy_limits_client_->trigger_refresh();
        } else if (is_codex_env(watcher_->get_active_env())) {
            if (thread_status_client_) thread_status_client_->trigger_limits_refresh();
            if (codex_limits_client_) codex_limits_client_->trigger_refresh();
        }
    }

    if (new_activity == PetState::PETTED) {
        force_petted(!is_forced);
        return;
    }

    if (is_forced && new_activity == PetState::TASK_COMPLETE) {
        completion_pending_ = false;
        completion_started_at_ = get_time_sec();
        state_ = PetState::TASK_COMPLETE;
        if (!panel_open_) {
            particle_system_.spawn_stars(win_w_ / 2.0f, win_h_ - 140.0f * scale_, scale_, theme_accent());
        }
        return;
    }

    if (is_forced && (new_activity == PetState::WALK || new_activity == PetState::DRAG ||
                      new_activity == PetState::FALL || new_activity == PetState::BOUNCE)) {
        state_ = new_activity;
        state_timer_ = 2.0;
        return;
    }

    if (!is_forced && state_ == PetState::PETTED && state_timer_ > 0 && new_activity != PetState::NOTIFY) {
        return;
    }

    if (busy) {
        state_ = new_activity;
        if (new_activity == PetState::NOTIFY) {
            play_sound("notify", sound_enabled_);
        }
    } else if (new_activity == PetState::IDLE) {
        state_ = PetState::IDLE;
    }
}

bool PetWindow::is_high_lift() const {
    double threshold = high_lift_threshold_ * scale_;
    return fall_height_ >= threshold || cursor_vy_ > 500.0;
}

bool PetWindow::on_button_press(QMouseEvent* event) {
    const double ex = event->position().x();
    const double ey = event->position().y();
    const double lx = fullscreen_canvas_ ? (ex - pos_x_) : ex;
    const double ly = fullscreen_canvas_ ? (ey - pos_y_) : ey;
    const QPoint menu_pos = win_ ? win_->mapToGlobal(event->position().toPoint()) : event->globalPosition().toPoint();
    if (bubble_.is_visible() && bubble_.is_inside(lx, ly)) {
        if (event->button() == Qt::LeftButton) {
            bubble_.dismiss();
            update_input_shape();
            return true;
        } else if (event->button() == Qt::RightButton) {
            show_context_menu(menu_pos);
            return true;
        }
    }

    if (!is_inside_char(lx, ly)) {
        return false;
    }

    if (event->button() == Qt::LeftButton) {
        if (is_demo_running_) stop_demo();
        press_pending_ = true;
        press_position_ = {static_cast<int>(ex), static_cast<int>(ey)};
        drag_max_lift_ = std::max(0.0, floor_y_for(pos_x_, pos_y_) - pos_y_);
        if (state_ == PetState::WALK) state_ = watcher_->get_display_activity_for(primary_slot_env_);

        if (fullscreen_canvas_) {
            grab_offset_x_ = static_cast<int>(lx);
            grab_offset_y_ = static_cast<int>(ly);
            drag_cursor_x_ = ex;
            drag_cursor_y_ = ey;
            prev_cursor_x_ = ex;
            prev_cursor_y_ = ey;
        } else if (auto cur = get_global_cursor_pos(hyprland_)) {
            grab_offset_x_ = cur->first - monitor_x_ - static_cast<int>(pos_x_);
            grab_offset_y_ = cur->second - monitor_y_ - static_cast<int>(pos_y_);
            prev_cursor_x_ = cur->first - monitor_x_;
            prev_cursor_y_ = cur->second - monitor_y_;
        } else {
            grab_offset_x_ = static_cast<int>(ex);
            grab_offset_y_ = static_cast<int>(ey);
            prev_cursor_x_ = pos_x_ + grab_offset_x_;
            prev_cursor_y_ = pos_y_ + grab_offset_y_;
        }

        cursor_vx_ = 0.0;
        cursor_vy_ = 0.0;
        return true;
    } else if (event->button() == Qt::RightButton) {
        show_context_menu(menu_pos);
        return true;
    }

    return false;
}

bool PetWindow::on_motion_notify(QMouseEvent* event) {
    if ((press_pending_ || is_dragging_) && !(event->buttons() & Qt::LeftButton)) {
        cancel_primary_drag();
        return false;
    }
    const double ex = event->position().x();
    const double ey = event->position().y();
    if (press_pending_ && !is_dragging_) {
        const int dx = std::abs(static_cast<int>(ex) - press_position_.first);
        const int dy = std::abs(static_cast<int>(ey) - press_position_.second);
        if (dx + dy < QApplication::startDragDistance()) return true;
        if (!fullscreen_canvas_ && !overlay_can_position() && win_ && win_->windowHandle()) {
            press_pending_ = false;
            win_->windowHandle()->startSystemMove();
            return true;
        }
        is_dragging_ = true;
        state_ = PetState::DRAG;
        if (fullscreen_canvas_) {
            drag_cursor_x_ = ex;
            drag_cursor_y_ = ey;
            prev_cursor_x_ = ex;
            prev_cursor_y_ = ey;
            update_input_shape();
        } else {
            prev_cursor_x_.reset();
            prev_cursor_y_.reset();
        }
    }
    if (is_dragging_) {
        double target_x = 0.0, target_y = 0.0;
        if (fullscreen_canvas_) {
            drag_cursor_x_ = ex;
            drag_cursor_y_ = ey;
            target_x = ex - grab_offset_x_;
            target_y = ey - grab_offset_y_;
        } else if (auto cur = get_global_cursor_pos(hyprland_)) {
            target_x = cur->first - monitor_x_ - grab_offset_x_;
            target_y = cur->second - monitor_y_ - grab_offset_y_;
        } else {
            target_x = pos_x_ + (ex - grab_offset_x_);
            target_y = pos_y_ + (ey - grab_offset_y_);
        }

        pos_x_ = target_x;
        pos_y_ = target_y;
        if (fullscreen_canvas_ && multi_monitor_span_) {
            const QRect mon = primary_workspace_rect();
            if (pos_x_ < min_x_in(mon) - 18.0 * scale_) {
                if (try_wayland_screen_transfer(pos_x_, pos_y_, -1, 0, true)) {
                    drag_cursor_x_ = pos_x_ + grab_offset_x_;
                    return true;
                }
            } else if (pos_x_ > max_x_in(mon) + 18.0 * scale_) {
                if (try_wayland_screen_transfer(pos_x_, pos_y_, 1, 0, true)) {
                    drag_cursor_x_ = pos_x_ + grab_offset_x_;
                    return true;
                }
            }
        }
        clamp_mascot_pos(pos_x_, pos_y_);

        double current_lift = std::max(0.0, floor_y_for(pos_x_, pos_y_) - pos_y_);
        if (current_lift > drag_max_lift_) drag_max_lift_ = current_lift;

        reposition_primary();
        return true;
    }
    return false;
}

bool PetWindow::on_button_release(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && (press_pending_ || is_dragging_)) {
        const bool was_dragging = is_dragging_;
        press_pending_ = false;
        is_dragging_ = false;
        prev_cursor_x_ = std::nullopt;
        prev_cursor_y_ = std::nullopt;
        const double cur_floor = floor_y_for(pos_x_, pos_y_);

        if (!was_dragging) {
            on_petted();
            if (pos_y_ < cur_floor - 25.0 * scale_) {
                fall_height_ = std::max(0.0, cur_floor - pos_y_);
                fall_start_y_ = pos_y_;
                state_ = PetState::FALL;
                vy_ = 0.0;
            }
        } else {
            double height_above_floor = cur_floor - pos_y_;
            fall_height_ = std::max(0.0, height_above_floor);
            fall_start_y_ = pos_y_;

            if (height_above_floor <= 25.0 * scale_ && cursor_vy_ <= 150.0) {
                pos_y_ = cur_floor;
                reposition_primary();
                state_ = watcher_->get_display_activity_for(primary_slot_env_);
                vy_ = 0.0;
            } else if (height_above_floor > 0.0) {
                state_ = PetState::FALL;
                vy_ = std::max(0.0, cursor_vy_ * 0.4);
            } else {
                pos_y_ = cur_floor;
                reposition_primary();
                state_ = watcher_->get_display_activity_for(primary_slot_env_);
                vy_ = 0.0;
            }
            persist_mascot_position(false);
        }
        update_input_shape();
        return true;
    }
    return false;
}

void PetWindow::show_context_menu(const QPoint& global_pos, QWidget* anchor_win) {
    QWidget* parent_win = anchor_win ? anchor_win : win_;
    auto style_translucent_menu = [](QMenu* m) {
        if (!m) return;
        m->setWindowFlags(m->windowFlags() | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
        m->setAttribute(Qt::WA_TranslucentBackground, true);
    };
    auto make_submenu = [&](QMenu* parent, const QString& title) -> QMenu* {
        QMenu* sub = parent->addMenu(title);
        style_translucent_menu(sub);
        return sub;
    };

    auto* menu = new QMenu(parent_win);
    style_translucent_menu(menu);
    menu->setAttribute(Qt::WA_DeleteOnClose, true);
    menu->setStyleSheet(menu_stylesheet(themes_.palette()));

    const auto cfg = watcher_->get_config();
    const Companion* clicked_comp = nullptr;
    if (anchor_win) {
        for (const auto& comp : companions_) {
            if (comp.win == anchor_win && comp.active && comp.env.has_value()) {
                clicked_comp = &comp;
                break;
            }
        }
    }
    const bool from_companion = clicked_comp != nullptr;
    const bool any_companion = has_companion();
    const EnvKind clicked_env = from_companion ? *clicked_comp->env : (any_companion ? primary_slot_env_ : watcher_->get_active_env());

    // 1. Header + Environment status
    QAction* header = menu->addAction(QString::fromStdString(from_companion ? clicked_comp->display_name : current_display_name_));
    header->setEnabled(false);

    std::string env_line = "Среда: " + env_kind_label(clicked_env);
    if (cfg.target == BindingTarget::BOUND_WINDOW && !cfg.window.empty()) {
        env_line += " → " + (!cfg.window.wm_class.empty() ? cfg.window.wm_class : cfg.window.address);
    } else if (cfg.target != BindingTarget::AUTO) {
        env_line += " (привязана)";
    } else {
        env_line += " (Авто)";
    }
    QAction* env_info = menu->addAction(QString::fromStdString(env_line));
    env_info->setEnabled(false);
    menu->addSeparator();

    // 2. Control panel
    QAction* welcome_item = menu->addAction(QStringLiteral("Открыть панель управления"));
    QObject::connect(welcome_item, &QAction::triggered, [this] { show_welcome(); });
    menu->addSeparator();

    // 3. Character selection submenu(s)
    const auto characters = list_character_infos();
    auto add_char_submenu = [&](const std::string& label_text, std::optional<EnvKind> target_env) {
        QMenu* char_sub = make_submenu(menu, QString::fromStdString(label_text));
        auto* group = new QActionGroup(char_sub);
        group->setExclusive(true);

        const auto forced = target_env ? watcher_->get_forced_character_for(*target_env) : watcher_->get_forced_character();
        QAction* auto_item = char_sub->addAction(QStringLiteral("Авто (по активной модели)"));
        auto_item->setCheckable(true);
        auto_item->setChecked(!forced.has_value());
        group->addAction(auto_item);
        QObject::connect(auto_item, &QAction::triggered, [this, target_env] {
            if (target_env) select_character_for(*target_env, std::nullopt);
            else select_character(std::nullopt);
        });
        char_sub->addSeparator();

        for (const auto family : model_families) {
            QMenu* family_menu = nullptr;
            for (const auto& info : characters) {
                if (info.family != family) continue;
                if (!family_menu) {
                    family_menu = make_submenu(char_sub, QString::fromUtf8(model_family_label(family)));
                }
                QAction* citem = family_menu->addAction(QString::fromStdString(info.title));
                citem->setCheckable(true);
                citem->setChecked(forced == info.key);
                group->addAction(citem);
                QObject::connect(citem, &QAction::triggered, [this, key = info.key, target_env] {
                    if (target_env) select_character_for(*target_env, key);
                    else select_character(key);
                });
            }
        }
    };

    if (any_companion) {
        auto prov_name = [](EnvKind e) { return std::string(env_provider_label(e)); };
        add_char_submenu("Персонаж (" + prov_name(clicked_env) + ")", clicked_env);
        for (const auto& slot : active_slots()) {
            if (same_env_provider(slot.env, clicked_env)) continue;
            add_char_submenu("Персонаж (" + prov_name(slot.env) + ")", slot.env);
        }
    } else {
        add_char_submenu("Выбор персонажа", std::nullopt);
    }

    // 4. Activity submenu (all PetState values)
    QMenu* act_sub = make_submenu(menu, QStringLiteral("Состояние модели"));
    auto* act_group = new QActionGroup(act_sub);
    act_group->setExclusive(true);
    QAction* auto_act = act_sub->addAction(QStringLiteral("Авто (синхронизация со средой)"));
    auto_act->setCheckable(true);
    auto_act->setChecked(!watcher_->get_forced_activity().has_value());
    act_group->addAction(auto_act);
    QObject::connect(auto_act, &QAction::triggered, [this] {
        completion_pending_ = false;
        completion_started_at_ = 0;
        watcher_->set_forced_activity(std::nullopt);
        if (!is_dragging_ && !is_demo_running_) {
            state_ = watcher_->get_display_activity_for(primary_slot_env_);
        }
        if (win_) win_->update();
    });
    act_sub->addSeparator();

    const std::vector<std::pair<PetState, std::string>> act_states = {
        {PetState::IDLE, "Ожидание (Idle)"},
        {PetState::THINKING, "Мышление (Thinking)"},
        {PetState::READING, "Чтение данных (Reading)"},
        {PetState::WORKING, "Работа / Код (Working)"},
        {PetState::NOTIFY, "Уведомление (Notify)"},
        {PetState::TASK_COMPLETE, "Задача завершена (Task complete)"},
        {PetState::PETTED, "Ласка (Petted)"},
        {PetState::WALK, "Ходьба (Walk)"},
        {PetState::DRAG, "Перетаскивание (Drag)"},
        {PetState::FALL, "Падение (Fall)"},
        {PetState::BOUNCE, "Отскок (Bounce)"}
    };
    const auto forced_act = watcher_->get_forced_activity();
    for (const auto& [pst, plabel] : act_states) {
        QAction* aitem = act_sub->addAction(QString::fromStdString(plabel));
        aitem->setCheckable(true);
        aitem->setChecked(forced_act.has_value() && *forced_act == pst);
        act_group->addAction(aitem);
        QObject::connect(aitem, &QAction::triggered, [this, pst] { watcher_->set_forced_activity(pst); });
    }

    // 5. Quota limits visibility submenu
    QMenu* lim_sub = make_submenu(menu, QStringLiteral("Лимиты (5ч / неделя)"));
    auto* lim_group = new QActionGroup(lim_sub);
    lim_group->setExclusive(true);
    const std::pair<LimitsVisibility, const char*> lim_opts[] = {
        {LimitsVisibility::AUTO, "Авто (Antigravity, Codex и ClaudeCode)"},
        {LimitsVisibility::ALWAYS, "Всегда показывать"},
        {LimitsVisibility::HIDDEN, "Скрывать"}
    };
    for (const auto& [lvis, llabel] : lim_opts) {
        QAction* litem = lim_sub->addAction(QString::fromUtf8(llabel));
        litem->setCheckable(true);
        litem->setChecked(cfg.limits_visibility == lvis);
        lim_group->addAction(litem);
        QObject::connect(litem, &QAction::triggered, [this, lvis] { set_limits_visibility(lvis); });
    }

    // 6. Wander toggle
    QAction* wander_opt = menu->addAction(QStringLiteral("Гулять по рабочему столу"));
    wander_opt->setCheckable(true);
    wander_opt->setChecked(wander_enabled_);
    QObject::connect(wander_opt, &QAction::toggled, [this](bool checked) { set_wander_enabled(checked); });

    // 7. Multi-agent mode submenu
    QMenu* mode_sub = make_submenu(menu, QStringLiteral("Режим работы"));
    auto* mode_group = new QActionGroup(mode_sub);
    mode_group->setExclusive(true);
    QAction* multi_opt = mode_sub->addAction(QStringLiteral("Несколько девочек (все открытые агенты)"));
    multi_opt->setCheckable(true);
    multi_opt->setChecked(cfg.multi_agent_mascots);
    mode_group->addAction(multi_opt);
    QObject::connect(multi_opt, &QAction::triggered, [this] { set_multi_agent_enabled(true); });

    QAction* single_opt = mode_sub->addAction(QStringLiteral("Одна девочка (по активному окну)"));
    single_opt->setCheckable(true);
    single_opt->setChecked(!cfg.multi_agent_mascots);
    mode_group->addAction(single_opt);
    QObject::connect(single_opt, &QAction::triggered, [this] { set_multi_agent_enabled(false); });

    // 8. Sound toggle
    QAction* sound_opt = menu->addAction(QStringLiteral("Звуковые эффекты"));
    sound_opt->setCheckable(true);
    sound_opt->setChecked(sound_enabled_);
    QObject::connect(sound_opt, &QAction::toggled, [this](bool checked) { set_sound_enabled(checked); });

    // 9. Resources RAM
    const double rss_mb = Metrics::get_memory_rss_mb();
    QAction* res_item = menu->addAction(QString::fromStdString("Память: ОЗУ " + std::to_string(static_cast<int>(rss_mb)) + " MB"));
    res_item->setEnabled(false);

    // 10. Monitor selection submenu (when multiple screens are connected)
    const auto screens = QGuiApplication::screens();
    if (screens.size() > 1) {
        QMenu* mon_sub = make_submenu(menu, QStringLiteral("Монитор"));
        auto* mon_group = new QActionGroup(mon_sub);
        mon_group->setExclusive(true);
        const std::string cur_mon = cfg.display_monitor.empty() ? "all" : cfg.display_monitor;

        QAction* all_opt = mon_sub->addAction(QStringLiteral("Все мониторы (%1)").arg(screens.size()));
        all_opt->setCheckable(true);
        all_opt->setChecked(cur_mon == "all");
        mon_group->addAction(all_opt);
        QObject::connect(all_opt, &QAction::triggered, [this] { set_display_monitor("all"); });

        QAction* auto_opt = mon_sub->addAction(QStringLiteral("Авто (основной / за окном)"));
        auto_opt->setCheckable(true);
        auto_opt->setChecked(cur_mon == "auto");
        mon_group->addAction(auto_opt);
        QObject::connect(auto_opt, &QAction::triggered, [this] { set_display_monitor("auto"); });

        mon_sub->addSeparator();
        QScreen* primary = QGuiApplication::primaryScreen();
        int idx = 1;
        for (QScreen* s : screens) {
            if (!s) continue;
            const std::string raw = s->name().toStdString();
            const std::string short_name = short_screen_name(s);
            const QRect g = s->geometry();
            std::string lbl = "Монитор " + std::to_string(idx++);
            if (!short_name.empty()) lbl += " — " + short_name;
            lbl += " (" + std::to_string(g.width()) + "×" + std::to_string(g.height());
            if (s == primary) lbl += ", основной";
            lbl += ")";
            QAction* s_opt = mon_sub->addAction(QString::fromUtf8(lbl));
            s_opt->setCheckable(true);
            s_opt->setChecked(cur_mon == raw);
            mon_group->addAction(s_opt);
            QObject::connect(s_opt, &QAction::triggered, [this, raw] { set_display_monitor(raw); });
        }
    }

    // 11. Layer Shell
    QMenu* layer_sub = make_submenu(menu, QStringLiteral("Слой экрана"));
    auto* layer_group = new QActionGroup(layer_sub);
    layer_group->setExclusive(true);
    QAction* overlay_opt = layer_sub->addAction(QStringLiteral("Поверх всех окон (Overlay)"));
    overlay_opt->setCheckable(true);
    overlay_opt->setChecked(layer_overlay_);
    layer_group->addAction(overlay_opt);
    QObject::connect(overlay_opt, &QAction::triggered, [this] { set_layer(true); });

    QAction* bottom_opt = layer_sub->addAction(QStringLiteral("Под окнами / на обоях (Bottom)"));
    bottom_opt->setCheckable(true);
    bottom_opt->setChecked(!layer_overlay_);
    layer_group->addAction(bottom_opt);
    QObject::connect(bottom_opt, &QAction::triggered, [this] { set_layer(false); });

    menu->addSeparator();

    // 11. Quit
    QAction* quit_item = menu->addAction(QStringLiteral("Закрыть AIGirl"));
    QObject::connect(quit_item, &QAction::triggered, [this] { quit(); });

    menu->popup(global_pos);
}

void PetWindow::set_layer(bool overlay) {
    layer_overlay_ = overlay;
    terminal_log("EVENT", "UI", std::string("layer=") + (overlay ? "overlay" : "bottom"));
    overlay_set_layer(win_, overlay);
    if (limits_win_) overlay_set_layer(limits_win_, overlay);
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        if (companions_[i].win) overlay_set_layer(companions_[i].win, overlay);
        if (companions_[i].limits_win) overlay_set_layer(companions_[i].limits_win, overlay);
    }
    if (watcher_) {
        auto cfg = watcher_->get_config();
        cfg.layer_overlay = overlay;
        watcher_->set_config(cfg);
        save_config(cfg);
    }
}

namespace {

bool any_tracked_agent_running(const AppConfig& cfg, const ProcessSnapshot& procs) {
    return (cfg.track_antigravity_app && procs.antigravity_app) ||
           (cfg.track_antigravity_cli && procs.antigravity_cli) ||
           (cfg.track_codex_app && procs.codex_app) ||
           (cfg.track_codex_cli && procs.codex_cli) ||
           (cfg.track_claude_cli && procs.claude_cli) ||
           (cfg.track_deepseek_harness && procs.deepseek_harness);
}

bool is_explicit_target_running(const AppConfig& cfg, const ProcessSnapshot& procs, const HyprlandIPC& hypr) {
    switch (cfg.target) {
        case BindingTarget::ANTIGRAVITY_APP: return procs.antigravity_app;
        case BindingTarget::ANTIGRAVITY_CLI: return procs.antigravity_cli;
        case BindingTarget::CODEX_APP: return procs.codex_app;
        case BindingTarget::CODEX_CLI: return procs.codex_cli;
        case BindingTarget::CLAUDE_CLI: return procs.claude_cli;
        case BindingTarget::DEEPSEEK_HARNESS: return procs.deepseek_harness;
        case BindingTarget::BOUND_WINDOW:
            if (hypr.available()) {
                return hypr.find_window(cfg.window).has_value();
            }
            return is_window_class_running(cfg.window.wm_class);
        case BindingTarget::AUTO:
            return any_tracked_agent_running(cfg, procs);
    }
    return procs.has_any();
}

} // namespace

bool PetWindow::is_watched_env_running() const {
    if (!watcher_) return false;
    const auto& cfg = watcher_->get_config();
    const auto procs = detect_processes_fast(current_process_id());
    return is_explicit_target_running(cfg, procs, hyprland_) || any_tracked_agent_running(cfg, procs);
}

bool PetWindow::should_show_limits_for(EnvKind env) const {
    if (!watcher_) return false;
    if (is_deepseek_env(env)) return false;
    const auto vis = watcher_->get_config().limits_visibility;
    if (vis == LimitsVisibility::HIDDEN) return false;
    if (vis == LimitsVisibility::ALWAYS) return true;
    if (is_antigravity_env(env) || is_codex_env(env)) return true;
    if (is_claude_env(env)) {
        const auto rl = watcher_->get_rate_limits_for(env);
        return rl.contains("primary") || rl.contains("secondary");
    }
    return false;
}

bool PetWindow::should_show_limits() const {
    if (!watcher_) return false;
    return should_show_limits_for(primary_slot_env_);
}

bool PetWindow::on_tick() {
#ifdef __APPLE__
    if (system_sleeping_) return true;
#endif
    double now = get_time_sec();
#ifdef __APPLE__
    if (now - last_battery_check_ >= 30.0) {
        last_battery_check_ = now;
        on_battery_ = macos_is_on_battery();
    }
    if (tick_timer_) {
        bool high_motion = is_dragging_ || is_demo_running_ ||
                           state_ == PetState::FALL || state_ == PetState::BOUNCE;
        for (const auto& comp : companions_) {
            if (comp.is_dragging || comp.state == PetState::FALL || comp.state == PetState::BOUNCE) {
                high_motion = true;
            }
        }
        const int desired_ms = (on_battery_ && !high_motion && !panel_open_) ? 33 : 16;
        if (tick_timer_->interval() != desired_ms) {
            tick_timer_->setInterval(desired_ms);
        }
    }
#endif
    double dt = std::min(0.1, std::max(0.001, now - last_tick_));
    last_tick_ = now;
    double t = now - time_start_;
    themes_.tick(now, panel_open_);

    // Run auto-close process check BEFORE polling watcher / limits clients so that when all
    // tracked agents exit, we immediately freeze character/env switching instead of thrashing
    // mascots while counting down to auto-close.
    if (watch_env_ && (now - last_watch_check_) >= 0.25) {
        last_watch_check_ = now;
        const auto procs = detect_processes_fast(current_process_id());
        const auto& cfg = watcher_ ? watcher_->get_config() : AppConfig{};
        const bool target_alive = watcher_ && is_explicit_target_running(cfg, procs, hyprland_);
        const bool any_alive = watcher_ && any_tracked_agent_running(cfg, procs);

        // If the pinned agent closed while another tracked agent (e.g. Antigravity) is still
        // running on the desktop, debounce briefly before falling back to AUTO so shutting down
        // multiple agents together does not flash another character right before exit.
        if (watcher_ && cfg.target != BindingTarget::AUTO && !target_alive && any_alive) {
            if (++target_miss_count_ >= 2) {
                target_miss_count_ = 0;
                auto next_cfg = cfg;
                next_cfg.target = BindingTarget::AUTO;
                next_cfg.window = {};
                apply_binding(next_cfg, false);
            }
        } else {
            target_miss_count_ = 0;
        }

        if (target_alive || any_alive) {
            saw_running_agent_ = true;
            env_miss_count_ = 0;
            watch_grace_until_ = 0.0;
            auto_close_pending_ = false;
        } else if (!saw_running_agent_) {
            // Do not auto-close when the user manually opened AIGirl with no active AI
            // agents running yet; only start auto-closing after an agent has been seen.
            env_miss_count_ = 0;
            auto_close_pending_ = false;
        } else if (now >= watch_grace_until_) {
            auto_close_pending_ = true;
            if (++env_miss_count_ >= 4) {
                terminal_log("INFO", "WATCH", "no tracked AI agents running (4/4 misses); auto-closing");
                quit(false);
                return false;
            }
        } else {
            auto_close_pending_ = true;
        }
    }

    bool agy_active = watcher_ && is_antigravity_env(watcher_->get_active_env());
    bool codex_active = watcher_ && is_codex_env(watcher_->get_active_env());
    if (watcher_) {
        for (EnvKind env : watcher_->get_secondary_envs()) {
            if (is_antigravity_env(env)) agy_active = true;
            if (is_codex_env(env)) codex_active = true;
        }
    }
    auto apply_codex_limits = [&](const nlohmann::json& limits) {
        watcher_->update_account_limits(limits);
        if (panel_open_) refresh_welcome();
        else {
            update_limits_window();
            for (size_t i = 0; i < kMaxCompanions; ++i) {
                update_companion_limits_window(i);
                invalidate_companion(i);
            }
            invalidate_primary();
        }
    };
    if (!auto_close_pending_) {
        if (agy_limits_client_ && watcher_ && (agy_active || agy_limits_client_->is_busy())) {
            if (auto limits = agy_limits_client_->poll()) {
                watcher_->update_antigravity_limits(*limits);
                if (panel_open_) refresh_welcome();
                else {
                    update_limits_window();
                    for (size_t i = 0; i < kMaxCompanions; ++i) {
                        update_companion_limits_window(i);
                    }
                }
            }
        }
        if (thread_status_client_ && watcher_) {
            if (auto limits = thread_status_client_->take_limits()) {
                apply_codex_limits(*limits);
            }
        }
        if (codex_limits_client_ && watcher_) {
            const bool sock_connected = thread_status_client_ && thread_status_client_->is_connected();
            if (codex_active && !sock_connected) {
                static double next_codex_cfg_check = 0.0;
                static bool has_codex_cfg = false;
                static std::string last_codex_home;
                const auto cur_home = watcher_->get_codex_home();
                if (now >= next_codex_cfg_check || cur_home != last_codex_home) {
                    last_codex_home = cur_home;
                    next_codex_cfg_check = now + 2.0;
                    const auto hp = utf8_path(cur_home);
                    std::error_code ec1, ec2;
                    has_codex_cfg = std::filesystem::is_regular_file(hp / "auth.json", ec1) ||
                                    std::filesystem::is_regular_file(hp / "config.toml", ec2);
                }
                if (has_codex_cfg) {
                    if (auto limits = codex_limits_client_->poll()) {
                        apply_codex_limits(*limits);
                    }
                } else if (codex_limits_client_->is_busy()) {
                    codex_limits_client_->stop();
                }
            } else if (codex_limits_client_->is_busy()) {
                codex_limits_client_->stop();
            }
        }
    }

    if (is_demo_running_) update_demo(now);

    if (!is_demo_running_ && !auto_close_pending_ &&
        static_cast<int>(now * 4) != static_cast<int>((now - dt) * 4)) {
        if (watcher_) {
            const auto thread_id = codex_active ? watcher_->get_codex_thread_id() : std::string{};
            if (thread_status_client_) {
                watcher_->update_codex_runtime(thread_id, thread_status_client_->poll(thread_id, now, codex_active));
                watcher_->set_codex_transport(thread_status_client_->socket_path(), thread_status_client_->connection_status());
                watcher_->observe_app_server(thread_status_client_->take_events());
                if (auto limits = thread_status_client_->take_limits()) apply_codex_limits(*limits);
            }
            watcher_->poll();
            sync_monitor_to_bound_window();
            sync_companion();
        }
    }

    const auto forced_act = watcher_ ? watcher_->get_forced_activity() : std::nullopt;
    if (state_ == PetState::PETTED && !is_demo_running_ && forced_act != PetState::PETTED) {
        state_timer_ -= dt;
        if (state_timer_ <= 0.0) state_ = watcher_->get_display_activity_for(primary_slot_env_);
    }

    if (completion_started_at_ > 0 && forced_act != PetState::TASK_COMPLETE &&
        now - completion_started_at_ >= completion_duration) {
        completion_started_at_ = 0;
        if (panel_open_) refresh_welcome();
    }

    if (completion_pending_ && (panel_open_ ||
        (!is_dragging_ && state_ != PetState::FALL && state_ != PetState::BOUNCE))) {
        completion_pending_ = false;
        completion_started_at_ = now;
        if (state_ == PetState::WALK) state_ = PetState::IDLE;
        play_sound("notify", sound_enabled_);
        if (panel_open_) refresh_welcome();
        else particle_system_.spawn_stars(win_w_ / 2.0f, win_h_ - 140.0f * scale_, scale_, theme_accent());
    }

    if (!is_demo_running_) {
        for (auto& comp : companions_) {
            if (!comp.active) continue;
            const auto comp_activity = [&]() {
                return (watcher_ && comp.env) ? watcher_->get_display_activity_for(*comp.env) : PetState::IDLE;
            };
            if (comp.state == PetState::PETTED) {
                comp.state_timer -= dt;
                if (comp.state_timer <= 0.0) {
                    comp.state = comp_activity();
                    if (panel_open_) refresh_welcome();
                }
            }
            if (comp.completion_started_at > 0 && now - comp.completion_started_at >= completion_duration) {
                comp.completion_started_at = 0.0;
                if (panel_open_) refresh_welcome();
            }
            if (comp.completion_pending && (panel_open_ ||
                (!comp.is_dragging && comp.state != PetState::FALL && comp.state != PetState::BOUNCE))) {
                comp.completion_pending = false;
                comp.completion_started_at = now;
                if (comp.state == PetState::WALK) comp.state = PetState::IDLE;
                play_sound("notify", sound_enabled_);
                if (panel_open_) refresh_welcome();
                else {
                    const auto accent = themes_.character_palette(comp.char_key)[Token::Accent];
                    comp.particles.spawn_stars(win_w_ / 2.0f, win_h_ - 140.0f * scale_, scale_,
                        {static_cast<float>(accent.r), static_cast<float>(accent.g), static_cast<float>(accent.b)});
                }
            }
        }
    }

    if (panel_open_) {
        if (welcome_window_) welcome_window_->advance(now);
        return true;
    }

    bool prev_bvis = bubble_.is_visible();
    bubble_.update(now);
    bool new_bvis = bubble_.is_visible();
    if (prev_bvis != new_bvis) update_input_shape();

    particle_system_.update(static_cast<float>(dt));

    if (now > next_blink_time_) {
        blink_factor_ = 1.0;
        static std::mt19937 rng{std::random_device{}()};
        std::uniform_real_distribution<double> dist(2.5, 5.0);
        next_blink_time_ = now + dist(rng);
    } else {
        blink_factor_ = std::max(0.0, blink_factor_ - dt * 6.0);
    }

    pet_factor_ = std::max(0.0, pet_factor_ - dt * 1.5);

    if (is_dragging_) {
        double cur_x = 0.0;
        double cur_y = 0.0;
        if (fullscreen_canvas_) {
            cur_x = drag_cursor_x_;
            cur_y = drag_cursor_y_;
        } else {
            auto cur = get_global_cursor_pos(hyprland_);
            cur_x = cur ? cur->first - monitor_x_ : (pos_x_ + grab_offset_x_);
            cur_y = cur ? cur->second - monitor_y_ : (pos_y_ + grab_offset_y_);
        }

        if (prev_cursor_x_.has_value() && prev_cursor_y_.has_value() && dt > 0.001) {
            double inst_vx = (cur_x - *prev_cursor_x_) / dt;
            double inst_vy = (cur_y - *prev_cursor_y_) / dt;
            cursor_vx_ = cursor_vx_ * 0.35 + inst_vx * 0.65;
            cursor_vy_ = cursor_vy_ * 0.35 + inst_vy * 0.65;
        }
        prev_cursor_x_ = cur_x;
        prev_cursor_y_ = cur_y;

        double target_angle = std::max(-0.65, std::min(0.65, (cursor_vx_ / 900.0) * 0.60));
        target_angle += std::sin(t * 3.5) * 0.03;

        double k_spring = 150.0;
        double damping = 13.5;
        double accel = k_spring * (target_angle - drag_angle_) - damping * drag_angular_vel_;
        drag_angular_vel_ += accel * dt;
        drag_angle_ += drag_angular_vel_ * dt;
    } else if (is_demo_running_ && state_ == PetState::DRAG) {
        // Handled by demo glide
    } else {
        if (std::abs(drag_angle_) > 0.001 || std::abs(drag_angular_vel_) > 0.001) {
            double accel = -120.0 * drag_angle_ - 16.0 * drag_angular_vel_;
            drag_angular_vel_ += accel * dt;
            drag_angle_ += drag_angular_vel_ * dt;
        } else {
            drag_angle_ = 0.0;
            drag_angular_vel_ = 0.0;
        }
        prev_cursor_x_ = std::nullopt;
        prev_cursor_y_ = std::nullopt;
        cursor_vx_ = 0.0;
        cursor_vy_ = 0.0;
    }

    bool in_demo_drag = is_demo_running_ && state_ == PetState::DRAG;
    const double cur_floor = floor_y_for(pos_x_, pos_y_);
    if (!is_dragging_ && !in_demo_drag && forced_act != PetState::DRAG && pos_y_ < cur_floor - 1.0) {
        if (state_ != PetState::FALL && state_ != PetState::BOUNCE) {
            fall_height_ = std::max(fall_height_, cur_floor - pos_y_);
            fall_start_y_ = pos_y_;
            state_ = PetState::FALL;
        }
    }

    if (state_ == PetState::FALL) {
        vy_ += gravity_ * dt;
        pos_y_ += vy_ * dt;
        const double fall_floor = floor_y_for(pos_x_, pos_y_);
        if (pos_y_ >= fall_floor) {
            pos_y_ = fall_floor;
            vy_ = 0.0;

            if (forced_act == PetState::FALL) {
                state_ = PetState::FALL;
            } else if (is_high_lift()) {
                state_ = PetState::BOUNCE;
                state_timer_ = 0.35;
                play_sound("boing", sound_enabled_);
            } else {
                state_ = watcher_->get_display_activity_for(primary_slot_env_);
            }
        }
        reposition_primary();
    } else if (state_ == PetState::BOUNCE) {
        state_timer_ -= dt;
        if (state_timer_ <= 0.0 && !is_demo_running_ && forced_act != PetState::BOUNCE) {
            state_ = watcher_->get_display_activity_for(primary_slot_env_);
        }
    } else if (state_ == PetState::IDLE && !is_dragging_ && !press_pending_ && !is_demo_running_) {
        if (forced_act != PetState::IDLE && completion_started_at_ == 0 && wander_enabled_ && (std::rand() % 1000) < 15) {
            state_ = PetState::WALK;
            state_timer_ = 2.0 + (std::rand() % 300) / 100.0;
            const auto [wmin, wmax] = walk_x_bounds_for(pos_x_, pos_y_);
            if (pos_x_ <= wmin + 20.0) walk_dir_ = 1;
            else if (pos_x_ >= wmax - 20.0) walk_dir_ = -1;
            else walk_dir_ = (std::rand() % 2 == 0) ? 1 : -1;
        }
    } else if (state_ == PetState::WALK && !is_dragging_) {
        state_timer_ -= dt;
        walk_phase_ += dt * 3.0;
        pos_x_ += walk_speed_ * walk_dir_ * dt;

        const auto [wmin, wmax] = walk_x_bounds_for(pos_x_, pos_y_);
        bool transferred_screen = false;
        if (pos_x_ <= wmin) {
            if (fullscreen_canvas_ && multi_monitor_span_ && walk_dir_ < 0 &&
                try_wayland_screen_transfer(pos_x_, pos_y_, -1, 0, false)) {
                transferred_screen = true;
            } else {
                pos_x_ = wmin;
                walk_dir_ = 1;
            }
        } else if (pos_x_ >= wmax) {
            if (fullscreen_canvas_ && multi_monitor_span_ && walk_dir_ > 0 &&
                try_wayland_screen_transfer(pos_x_, pos_y_, 1, 0, false)) {
                transferred_screen = true;
            } else {
                pos_x_ = wmax;
                walk_dir_ = -1;
            }
        }

        if (!transferred_screen && !is_demo_running_) {
            const double walk_floor = floor_y_for(pos_x_, pos_y_);
            if (pos_y_ < walk_floor - 4.0) {
                fall_height_ = walk_floor - pos_y_;
                fall_start_y_ = pos_y_;
                vy_ = 0.0;
                state_ = PetState::FALL;
            } else if (std::abs(pos_y_ - walk_floor) > 0.5) {
                pos_y_ = walk_floor;
            }
        }

        reposition_primary();
        if (state_ == PetState::WALK && state_timer_ <= 0.0 && forced_act != PetState::WALK) {
            state_ = PetState::IDLE;
        }
    }

    const auto& app_cfg = appearance();
    const bool primary_high_motion =
        is_demo_running_ || is_dragging_ ||
        state_ == PetState::WALK || state_ == PetState::FALL || state_ == PetState::BOUNCE ||
        state_ == PetState::PETTED || state_ == PetState::NOTIFY || state_ == PetState::TASK_COMPLETE ||
        std::abs(drag_angle_) > 0.002 || std::abs(drag_angular_vel_) > 0.002 ||
        particle_system_.has_active() || bubble_.is_visible() || (prev_bvis != new_bvis);
    const bool primary_ambient_anim = app_cfg.animate && !app_cfg.power_save;
    if (primary_high_motion || (primary_ambient_anim && (now - last_primary_paint_) >= 0.032)) {
        last_primary_paint_ = now;
        invalidate_primary();
    }
    const bool limits_animating = app_cfg.animate && !app_cfg.power_save && app_cfg.particles > 0.01;
    if (!limits_shown_ || !should_show_limits() ||
        (limits_animating && (now - last_limits_paint_) >= 0.050)) {
        last_limits_paint_ = now;
        update_limits_window();
    }
    if (!is_demo_running_) {
        for (size_t i = 0; i < kMaxCompanions; ++i) {
            if (companions_[i].visible) update_companion(i, now, dt, t);
        }
    }
    if (terminal_log_enabled()) {
        poll_terminal_telemetry(now);
    }
    return true;
}

void PetWindow::log_startup_snapshot() const {
    if (!terminal_log_enabled() || !watcher_) return;
    const auto& cfg = watcher_->get_config();
    std::string mon_name = monitor_ ? monitor_->name().toStdString() : "-";
    if (mon_name.empty()) mon_name = "-";
    char disp_buf[256];
    std::snprintf(disp_buf, sizeof(disp_buf),
                  "monitor=%s | geom=%dx%d%+d%+d | canvas=%s | win=%dx%d | scale=%.2f | floor_y=%.0f | pos=(%.0f,%.0f) | layer=%s",
                  mon_name.c_str(), screen_w_, screen_h_, monitor_x_, monitor_y_,
                  fullscreen_canvas_ ? "fullscreen" : "compact",
                  win_w_, win_h_, scale_, floor_y_, pos_x_, pos_y_,
                  layer_overlay_ ? "overlay" : "bottom");
    terminal_log("INFO", "DISPLAY", disp_buf);

    std::string tracks;
    if (cfg.track_antigravity_app) tracks += "agy-app,";
    if (cfg.track_antigravity_cli) tracks += "agy-cli,";
    if (cfg.track_codex_app) tracks += "codex-app,";
    if (cfg.track_codex_cli) tracks += "codex-cli,";
    if (cfg.track_claude_cli) tracks += "claude-cli,";
    if (cfg.track_deepseek_harness) tracks += "deepseek-harness,";
    if (!tracks.empty()) tracks.pop_back();
    std::string cfg_msg = "target=" + binding_target_to_string(cfg.target) +
                          " | multi_agent=" + (cfg.multi_agent_mascots ? "on" : "off") +
                          " | watch=" + (watch_env_ ? "on" : "off") +
                          " | autostart=" + (is_autostart_enabled() ? "on" : "off") +
                          " | sound=" + (sound_enabled_ ? "on" : "off") +
                          " | wander=" + (wander_enabled_ ? "on" : "off") +
                          " | welcome=" + (cfg.show_welcome_on_start ? "on" : "off") +
                          " | tracks=[" + tracks + "]" +
                          " | codex_home=" + watcher_->get_codex_home();
    terminal_log("INFO", "CONFIG", cfg_msg);

    const auto& sess = watcher_->current_session();
    std::string sid = sess.id.size() > 12 ? sess.id.substr(0, 12) + "..." : (sess.id.empty() ? "-" : sess.id);
    std::string state_msg = "env=" + env_kind_to_string(watcher_->get_active_env()) +
                            " | char=" + current_char_key_ + " (\"" + current_display_name_ + "\")" +
                            " | raw=" + (watcher_->get_current_raw_model().empty() ? "-" : watcher_->get_current_raw_model()) +
                            " | effort=" + (sess.effort.empty() ? "-" : sess.effort) +
                            " | state=" + state_to_string(get_state()) +
                            " | session=" + sid;
    terminal_log("INFO", "STATE", state_msg);
}

void PetWindow::poll_terminal_telemetry(double now) {
    if (!watcher_) return;
    if (telemetry_.last_poll_at >= 0.0 && (now - telemetry_.last_poll_at) < 0.5) return;
    telemetry_.last_poll_at = now;

    auto fmt_limits = [](const nlohmann::json& rl) -> std::string {
        auto pct = [](const nlohmann::json& w) -> std::string {
            if (!w.is_object() || !w.contains("remaining_percent") || !w["remaining_percent"].is_number()) return "-";
            return std::to_string(static_cast<int>(std::lround(w["remaining_percent"].get<double>()))) + "%";
        };
        if (rl.contains("primary") || rl.contains("secondary")) {
            std::string out = "5h=" + pct(rl.value("primary", nlohmann::json::object())) +
                              " week=" + pct(rl.value("secondary", nlohmann::json::object()));
            if (const auto src = rl.value("source", ""); !src.empty()) out += " src=" + src;
            return out;
        }
        if (rl.contains("usage_status") && rl["usage_status"].is_string()) {
            return "status=" + rl["usage_status"].get<std::string>();
        }
        return "none";
    };

    const auto& ctx = watcher_->get_environment_context();
    const std::string procs_str =
        "agy-app:" + std::string(ctx.processes.antigravity_app ? "1" : "0") +
        " agy-cli:" + std::string(ctx.processes.antigravity_cli ? "1" : "0") +
        " codex-app:" + std::string(ctx.processes.codex_app ? "1" : "0") +
        " codex-cli:" + std::string(ctx.processes.codex_cli ? "1" : "0") +
        " claude-cli:" + std::string(ctx.processes.claude_cli ? "1" : "0") +
        " deepseek:" + std::string(ctx.processes.deepseek_harness ? "1" : "0") +
        " focus:" + (ctx.focused_env ? env_kind_to_string(*ctx.focused_env) : "none");
    if (procs_str != telemetry_.last_procs) {
        telemetry_.last_procs = procs_str;
        terminal_log("INFO", "PROCS", procs_str);
    }

    const auto diag = watcher_->diagnostics();
    const auto active = diag.value("active", nlohmann::json::object());
    std::string sid = active.value("id", "");
    if (sid.size() > 12) sid = sid.substr(0, 12) + "...";
    std::string tid = active.value("turn_id", "");
    if (tid.size() > 10) tid = tid.substr(0, 10) + "...";
    std::string last_ev = active.value("last_event", "");
    std::string reason = active.value("reason", "");
    std::string task_st = active.value("state", "");
    const std::string sess_str =
        "env=" + env_kind_to_string(watcher_->get_active_env()) +
        " | session=" + (sid.empty() ? "-" : sid) +
        " | turn=" + (tid.empty() ? "-" : tid) +
        " | task=" + (task_st.empty() ? "-" : task_st) +
        " | event=" + (last_ev.empty() ? "-" : last_ev) +
        " | reason=" + (reason.empty() ? "-" : reason) +
        " | malformed=" + std::to_string(active.value("malformed_records", 0));
    if (sess_str != telemetry_.last_session) {
        telemetry_.last_session = sess_str;
        terminal_log("EVENT", "SESSION", sess_str);
    }

    const std::string codex_lim = fmt_limits(watcher_->get_rate_limits_for(EnvKind::CODEX_APP));
    if (codex_lim != telemetry_.last_codex_limits) {
        telemetry_.last_codex_limits = codex_lim;
        terminal_log("INFO", "LIMITS", "codex: " + codex_lim);
    }
    const std::string agy_lim = fmt_limits(watcher_->get_rate_limits_for(EnvKind::ANTIGRAVITY_APP));
    if (agy_lim != telemetry_.last_agy_limits) {
        telemetry_.last_agy_limits = agy_lim;
        terminal_log("INFO", "LIMITS", "antigravity: " + agy_lim);
    }
    const std::string claude_lim = fmt_limits(watcher_->get_rate_limits_for(EnvKind::CLAUDE_CLI));
    if (claude_lim != telemetry_.last_claude_limits) {
        telemetry_.last_claude_limits = claude_lim;
        terminal_log("INFO", "LIMITS", "claude: " + claude_lim);
    }

    if (thread_status_client_) {
        const std::string tr = thread_status_client_->connection_status();
        if (tr != telemetry_.last_transport) {
            telemetry_.last_transport = tr;
            terminal_log("DEBUG", "CODEX_IPC", "app-server status=" + (tr.empty() ? "none" : tr) +
                         " | socket=" + thread_status_client_->socket_path());
        }
    }

    const auto errs = diag.value("errors", nlohmann::json::array());
    std::string err_summary;
    for (const auto& e : errs) {
        if (!err_summary.empty()) err_summary += "; ";
        err_summary += e.is_string() ? e.get<std::string>() : e.dump();
    }
    if (err_summary != telemetry_.last_errors) {
        telemetry_.last_errors = err_summary;
        if (!err_summary.empty()) {
            terminal_log("WARN", "WATCHER", "errors(" + std::to_string(errs.size()) + "): " + err_summary);
        } else {
            terminal_log("INFO", "WATCHER", "errors cleared (0)");
        }
    }

    std::string comp_str;
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        const auto& comp = companions_[i];
        if (!comp.active) continue;
        if (!comp_str.empty()) comp_str += " || ";
        comp_str += "slot=" + std::to_string(i + 1) +
                    " visible=" + std::string(comp.visible ? "true" : "false") +
                    " env=" + (comp.env ? env_kind_to_string(*comp.env) : "none") +
                    " char=" + comp.char_key +
                    " state=" + state_to_string(get_companion_state(i));
    }
    if (comp_str.empty()) comp_str = "active=false";
    if (comp_str != telemetry_.last_companion) {
        telemetry_.last_companion = comp_str;
        terminal_log("INFO", "COMPANION", comp_str);
    }

    if (is_dragging_ != telemetry_.last_dragging) {
        telemetry_.last_dragging = is_dragging_;
        char drag_buf[128];
        std::snprintf(drag_buf, sizeof(drag_buf), "drag=%s | pos=(%.0f,%.0f) | floor_y=%.0f",
                      is_dragging_ ? "start" : "end", pos_x_, pos_y_, floor_y_);
        terminal_log("EVENT", "UI", drag_buf);
    }

    if (watch_env_ && env_miss_count_ > 0 && env_miss_count_ != telemetry_.last_watch_miss) {
        telemetry_.last_watch_miss = env_miss_count_;
        char wbuf[128];
        std::snprintf(wbuf, sizeof(wbuf), "no active agents detected (miss %d/10 before auto-close)", env_miss_count_);
        terminal_log("WARN", "WATCH", wbuf);
    } else if (env_miss_count_ == 0) {
        telemetry_.last_watch_miss = 0;
    }

    if (telemetry_.last_heartbeat_at < 0.0 || (now - telemetry_.last_heartbeat_at) >= 5.0) {
        telemetry_.last_heartbeat_at = now;
        const double rss = Metrics::get_memory_rss_mb();
        const double cpu = Metrics::get_cpu_percent();
        char hb[512];
        std::snprintf(hb, sizeof(hb),
                      "up=%.0fs | rss=%.1fMB | cpu=%.1f%% | env=%s | char=%s | state=%s | pose=%s | pos=(%.0f,%.0f) | panel=%s | demo=%s | errs=%zu | codex=[%s] | agy=[%s]",
                      terminal_uptime_sec(),
                      rss,
                      cpu,
                      env_kind_to_string(watcher_->get_active_env()).c_str(),
                      current_char_key_.c_str(),
                      state_to_string(get_state()).c_str(),
                      get_pose().c_str(),
                      pos_x_, pos_y_,
                      panel_open_ ? "open" : "closed",
                      is_demo_running_ ? "on" : "off",
                      errs.size(),
                      codex_lim.c_str(),
                      agy_lim.c_str());
        terminal_log("STAT", "HEALTH", hb);
    }
}

QPointF PetWindow::limits_origin_for(double pet_x, double pet_y) const {
    const double width = limits_width * scale_;
    const double height = limits_height * scale_;
    const QRect mon = monitor_rect_for_pos(pet_x, pet_y);
    double x = pet_x + win_w_ / 2.0 + 112.0 * scale_;
    if (x + width > mon.left() + mon.width() - 8.0) {
        x = pet_x + win_w_ / 2.0 - 112.0 * scale_ - width;
    }
    const double y = pet_y + win_h_ - 230.0 * scale_;
    const double min_lx = static_cast<double>(mon.left());
    const double max_lx = std::max(min_lx, static_cast<double>(mon.left() + mon.width()) - std::ceil(width));
    const double min_ly = static_cast<double>(mon.top());
    const double max_ly = std::max(min_ly, static_cast<double>(mon.top() + mon.height()) - std::ceil(height));
    return {
        std::clamp(x, min_lx, max_lx),
        std::clamp(y, min_ly, max_ly)
    };
}

void PetWindow::build_limits_window() {
    if (fullscreen_canvas_) {
        limits_win_ = nullptr;
        return;
    }
    auto* canvas = new OverlayCanvasWidget();
    canvas->setWindowTitle(QStringLiteral("AIGirl — лимиты"));
    canvas->setFixedSize(static_cast<int>(limits_width * scale_), static_cast<int>(limits_height * scale_));
    canvas->on_paint = [this](QPainter& painter) { draw_limits(painter); };
    limits_win_ = canvas;
    overlay_init(limits_win_, "aigirl-limits", monitor_, layer_overlay_, false, false, true);
}

void PetWindow::update_limits_window() {
    const bool want = !panel_open_ && should_show_limits();
    if (fullscreen_canvas_) {
        const bool changed = (limits_shown_ != want);
        limits_shown_ = want;
        if (changed) {
            prev_dirty_rect_ = QRect();
            invalidate_primary();
        }
        return;
    }
    if (!limits_win_) return;
    if (!want) {
        if (limits_shown_) {
            limits_win_->hide();
            limits_shown_ = false;
        }
        return;
    }
    if (!limits_shown_) {
        limits_win_->show();
        overlay_post_show(limits_win_, layer_overlay_, true);
        overlay_set_click_through(limits_win_);
        limits_shown_ = true;
    }
    const QPointF lp = limits_origin_for(pos_x_, pos_y_);
    overlay_set_position(limits_win_, monitor_x_, monitor_y_,
                         static_cast<int>(std::lround(lp.x())),
                         static_cast<int>(std::lround(lp.y())));
    limits_win_->update();
}

void PetWindow::draw_limits(QPainter& painter) {
    const auto limits = watcher_->get_rate_limits_for(primary_slot_env_);
    const auto palette = (has_companion() && appearance().mode == ThemeMode::Automatic)
        ? themes_.character_palette(current_char_key_)
        : themes_.palette();
    draw_limits_for(painter, limits, palette);
}

void PetWindow::draw_limits_for(QPainter& painter, const nlohmann::json& limits, const Palette& palette) {
    painter.save();
    painter.setOpacity(std::clamp(appearance().mascot_opacity, 0.0, 1.0));
    const double dpr = painter.device() ? std::max(1.0, painter.device()->devicePixelRatioF()) : 1.0;

    auto read_pct = [&](const char* key) -> int {
        const auto window = limits.value(key, nlohmann::json::object());
        const auto remaining = window.value("remaining_percent", nlohmann::json());
        if (!remaining.is_number()) return -1;
        return static_cast<int>(std::lround(std::clamp(remaining.get<double>(), 0.0, 100.0)));
    };
    const int pct0 = read_pct("primary");
    const int pct1 = read_pct("secondary");

    const Color c_acc = palette[Token::Accent];
    const Color c_sec = palette[Token::AccentSecondary];
    const Color c_bg = palette[Token::Background];
    const QRgb rgba_acc = panel::qcolor(c_acc).rgba();
    const QRgb rgba_sec = panel::qcolor(c_sec).rgba();
    const QRgb rgba_bg = panel::qcolor(c_bg, 0.96).rgba();
    const int scale_q = static_cast<int>(std::lround(scale_ * 100.0));
    const int dpr_q = static_cast<int>(std::lround(dpr * 100.0));

    struct StaticRingsCacheKey {
        int pct0, pct1, scale_q, dpr_q;
        QRgb acc, sec, bg;
        bool operator==(const StaticRingsCacheKey& o) const = default;
    };
    struct StaticRingsEntry {
        StaticRingsCacheKey key;
        QImage image;
    };
    static std::vector<StaticRingsEntry> ring_cache;
    const StaticRingsCacheKey key{pct0, pct1, scale_q, dpr_q, rgba_acc, rgba_sec, rgba_bg};

    const QImage* cached_rings = nullptr;
    for (const auto& entry : ring_cache) {
        if (entry.key == key) {
            cached_rings = &entry.image;
            break;
        }
    }
    if (!cached_rings) {
        const int px_w = std::max(1, static_cast<int>(std::ceil(limits_width * scale_ * dpr)));
        const int px_h = std::max(1, static_cast<int>(std::ceil(limits_height * scale_ * dpr)));
        QImage img(px_w, px_h, QImage::Format_ARGB32_Premultiplied);
        img.setDevicePixelRatio(dpr);
        img.fill(Qt::transparent);

        QPainter rp(&img);
        rp.setRenderHint(QPainter::Antialiasing, true);
        rp.scale(scale_, scale_);
        QFont font(QStringLiteral("Sans"));
        font.setBold(true);
        font.setPointSizeF(9.0);
        const QFontMetricsF fm(font);

        const int pcts[2] = {pct0, pct1};
        for (int index = 0; index < 2; ++index) {
            const bool weekly = index == 1;
            const double cx = 26.0;
            const double cy = 26.0 + index * 52.0;
            const double radius = 22.0;
            const Color ring_color = weekly ? c_sec : c_acc;
            const QRectF ring_rect(cx - radius, cy - radius, radius * 2.0, radius * 2.0);

            rp.setPen(Qt::NoPen);
            rp.setBrush(panel::qcolor(c_bg, 0.96));
            rp.drawEllipse(ring_rect);

            rp.setBrush(Qt::NoBrush);
            rp.setPen(QPen(panel::qcolor(ring_color, 0.16), 3.0));
            rp.drawEllipse(ring_rect);

            if (pcts[index] > 0) {
                const double fraction = std::clamp(pcts[index] / 100.0, 0.0, 1.0);
                rp.setPen(QPen(panel::qcolor(ring_color), 3.0, Qt::SolidLine, Qt::RoundCap));
                rp.drawArc(ring_rect, 90 * 16, static_cast<int>(std::lround(-360.0 * fraction * 16.0)));
            }

            const QString label_text = pcts[index] >= 0
                ? QString::number(pcts[index]) + QStringLiteral("%")
                : QStringLiteral("—");
            const QRectF tight = fm.boundingRect(label_text);
            QPainterPath text_path;
            text_path.addText(QPointF(cx - tight.width() / 2.0 - tight.left(),
                                      cy - tight.height() / 2.0 - tight.top()),
                              font, label_text);
            rp.setBrush(Qt::NoBrush);
            rp.setPen(QPen(QColor::fromRgbF(0.07f, 0.08f, 0.13f, 0.95f), 2.0, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            rp.drawPath(text_path);
            rp.setPen(Qt::NoPen);
            rp.setBrush(QColor::fromRgbF(0.94f, 0.94f, 0.98f));
            rp.drawPath(text_path);
        }
        if (ring_cache.size() >= 12) ring_cache.erase(ring_cache.begin());
        ring_cache.push_back(StaticRingsEntry{key, std::move(img)});
        cached_rings = &ring_cache.back().image;
    }

    painter.drawImage(QPointF(0.0, 0.0), *cached_rings);

    // Lightweight sparkle overlay directly along the active arc (no expensive dual QPainterPath clip masks).
    if (!appearance().power_save && appearance().animate && appearance().particles > 0.01) {
        painter.scale(scale_, scale_);
        painter.setPen(Qt::NoPen);
        const double animation_time = get_time_sec() - time_start_;
        const int pcts[2] = {pct0, pct1};
        for (int index = 0; index < 2; ++index) {
            if (pcts[index] <= 0) continue;
            const double fraction = std::clamp(pcts[index] / 100.0, 0.0, 1.0);
            const double cx = 26.0;
            const double cy = 26.0 + index * 52.0;
            const double radius = 22.0;
            const double phase = index == 1 ? 2.1 : 0.0;
            const int count = static_cast<int>(std::ceil(12.0 * fraction * appearance().particles));
            for (int particle = 0; particle < count; ++particle) {
                const double progress = std::fmod(particle / static_cast<double>(count) + animation_time * 0.18 + phase, 1.0);
                const double angle = -pi / 2.0 + progress * 2.0 * pi * fraction;
                const double x = cx + std::cos(angle) * radius;
                const double y = cy + std::sin(angle) * radius;
                const double twinkle = 0.5 + 0.5 * std::sin(animation_time * 2.4 + particle * 2.4 + phase);
                const double size = 0.55 + 0.65 * twinkle;
                painter.setBrush(QColor::fromRgbF(0.9f, 1.0f, 1.0f, static_cast<float>(0.3 + 0.65 * twinkle)));
                painter.drawEllipse(QPointF(x, y), size * 0.85, size * 0.85);
            }
        }
    }
    painter.restore();
}

void PetWindow::on_draw(QPainter& painter) {
    painter.save();
    if (fullscreen_canvas_) {
        painter.translate(pos_x_, pos_y_);
    }
    painter.setOpacity(std::clamp(appearance().mascot_opacity, 0.0, 1.0));
    const auto now = get_time_sec();
    const auto state = get_state();
    const auto t = now - (state == PetState::TASK_COMPLETE ? completion_started_at_ : time_start_);
    float cx = win_w_ / 2.0f;
    float char_cy = win_h_ - 140.0f * scale_;

    if (character_) {
        character_->draw(
            painter,
            cx,
            char_cy,
            state,
            static_cast<float>(t),
            walk_dir_,
            static_cast<float>(walk_phase_),
            static_cast<float>(pet_factor_),
            static_cast<float>(blink_factor_),
            scale_,
            static_cast<float>(drag_angle_)
        );
    }

    particle_system_.draw(painter);

    const QRect mon = monitor_rect_for_pos(pos_x_, pos_y_);
    float bubble_bottom_y = win_h_ - 280.0f * scale_;
    const float min_visible_bubble_bottom = static_cast<float>(mon.top() - pos_y_ + 56.0 * scale_);
    if (bubble_bottom_y < min_visible_bubble_bottom) {
        bubble_bottom_y = std::min(static_cast<float>(win_h_ - 20.0 * scale_), min_visible_bubble_bottom);
    }
    bubble_.draw(painter, static_cast<float>(win_w_), cx, bubble_bottom_y);
    const auto rect = bubble_.get_rect();
    if (rect.x != input_bubble_rect_.x || rect.y != input_bubble_rect_.y ||
        rect.w != input_bubble_rect_.w || rect.h != input_bubble_rect_.h) {
        update_input_shape();
    }
    painter.restore();

    if (fullscreen_canvas_ && limits_shown_) {
        painter.save();
        const QPointF lp = limits_origin_for(pos_x_, pos_y_);
        painter.translate(lp.x(), lp.y());
        draw_limits(painter);
        painter.restore();
    }
}

void PetWindow::start_demo() {
    if (is_demo_running_) return;
    terminal_log("EVENT", "UI", "demo=started");
    if (panel_open_ && welcome_window_) welcome_window_->hide(false);
    cancel_primary_drag();
    is_demo_running_ = true;
    hide_all_companions();
    completion_pending_ = false;
    completion_started_at_ = 0;
    std::vector<DemoTimeline::Step> steps;
    auto add = [&](double duration, auto action) { steps.push_back({duration, action}); };
    add(4.0, [this] {
        const QRect mon = primary_workspace_rect();
        pos_x_ = mon.left() + (mon.width() - win_w_) * 0.5;
        pos_y_ = floor_y_in(mon);
        clamp_mascot_pos(pos_x_, pos_y_);
        reposition_primary();
        set_demo_character(watcher_->get_current_character(), character_display_name(watcher_->get_current_character()), PetState::IDLE);
    });
    for (auto state : {PetState::THINKING, PetState::READING, PetState::WORKING, PetState::NOTIFY, PetState::PETTED})
        add(4.2, [this, state] { set_demo_state(state); });
    add(1.5, [this] { set_demo_state(PetState::DRAG); });
    add(1.4, [this] { demo_glide(pos_x_, floor_y_for(pos_x_, pos_y_) - 240, 1.2, false); });
    add(1.7, [this] { demo_glide(pos_x_ + 260, floor_y_for(pos_x_, pos_y_) - 260, 1.5); });
    add(2.0, [this] { demo_glide(pos_x_ - 260, floor_y_for(pos_x_, pos_y_) - 250, 1.8); });
    add(1.4, [this] {
        const QRect mon = primary_workspace_rect();
        demo_glide(mon.left() + (mon.width() - win_w_) * 0.5, floor_y_in(mon) - 350, 1.4);
    });
    add(4.0, [this] { drag_angle_ = 0; });
    add(4.3, [this] {
        fall_height_ = std::max(0.0, floor_y_for(pos_x_, pos_y_) - pos_y_);
        fall_start_y_ = pos_y_;
        vy_ = 0;
        drag_angle_ = 0;
        is_dragging_ = false;
        set_demo_state(PetState::FALL);
    });
    add(4.0, [this] {
        pos_y_ = floor_y_for(pos_x_, pos_y_);
        reposition_primary();
        set_demo_state(PetState::PETTED);
    });
    add(3.5, [this] {
        state_timer_ = 3.5;
        const QRect mon = monitor_rect_for_pos(pos_x_, pos_y_);
        walk_dir_ = (pos_x_ + win_w_ * 0.5) > (mon.left() + mon.width() * 0.5) ? -1 : 1;
        set_demo_state(PetState::WALK);
    });
    add(4.0, [this] { set_demo_character("4-hydrogen", character_display_name("4-hydrogen"), PetState::THINKING); });
    add(4.0, [this] { set_demo_character("6-astra", character_display_name("6-astra"), PetState::THINKING); });
    add(4.0, [this] { set_demo_character("6.2-sol", character_display_name("6.2-sol"), PetState::IDLE); });
    add(4.0, [this] { set_demo_character(watcher_->get_current_character(), character_display_name(watcher_->get_current_character()), PetState::IDLE); });
    add(4.2, [this] { set_demo_state(PetState::IDLE); });
    add(completion_duration, [this] { set_demo_state(PetState::TASK_COMPLETE); });
    demo_.start(std::move(steps), get_time_sec());
}

void PetWindow::stop_demo() {
    if (is_demo_running_) terminal_log("EVENT", "UI", "demo=stopped");
    demo_.cancel();
    demo_gliding_ = false;
    completion_started_at_ = 0;
    bubble_.dismiss();
    is_demo_running_ = false;
    state_timer_ = 0;
    watcher_->poll(true);
    sync_companion();
    state_ = watcher_->get_display_activity_for(primary_slot_env_);
    if (!has_companion()) {
        on_activity_changed(state_, "Завершение демонстрации");
    }
    update_input_shape();
    if (has_companion() && !panel_open_) show_active_companions();
}

void PetWindow::demo_glide(double x, double y, double duration, bool swing) {
    glide_x_ = pos_x_;
    glide_y_ = pos_y_;
    glide_target_x_ = x;
    glide_target_y_ = y;
    clamp_mascot_pos(glide_target_x_, glide_target_y_);
    glide_start_ = get_time_sec();
    glide_duration_ = duration;
    demo_swing_ = swing;
    demo_gliding_ = true;
}

void PetWindow::update_demo(double now) {
    if (demo_gliding_) {
        const auto alpha = std::clamp((now - glide_start_) / glide_duration_, 0.0, 1.0);
        const auto ease = alpha * alpha * (3.0 - 2.0 * alpha);
        pos_x_ = glide_x_ + (glide_target_x_ - glide_x_) * ease;
        pos_y_ = glide_y_ + (glide_target_y_ - glide_y_) * ease;
        const auto vx = (glide_target_x_ - glide_x_) / glide_duration_ * 6.0 * alpha * (1.0 - alpha);
        drag_angle_ = demo_swing_ ? std::clamp(vx / 750.0 * 0.55, -0.55, 0.55) : 0;
        state_ = PetState::DRAG;
        reposition_primary();
        if (alpha >= 1) demo_gliding_ = false;
    }
    demo_.update(now);
    if (!demo_.running()) stop_demo();
}

void PetWindow::set_demo_state(PetState state) {
    state_ = state;
    if (is_demo_running_)
        bubble_.say(get_quote(current_char_key_, "demo_" + state_to_string(state)),
                    theme_accent(), 4.0f);
    if (state == PetState::NOTIFY) {
        play_sound("notify", sound_enabled_);
    } else if (state == PetState::PETTED) {
        pet_factor_ = 1.0;
        play_sound("petted", sound_enabled_);
        particle_system_.spawn_hearts(win_w_ / 2.0f, win_h_ - 240.0f * scale_, scale_);
    } else if (state == PetState::TASK_COMPLETE) {
        completion_started_at_ = get_time_sec();
        play_sound("notify", sound_enabled_);
        particle_system_.spawn_stars(win_w_ / 2.0f, win_h_ - 140.0f * scale_, scale_, theme_accent());
    }

    update_input_shape();
    if (win_) win_->update();
}

void PetWindow::set_demo_character(const std::string& char_key, const std::string& display_name, PetState state) {
    current_char_key_ = char_key;
    themes_.select_character(char_key);
    current_display_name_ = display_name;
    character_ = get_character(char_key, display_name);
    state_ = state;

    play_sound("switch", sound_enabled_);
    particle_system_.spawn_stars(win_w_ / 2.0f, win_h_ - 140.0f * scale_, scale_, theme_accent());

    if (is_demo_running_) {
        auto phrase = get_quote(char_key, "demo_hello");
        const auto name = phrase.find("{name}");
        if (name != std::string::npos) phrase.replace(name, 6, display_name);
        bubble_.say(phrase, theme_accent(), 3.8f);
    }

    update_input_shape();
    if (win_) win_->update();
}

void PetWindow::build_companion_windows(size_t idx) {
    if (idx >= kMaxCompanions) return;
    auto& comp = companions_[idx];
    if (comp.win) return;

    auto* canvas = new OverlayCanvasWidget();
    canvas->setWindowTitle(idx == 0
        ? QStringLiteral("AIGirl — второй маскот")
        : QStringLiteral("AIGirl — третий маскот"));
    if (fullscreen_canvas_) {
        canvas->resize(screen_w_, screen_h_);
    } else {
        canvas->setFixedSize(win_w_, win_h_);
    }
    if (const auto icon_path = resolve_app_icon_path(); !icon_path.empty()) {
        canvas->setWindowIcon(QIcon(QString::fromStdString(path_utf8(icon_path))));
    } else {
        canvas->setWindowIcon(QIcon::fromTheme(QStringLiteral("aigirl")));
    }
    canvas->on_paint = [this, idx](QPainter& painter) { on_companion_draw(idx, painter); };
    canvas->on_press = [this, idx](QMouseEvent* ev) { return on_companion_button_press(idx, ev); };
    canvas->on_move = [this, idx](QMouseEvent* ev) { return on_companion_motion_notify(idx, ev); };
    canvas->on_release = [this, idx](QMouseEvent* ev) { return on_companion_button_release(idx, ev); };
    canvas->on_cancel_drag = [this, idx] { cancel_companion_drag(idx); };
    comp.win = canvas;

    const std::string ns = idx == 0 ? "aigirl-companion" : ("aigirl-companion-" + std::to_string(idx + 1));
    overlay_init(comp.win, ns.c_str(), monitor_, layer_overlay_, fullscreen_canvas_, false, false);
    if (!fullscreen_canvas_) {
        overlay_set_position(comp.win, monitor_x_, monitor_y_,
                             static_cast<int>(comp.pos_x), static_cast<int>(comp.pos_y));
    }

    if (!fullscreen_canvas_) {
        auto* lim = new OverlayCanvasWidget();
        lim->setWindowTitle(idx == 0
            ? QStringLiteral("AIGirl — лимиты второго маскота")
            : QStringLiteral("AIGirl — лимиты третьего маскота"));
        lim->setFixedSize(static_cast<int>(limits_width * scale_), static_cast<int>(limits_height * scale_));
        lim->on_paint = [this, idx](QPainter& painter) {
            const auto& c = companions_[idx];
            if (!watcher_ || !c.env) return;
            const auto limits = watcher_->get_rate_limits_for(*c.env);
            const auto palette = appearance().mode == ThemeMode::Automatic
                ? themes_.character_palette(c.char_key)
                : themes_.palette();
            draw_limits_for(painter, limits, palette);
        };
        comp.limits_win = lim;
        const std::string lns = idx == 0 ? "aigirl-limits-companion" : ("aigirl-limits-companion-" + std::to_string(idx + 1));
        overlay_init(comp.limits_win, lns.c_str(), monitor_, layer_overlay_, false, false, true);
    } else {
        comp.limits_win = nullptr;
    }
}

void PetWindow::show_companion(size_t idx) {
    if (idx >= kMaxCompanions) return;
    auto& comp = companions_[idx];
    if (!comp.active || !comp.win || !is_multi_agent_enabled() || panel_open_ || is_demo_running_ || quitting_) return;
    comp.prev_dirty_rect = QRect();
    reposition_companion(idx);
    if (!comp.visible) {
        comp.win->show();
        overlay_post_show(comp.win, layer_overlay_, false);
        comp.visible = true;
    }
    update_companion_input_shape(idx);
    update_companion_limits_window(idx);
    invalidate_companion(idx);
}

void PetWindow::show_active_companions() {
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        if (companions_[i].active) show_companion(i);
    }
}

void PetWindow::hide_companion(size_t idx) {
    if (idx >= kMaxCompanions) return;
    auto& comp = companions_[idx];
    cancel_companion_drag(idx);
    if (comp.win && comp.visible) {
        comp.win->hide();
    }
    comp.visible = false;
    if (comp.limits_win && comp.limits_shown) {
        comp.limits_win->hide();
    }
    comp.limits_shown = false;
}

void PetWindow::hide_all_companions() {
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        hide_companion(i);
    }
}

void PetWindow::update_companion_input_shape(size_t idx) {
    if (idx >= kMaxCompanions) return;
    auto& comp = companions_[idx];
    if (!comp.win) return;
    if (fullscreen_canvas_ && comp.is_dragging) {
        overlay_set_input_rects(comp.win, {QRect(0, 0, std::max(1, screen_w_), std::max(1, screen_h_))});
        return;
    }
    const int ox = fullscreen_canvas_ ? static_cast<int>(std::lround(comp.pos_x)) : 0;
    const int oy = fullscreen_canvas_ ? static_cast<int>(std::lround(comp.pos_y)) : 0;
    const QRect surface_bounds(0, 0, std::max(1, screen_w_), std::max(1, screen_h_));
    auto [cx, cy, cw, ch] = get_char_rect();
    std::vector<QRect> rects;
    auto add_rect = [&](QRect r) {
        if (fullscreen_canvas_) r = r.intersected(surface_bounds);
        if (!r.isEmpty()) rects.push_back(r);
    };
    add_rect(QRect(ox + cx, oy + cy, cw, ch));

    if (comp.bubble.is_visible()) {
        auto brect = comp.bubble.get_rect();
        if (!brect.is_empty()) {
            add_rect(QRect(ox + brect.x, oy + brect.y, brect.w, brect.h));
        }
    }

    comp.input_bubble_rect = comp.bubble.get_rect();
    overlay_set_input_rects(comp.win, rects);
}

void PetWindow::update_companion_limits_window(size_t idx) {
    if (idx >= kMaxCompanions) return;
    auto& comp = companions_[idx];
    const bool want = !panel_open_ && !is_demo_running_ && comp.active && comp.visible &&
                      comp.env.has_value() && should_show_limits_for(*comp.env);
    if (fullscreen_canvas_) {
        const bool changed = (comp.limits_shown != want);
        comp.limits_shown = want;
        if (changed) {
            comp.prev_dirty_rect = QRect();
            invalidate_companion(idx);
        }
        return;
    }
    if (!comp.limits_win) return;
    if (!want) {
        if (comp.limits_shown) {
            comp.limits_win->hide();
            comp.limits_shown = false;
        }
        return;
    }
    if (!comp.limits_shown) {
        comp.limits_win->show();
        overlay_post_show(comp.limits_win, layer_overlay_, true);
        overlay_set_click_through(comp.limits_win);
        comp.limits_shown = true;
    }
    const QPointF lp = limits_origin_for(comp.pos_x, comp.pos_y);
    overlay_set_position(comp.limits_win, monitor_x_, monitor_y_,
                         static_cast<int>(std::lround(lp.x())),
                         static_cast<int>(std::lround(lp.y())));
    comp.limits_win->update();
}

PetState PetWindow::get_companion_state(size_t idx) const {
    if (idx >= kMaxCompanions) return PetState::IDLE;
    const auto& comp = companions_[idx];
    if (comp.completion_started_at > 0 && (panel_open_ ||
        (!comp.is_dragging && comp.state != PetState::FALL && comp.state != PetState::BOUNCE))) {
        return PetState::TASK_COMPLETE;
    }
    return comp.state;
}

void PetWindow::init_companion_slot(size_t idx, EnvKind comp_env, double now) {
    auto& comp = companions_[idx];
    build_companion_windows(idx);

    const auto [min_x, max_x] = walk_x_bounds_for(pos_x_, pos_y_);
    const double min_spacing = 180.0 * scale_;
    const double step = 250.0 * scale_;
    std::vector<double> occupied;
    occupied.push_back(pos_x_);
    for (size_t j = 0; j < kMaxCompanions; ++j) {
        if (j != idx && companions_[j].active) occupied.push_back(companions_[j].pos_x);
    }
    std::vector<double> candidates = {
        pos_x_ + step,
        pos_x_ - step,
        pos_x_ + step * 2.0,
        pos_x_ - step * 2.0,
        min_x,
        max_x,
        (min_x + max_x) * 0.5
    };
    double best_x = std::clamp(pos_x_ + step, min_x, max_x);
    double best_min_dist = -1.0;
    for (double raw : candidates) {
        const double cand = std::clamp(raw, min_x, max_x);
        double min_dist = 1e9;
        for (double ox : occupied) min_dist = std::min(min_dist, std::abs(cand - ox));
        if (min_dist >= min_spacing) {
            best_x = cand;
            best_min_dist = min_dist;
            break;
        }
        if (min_dist > best_min_dist) {
            best_min_dist = min_dist;
            best_x = cand;
        }
    }

    comp.active = true;
    comp.env = comp_env;
    comp.char_key.clear();
    comp.display_name.clear();
    comp.character.reset();
    comp.completion_pending = false;
    comp.completion_started_at = 0.0;
    comp.is_dragging = false;
    comp.press_pending = false;
    comp.vy = 0.0;
    comp.drag_angle = 0.0;
    comp.drag_angular_vel = 0.0;
    comp.bubble.dismiss();
    comp.pos_x = best_x;
    comp.pos_y = floor_y_for(comp.pos_x, pos_y_);
    comp.walk_dir = (comp.pos_x >= pos_x_) ? 1 : -1;
    comp.walk_phase = 0.0;
    comp.state = watcher_->get_display_activity_for(comp_env);
    comp.last_activity = comp.state;
    comp.state_timer = 0.0;
    comp.pet_factor = 0.0;
    comp.blink_factor = 0.0;
    comp.next_blink_time = now + 2.3 + static_cast<double>(idx) * 0.7;
    if (!panel_open_ && !is_demo_running_) {
        const auto accent = themes_.character_palette(watcher_->get_character_for(comp_env))[Token::Accent];
        comp.particles.spawn_stars(win_w_ / 2.0f, win_h_ - 140.0f * scale_, scale_,
            {static_cast<float>(accent.r), static_cast<float>(accent.g), static_cast<float>(accent.b)});
    }
    if (agy_limits_client_ && is_antigravity_env(comp_env)) {
        agy_limits_client_->trigger_refresh();
    } else if (is_codex_env(comp_env)) {
        if (thread_status_client_) thread_status_client_->trigger_limits_refresh();
        if (codex_limits_client_) codex_limits_client_->trigger_refresh();
    }
    if (win_ && win_->isVisible() && !panel_open_ && !is_demo_running_) {
        play_sound("switch", sound_enabled_);
    }
}

void PetWindow::sync_companion() {
    if (!watcher_ || quitting_ || auto_close_pending_) return;
    const EnvKind active_env = watcher_->get_active_env();
    std::vector<EnvKind> desired_envs;
    desired_envs.push_back(active_env);
    if (is_multi_agent_enabled()) {
        for (EnvKind env : watcher_->get_secondary_envs()) {
            const bool dup = std::any_of(desired_envs.begin(), desired_envs.end(), [&](EnvKind existing) {
                return same_env_provider(existing, env);
            });
            if (!dup) desired_envs.push_back(env);
        }
    }

    const double now = get_time_sec();
    const bool was_any_active = has_companion();
    std::array<bool, kMaxCompanions> was_comp_active{};
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        was_comp_active[i] = companions_[i].active && companions_[i].env.has_value();
    }

    std::vector<bool> desired_used(desired_envs.size(), false);
    auto take_same_provider = [&](EnvKind target) -> std::optional<EnvKind> {
        for (size_t k = 0; k < desired_envs.size(); ++k) {
            if (!desired_used[k] && same_env_provider(desired_envs[k], target)) {
                desired_used[k] = true;
                return desired_envs[k];
            }
        }
        return std::nullopt;
    };

    // Pass 1: Keep every currently active mascot slot bound to the same provider so focus changes
    // or opening/closing another agent never teleports or swaps girls on screen.
    std::optional<EnvKind> assigned_primary = take_same_provider(primary_slot_env_);
    std::array<std::optional<EnvKind>, kMaxCompanions> assigned_comp{};
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        if (was_comp_active[i]) {
            assigned_comp[i] = take_same_provider(*companions_[i].env);
        }
    }

    // Pass 2: If primary's provider closed, transfer a surviving companion into the primary slot
    // (preserving its screen position and physics); otherwise assign the first remaining provider.
    bool transferred = false;
    if (!assigned_primary) {
        if (!is_dragging_) {
            for (size_t i = 0; i < kMaxCompanions; ++i) {
                if (!assigned_comp[i]) continue;
                auto& src = companions_[i];
                cancel_companion_drag(i);
                transferred = true;
                assigned_primary = *assigned_comp[i];
                assigned_comp[i].reset();
                pos_x_ = src.pos_x;
                pos_y_ = src.pos_y;
                walk_dir_ = src.walk_dir;
                walk_phase_ = src.walk_phase;
                state_ = src.state == PetState::DRAG
                    ? watcher_->get_display_activity_for(*assigned_primary)
                    : src.state;
                state_timer_ = src.state_timer;
                vy_ = src.vy;
                fall_height_ = src.fall_height;
                fall_start_y_ = src.fall_start_y;
                completion_pending_ = src.completion_pending;
                completion_started_at_ = src.completion_started_at;
                pet_factor_ = src.pet_factor;
                blink_factor_ = src.blink_factor;
                next_blink_time_ = src.next_blink_time;
                reposition_primary();
                break;
            }
        }
        if (!assigned_primary) {
            for (size_t k = 0; k < desired_envs.size(); ++k) {
                if (!desired_used[k]) {
                    desired_used[k] = true;
                    assigned_primary = desired_envs[k];
                    break;
                }
            }
        }
        if (!assigned_primary) assigned_primary = active_env;
    }

    // Pass 3: Deactivate companion slots whose provider closed or was transferred to primary.
    bool slot_layout_changed = transferred;
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        if (was_comp_active[i] && !assigned_comp[i]) {
            auto& comp = companions_[i];
            cancel_companion_drag(i);
            hide_companion(i);
            comp.active = false;
            comp.env.reset();
            comp.char_key.clear();
            comp.display_name.clear();
            comp.character.reset();
            comp.bubble.dismiss();
            comp.completion_pending = false;
            comp.completion_started_at = 0.0;
            slot_layout_changed = true;
        }
    }

    // Pass 4: Assign any newly opened providers to free companion slots.
    for (size_t k = 0; k < desired_envs.size(); ++k) {
        if (desired_used[k]) continue;
        for (size_t i = 0; i < kMaxCompanions; ++i) {
            if (!assigned_comp[i]) {
                desired_used[k] = true;
                assigned_comp[i] = desired_envs[k];
                slot_layout_changed = true;
                break;
            }
        }
    }

    const bool any_comp_now = std::any_of(assigned_comp.begin(), assigned_comp.end(),
                                          [](const auto& opt) { return opt.has_value(); });
    const EnvKind win_env = *assigned_primary;
    primary_slot_env_ = win_env;

    if (!any_comp_now) {
        const auto p_key = watcher_->get_character_for(primary_slot_env_);
        const auto p_name = watcher_->get_display_name_for(primary_slot_env_);
        themes_.select_character(p_key);
        if (current_char_key_ != p_key || !character_) {
            current_char_key_ = p_key;
            current_display_name_ = p_name;
            character_ = get_character(p_key);
            update_input_shape();
            invalidate_primary();
        } else {
            current_display_name_ = p_name;
        }
        const PetState p_act = watcher_->get_display_activity_for(primary_slot_env_);
        primary_last_activity_ = p_act;
        if (was_any_active && !transferred && !is_dragging_ && !is_demo_running_ &&
            state_ != PetState::FALL && state_ != PetState::BOUNCE &&
            !(state_ == PetState::PETTED && state_timer_ > 0 && p_act != PetState::NOTIFY)) {
            state_ = p_act;
        }
        if (was_any_active || slot_layout_changed) {
            update_limits_window();
            refresh_welcome();
        }
        return;
    }

    // Update primary slot when one or more companions are active.
    const auto p_key = watcher_->get_character_for(win_env);
    const auto p_name = watcher_->get_display_name_for(win_env);
    themes_.request_analysis(p_key);
    bool ui_changed = slot_layout_changed;
    if (current_char_key_ != p_key || !character_) {
        current_char_key_ = p_key;
        current_display_name_ = p_name;
        character_ = get_character(p_key);
        update_input_shape();
        if (win_) win_->update();
        ui_changed = true;
    } else {
        current_display_name_ = p_name;
    }

    const auto forced_act = watcher_->get_forced_activity();
    const PetState p_act = watcher_->get_display_activity_for(win_env);
    if (p_act != primary_last_activity_) {
        const bool is_forced = forced_act.has_value() && *forced_act == p_act && watcher_->get_active_env() == win_env;
        const bool was_busy = primary_last_activity_ == PetState::THINKING ||
                              primary_last_activity_ == PetState::READING ||
                              primary_last_activity_ == PetState::WORKING ||
                              primary_last_activity_ == PetState::NOTIFY;
        primary_last_activity_ = p_act;
        const bool busy = p_act == PetState::THINKING || p_act == PetState::READING ||
                          p_act == PetState::WORKING || p_act == PetState::NOTIFY;
        if (busy || (is_forced && p_act != PetState::TASK_COMPLETE)) {
            completion_pending_ = false;
            completion_started_at_ = 0.0;
        }
        if (was_busy && (p_act == PetState::IDLE || p_act == PetState::PETTED)) {
            if (agy_limits_client_ && is_antigravity_env(win_env)) {
                agy_limits_client_->trigger_refresh();
            } else if (is_codex_env(win_env)) {
                if (thread_status_client_) thread_status_client_->trigger_limits_refresh();
                if (codex_limits_client_) codex_limits_client_->trigger_refresh();
            }
        }
        if (!is_dragging_ && !is_demo_running_ && (is_forced || (state_ != PetState::FALL && state_ != PetState::BOUNCE))) {
            if (p_act == PetState::PETTED) {
                force_petted(!is_forced);
            } else if (is_forced && p_act == PetState::TASK_COMPLETE) {
                completion_pending_ = false;
                completion_started_at_ = now;
                state_ = PetState::TASK_COMPLETE;
                if (!panel_open_) {
                    particle_system_.spawn_stars(win_w_ / 2.0f, win_h_ - 140.0f * scale_, scale_, theme_accent());
                }
            } else if (is_forced && (p_act == PetState::WALK || p_act == PetState::DRAG ||
                                     p_act == PetState::FALL || p_act == PetState::BOUNCE)) {
                state_ = p_act;
                state_timer_ = 2.0;
            } else if (is_forced || !(state_ == PetState::PETTED && state_timer_ > 0 && p_act != PetState::NOTIFY)) {
                if (busy) {
                    state_ = p_act;
                    if (p_act == PetState::NOTIFY) play_sound("notify", sound_enabled_);
                } else if (p_act == PetState::IDLE) {
                    state_ = PetState::IDLE;
                }
            }
        }
    }

    // Pass 5: Initialize or update each active companion slot.
    for (size_t i = 0; i < kMaxCompanions; ++i) {
        if (!assigned_comp[i]) continue;
        const EnvKind comp_env = *assigned_comp[i];
        auto& comp = companions_[i];
        if (!comp.active) {
            init_companion_slot(i, comp_env, now);
        } else {
            comp.env = comp_env;
        }

        const auto sec_key = watcher_->get_character_for(comp_env);
        const auto sec_name = watcher_->get_display_name_for(comp_env);
        themes_.request_analysis(sec_key);
        if (comp.char_key != sec_key || !comp.character) {
            const bool had_char = !comp.char_key.empty();
            comp.char_key = sec_key;
            comp.display_name = sec_name;
            comp.character = get_character(sec_key);
            if (had_char && !panel_open_ && !is_demo_running_) {
                const auto accent = themes_.character_palette(sec_key)[Token::Accent];
                comp.particles.spawn_stars(win_w_ / 2.0f, win_h_ - 140.0f * scale_, scale_,
                    {static_cast<float>(accent.r), static_cast<float>(accent.g), static_cast<float>(accent.b)});
            }
            update_companion_input_shape(i);
            if (comp.win) comp.win->update();
            ui_changed = true;
        } else {
            comp.display_name = sec_name;
        }

        const PetState sec_act = watcher_->get_display_activity_for(comp_env);
        if (sec_act != comp.last_activity) {
            const bool was_busy = comp.last_activity == PetState::THINKING ||
                                  comp.last_activity == PetState::READING ||
                                  comp.last_activity == PetState::WORKING ||
                                  comp.last_activity == PetState::NOTIFY;
            comp.last_activity = sec_act;
            const bool busy = sec_act == PetState::THINKING || sec_act == PetState::READING ||
                              sec_act == PetState::WORKING || sec_act == PetState::NOTIFY;
            if (busy) {
                comp.completion_pending = false;
                comp.completion_started_at = 0.0;
            }
            if (was_busy && (sec_act == PetState::IDLE || sec_act == PetState::PETTED)) {
                if (agy_limits_client_ && is_antigravity_env(comp_env)) {
                    agy_limits_client_->trigger_refresh();
                } else if (is_codex_env(comp_env)) {
                    if (thread_status_client_) thread_status_client_->trigger_limits_refresh();
                    if (codex_limits_client_) codex_limits_client_->trigger_refresh();
                }
            }
            if (!comp.is_dragging && comp.state != PetState::FALL && comp.state != PetState::BOUNCE) {
                if (sec_act == PetState::PETTED) {
                    on_companion_petted(i, true);
                } else if (!(comp.state == PetState::PETTED && comp.state_timer > 0 && sec_act != PetState::NOTIFY)) {
                    if (busy) {
                        comp.state = sec_act;
                        if (sec_act == PetState::NOTIFY) play_sound("notify", sound_enabled_);
                    } else if (sec_act == PetState::IDLE) {
                        comp.state = PetState::IDLE;
                    }
                }
            }
        }

        if (win_ && win_->isVisible() && !panel_open_ && !is_demo_running_) {
            show_companion(i);
        }
    }

    if (ui_changed) refresh_welcome();
}

void PetWindow::on_companion_petted(size_t idx, bool show_thanks) {
    if (idx >= kMaxCompanions) return;
    auto& comp = companions_[idx];
    comp.state = PetState::PETTED;
    comp.state_timer = 1.3;
    comp.pet_factor = 1.0;
    play_sound("petted", sound_enabled_);
    comp.particles.spawn_hearts(win_w_ / 2.0f, win_h_ - 240.0f * scale_, scale_);
    if (show_thanks && !comp.char_key.empty()) {
        const auto accent = themes_.character_palette(comp.char_key)[Token::Accent];
        comp.bubble.say(get_quote(comp.char_key, "thanks"),
            {static_cast<float>(accent.r), static_cast<float>(accent.g), static_cast<float>(accent.b)}, 2.5f);
        update_companion_input_shape(idx);
    }
}

void PetWindow::update_companion(size_t idx, double now, double dt, double t) {
    if (idx >= kMaxCompanions) return;
    auto& comp = companions_[idx];
    if (!comp.active || !comp.visible || !comp.win) return;

    const auto comp_activity = [&]() {
        return comp.env ? watcher_->get_display_activity_for(*comp.env) : PetState::IDLE;
    };

    const bool prev_bvis = comp.bubble.is_visible();
    comp.bubble.update(now);
    if (prev_bvis != comp.bubble.is_visible()) update_companion_input_shape(idx);

    comp.particles.update(static_cast<float>(dt));

    if (now > comp.next_blink_time) {
        comp.blink_factor = 1.0;
        static std::mt19937 rng{std::random_device{}()};
        std::uniform_real_distribution<double> dist(2.5, 5.0);
        comp.next_blink_time = now + dist(rng);
    } else {
        comp.blink_factor = std::max(0.0, comp.blink_factor - dt * 6.0);
    }

    comp.pet_factor = std::max(0.0, comp.pet_factor - dt * 1.5);

    if (comp.is_dragging) {
        double cur_x = 0.0;
        double cur_y = 0.0;
        if (fullscreen_canvas_) {
            cur_x = comp.drag_cursor_x;
            cur_y = comp.drag_cursor_y;
        } else {
            auto cur = get_global_cursor_pos(hyprland_);
            cur_x = cur ? cur->first - monitor_x_ : (comp.pos_x + comp.grab_offset_x);
            cur_y = cur ? cur->second - monitor_y_ : (comp.pos_y + comp.grab_offset_y);
        }
        if (comp.prev_cursor_x.has_value() && comp.prev_cursor_y.has_value() && dt > 0.001) {
            double inst_vx = (cur_x - *comp.prev_cursor_x) / dt;
            double inst_vy = (cur_y - *comp.prev_cursor_y) / dt;
            comp.cursor_vx = comp.cursor_vx * 0.35 + inst_vx * 0.65;
            comp.cursor_vy = comp.cursor_vy * 0.35 + inst_vy * 0.65;
        }
        comp.prev_cursor_x = cur_x;
        comp.prev_cursor_y = cur_y;

        double target_angle = std::clamp((comp.cursor_vx / 900.0) * 0.60, -0.65, 0.65);
        target_angle += std::sin(t * 3.5 + 1.4 + static_cast<double>(idx)) * 0.03;
        double accel = 150.0 * (target_angle - comp.drag_angle) - 13.5 * comp.drag_angular_vel;
        comp.drag_angular_vel += accel * dt;
        comp.drag_angle += comp.drag_angular_vel * dt;
    } else {
        if (std::abs(comp.drag_angle) > 0.001 || std::abs(comp.drag_angular_vel) > 0.001) {
            double accel = -120.0 * comp.drag_angle - 16.0 * comp.drag_angular_vel;
            comp.drag_angular_vel += accel * dt;
            comp.drag_angle += comp.drag_angular_vel * dt;
        } else {
            comp.drag_angle = 0.0;
            comp.drag_angular_vel = 0.0;
        }
        comp.prev_cursor_x = std::nullopt;
        comp.prev_cursor_y = std::nullopt;
        comp.cursor_vx = 0.0;
        comp.cursor_vy = 0.0;
    }

    const double comp_floor = floor_y_for(comp.pos_x, comp.pos_y, comp.character.get());
    if (!comp.is_dragging && comp.pos_y < comp_floor - 1.0) {
        if (comp.state != PetState::FALL && comp.state != PetState::BOUNCE) {
            comp.fall_height = std::max(comp.fall_height, comp_floor - comp.pos_y);
            comp.fall_start_y = comp.pos_y;
            comp.state = PetState::FALL;
        }
    }

    if (comp.state == PetState::FALL) {
        comp.vy += gravity_ * dt;
        comp.pos_y += comp.vy * dt;
        const double fall_floor = floor_y_for(comp.pos_x, comp.pos_y, comp.character.get());
        if (comp.pos_y >= fall_floor) {
            comp.pos_y = fall_floor;
            comp.vy = 0.0;
            const bool high_lift = comp.fall_height >= high_lift_threshold_ * scale_ || comp.cursor_vy > 500.0;
            if (high_lift) {
                comp.state = PetState::BOUNCE;
                comp.state_timer = 0.35;
                play_sound("boing", sound_enabled_);
            } else {
                comp.state = comp_activity();
            }
        }
        reposition_companion(idx);
    } else if (comp.state == PetState::BOUNCE) {
        comp.state_timer -= dt;
        if (comp.state_timer <= 0.0) {
            comp.state = comp_activity();
        }
    } else if (comp.state == PetState::IDLE && !comp.is_dragging && !comp.press_pending) {
        if (comp.completion_started_at == 0.0 && wander_enabled_ && (std::rand() % 1000) < 15) {
            comp.state = PetState::WALK;
            comp.state_timer = 2.0 + (std::rand() % 300) / 100.0;
            const auto [wmin, wmax] = walk_x_bounds_for(comp.pos_x, comp.pos_y, comp.character.get());
            if (comp.pos_x <= wmin + 20.0) comp.walk_dir = 1;
            else if (comp.pos_x >= wmax - 20.0) comp.walk_dir = -1;
            else {
                double nearest_dx = 1e9;
                double nearest_dist = 1e9;
                auto check_other = [&](double ox) {
                    const double d = std::abs(comp.pos_x - ox);
                    if (d < nearest_dist) {
                        nearest_dist = d;
                        nearest_dx = comp.pos_x - ox;
                    }
                };
                check_other(pos_x_);
                for (size_t j = 0; j < kMaxCompanions; ++j) {
                    if (j != idx && companions_[j].active) check_other(companions_[j].pos_x);
                }
                if (nearest_dist < 160.0 * scale_) {
                    comp.walk_dir = (nearest_dx >= 0.0) ? 1 : -1;
                } else {
                    comp.walk_dir = (std::rand() % 2 == 0) ? 1 : -1;
                }
            }
        }
    } else if (comp.state == PetState::WALK && !comp.is_dragging) {
        comp.state_timer -= dt;
        comp.walk_phase += dt * 3.0;
        comp.pos_x += walk_speed_ * comp.walk_dir * dt;
        const auto [wmin, wmax] = walk_x_bounds_for(comp.pos_x, comp.pos_y, comp.character.get());

        if (comp.pos_x <= wmin) {
            comp.pos_x = wmin;
            comp.walk_dir = 1;
        } else if (comp.pos_x >= wmax) {
            comp.pos_x = wmax;
            comp.walk_dir = -1;
        }

        const double walk_floor = floor_y_for(comp.pos_x, comp.pos_y, comp.character.get());
        if (comp.pos_y < walk_floor - 4.0) {
            comp.fall_height = walk_floor - comp.pos_y;
            comp.fall_start_y = comp.pos_y;
            comp.vy = 0.0;
            comp.state = PetState::FALL;
        } else if (std::abs(comp.pos_y - walk_floor) > 0.5) {
            comp.pos_y = walk_floor;
        }

        reposition_companion(idx);
        if (comp.state == PetState::WALK && comp.state_timer <= 0.0) {
            comp.state = PetState::IDLE;
        }
    }

    const auto& app_cfg = appearance();
    const bool comp_high_motion =
        comp.is_dragging ||
        comp.state == PetState::WALK || comp.state == PetState::FALL || comp.state == PetState::BOUNCE ||
        comp.state == PetState::PETTED || comp.state == PetState::NOTIFY || comp.state == PetState::TASK_COMPLETE ||
        std::abs(comp.drag_angle) > 0.002 || std::abs(comp.drag_angular_vel) > 0.002 ||
        comp.particles.has_active() || comp.bubble.is_visible() || (prev_bvis != comp.bubble.is_visible());
    const bool comp_ambient_anim = app_cfg.animate && !app_cfg.power_save;
    if (comp_high_motion || (comp_ambient_anim && (now - comp.last_paint) >= 0.032)) {
        comp.last_paint = now;
        invalidate_companion(idx);
    }
    const bool comp_limits_anim = app_cfg.animate && !app_cfg.power_save && app_cfg.particles > 0.01;
    const bool want_comp_limits = comp.env.has_value() && should_show_limits_for(*comp.env);
    if (comp.limits_shown != want_comp_limits ||
        (comp_limits_anim && want_comp_limits && (now - comp.last_limits_paint) >= 0.050)) {
        comp.last_limits_paint = now;
        update_companion_limits_window(idx);
    }
}

void PetWindow::on_companion_draw(size_t idx, QPainter& painter) {
    if (idx >= kMaxCompanions) return;
    auto& comp = companions_[idx];
    painter.save();
    if (fullscreen_canvas_) {
        painter.translate(comp.pos_x, comp.pos_y);
    }
    painter.setOpacity(std::clamp(appearance().mascot_opacity, 0.0, 1.0));
    const auto now = get_time_sec();
    const auto state = get_companion_state(idx);
    const auto t = now - (state == PetState::TASK_COMPLETE ? comp.completion_started_at : time_start_);
    float cx = win_w_ / 2.0f;
    float char_cy = win_h_ - 140.0f * scale_;

    if (comp.character) {
        comp.character->draw(
            painter,
            cx,
            char_cy,
            state,
            static_cast<float>(t),
            comp.walk_dir,
            static_cast<float>(comp.walk_phase),
            static_cast<float>(comp.pet_factor),
            static_cast<float>(comp.blink_factor),
            scale_,
            static_cast<float>(comp.drag_angle)
        );
    }

    comp.particles.draw(painter);

    const QRect mon = monitor_rect_for_pos(comp.pos_x, comp.pos_y, comp.character.get());
    float bubble_bottom_y = win_h_ - 280.0f * scale_;
    const float min_visible_bubble_bottom = static_cast<float>(mon.top() - comp.pos_y + 56.0 * scale_);
    if (bubble_bottom_y < min_visible_bubble_bottom) {
        bubble_bottom_y = std::min(static_cast<float>(win_h_ - 20.0 * scale_), min_visible_bubble_bottom);
    }
    comp.bubble.draw(painter, static_cast<float>(win_w_), cx, bubble_bottom_y);
    const auto rect = comp.bubble.get_rect();
    if (rect.x != comp.input_bubble_rect.x || rect.y != comp.input_bubble_rect.y ||
        rect.w != comp.input_bubble_rect.w || rect.h != comp.input_bubble_rect.h) {
        update_companion_input_shape(idx);
    }
    painter.restore();

    if (fullscreen_canvas_ && comp.limits_shown && watcher_ && comp.env) {
        painter.save();
        const QPointF lp = limits_origin_for(comp.pos_x, comp.pos_y);
        painter.translate(lp.x(), lp.y());
        const auto limits = watcher_->get_rate_limits_for(*comp.env);
        const auto palette = appearance().mode == ThemeMode::Automatic
            ? themes_.character_palette(comp.char_key)
            : themes_.palette();
        draw_limits_for(painter, limits, palette);
        painter.restore();
    }
}

bool PetWindow::on_companion_button_press(size_t idx, QMouseEvent* event) {
    if (idx >= kMaxCompanions) return false;
    auto& comp = companions_[idx];
    const double ex = event->position().x();
    const double ey = event->position().y();
    const double lx = fullscreen_canvas_ ? (ex - comp.pos_x) : ex;
    const double ly = fullscreen_canvas_ ? (ey - comp.pos_y) : ey;
    const QPoint menu_pos = comp.win
        ? comp.win->mapToGlobal(event->position().toPoint())
        : event->globalPosition().toPoint();
    if (comp.bubble.is_visible() && comp.bubble.is_inside(lx, ly)) {
        if (event->button() == Qt::LeftButton) {
            comp.bubble.dismiss();
            update_companion_input_shape(idx);
            return true;
        } else if (event->button() == Qt::RightButton) {
            show_context_menu(menu_pos, comp.win);
            return true;
        }
    }

    if (!is_inside_char(lx, ly)) {
        return false;
    }

    if (event->button() == Qt::LeftButton) {
        comp.press_pending = true;
        comp.press_position = {static_cast<int>(ex), static_cast<int>(ey)};
        comp.drag_max_lift = std::max(0.0, floor_y_for(comp.pos_x, comp.pos_y, comp.character.get()) - comp.pos_y);
        if (comp.state == PetState::WALK)
            comp.state = comp.env ? watcher_->get_display_activity_for(*comp.env) : PetState::IDLE;

        if (fullscreen_canvas_) {
            comp.grab_offset_x = static_cast<int>(lx);
            comp.grab_offset_y = static_cast<int>(ly);
            comp.drag_cursor_x = ex;
            comp.drag_cursor_y = ey;
            comp.prev_cursor_x = ex;
            comp.prev_cursor_y = ey;
        } else if (auto cur = get_global_cursor_pos(hyprland_)) {
            comp.grab_offset_x = cur->first - monitor_x_ - static_cast<int>(comp.pos_x);
            comp.grab_offset_y = cur->second - monitor_y_ - static_cast<int>(comp.pos_y);
            comp.prev_cursor_x = cur->first - monitor_x_;
            comp.prev_cursor_y = cur->second - monitor_y_;
        } else {
            comp.grab_offset_x = static_cast<int>(ex);
            comp.grab_offset_y = static_cast<int>(ey);
            comp.prev_cursor_x = comp.pos_x + comp.grab_offset_x;
            comp.prev_cursor_y = comp.pos_y + comp.grab_offset_y;
        }

        comp.cursor_vx = 0.0;
        comp.cursor_vy = 0.0;
        return true;
    } else if (event->button() == Qt::RightButton) {
        show_context_menu(menu_pos, comp.win);
        return true;
    }
    return false;
}

bool PetWindow::on_companion_motion_notify(size_t idx, QMouseEvent* event) {
    if (idx >= kMaxCompanions) return false;
    auto& comp = companions_[idx];
    if ((comp.press_pending || comp.is_dragging) && !(event->buttons() & Qt::LeftButton)) {
        cancel_companion_drag(idx);
        return false;
    }
    const double ex = event->position().x();
    const double ey = event->position().y();
    if (comp.press_pending && !comp.is_dragging) {
        const int dx = std::abs(static_cast<int>(ex) - comp.press_position.first);
        const int dy = std::abs(static_cast<int>(ey) - comp.press_position.second);
        if (dx + dy < QApplication::startDragDistance()) return true;
        if (!fullscreen_canvas_ && !overlay_can_position() && comp.win && comp.win->windowHandle()) {
            comp.press_pending = false;
            comp.win->windowHandle()->startSystemMove();
            return true;
        }
        comp.is_dragging = true;
        comp.state = PetState::DRAG;
        if (fullscreen_canvas_) {
            comp.drag_cursor_x = ex;
            comp.drag_cursor_y = ey;
            comp.prev_cursor_x = ex;
            comp.prev_cursor_y = ey;
            update_companion_input_shape(idx);
        } else {
            comp.prev_cursor_x.reset();
            comp.prev_cursor_y.reset();
        }
    }
    if (comp.is_dragging) {
        double target_x = 0.0, target_y = 0.0;
        if (fullscreen_canvas_) {
            comp.drag_cursor_x = ex;
            comp.drag_cursor_y = ey;
            target_x = ex - comp.grab_offset_x;
            target_y = ey - comp.grab_offset_y;
        } else if (auto cur = get_global_cursor_pos(hyprland_)) {
            target_x = cur->first - monitor_x_ - comp.grab_offset_x;
            target_y = cur->second - monitor_y_ - comp.grab_offset_y;
        } else {
            target_x = comp.pos_x + (ex - comp.grab_offset_x);
            target_y = comp.pos_y + (ey - comp.grab_offset_y);
        }

        comp.pos_x = target_x;
        comp.pos_y = target_y;
        clamp_mascot_pos(comp.pos_x, comp.pos_y, comp.character.get());
        comp.drag_max_lift = std::max(comp.drag_max_lift, std::max(0.0, floor_y_for(comp.pos_x, comp.pos_y, comp.character.get()) - comp.pos_y));

        reposition_companion(idx);
        return true;
    }
    return false;
}

bool PetWindow::on_companion_button_release(size_t idx, QMouseEvent* event) {
    if (idx >= kMaxCompanions) return false;
    auto& comp = companions_[idx];
    if (event->button() == Qt::LeftButton && (comp.press_pending || comp.is_dragging)) {
        const bool was_dragging = comp.is_dragging;
        comp.press_pending = false;
        comp.is_dragging = false;
        comp.prev_cursor_x = std::nullopt;
        comp.prev_cursor_y = std::nullopt;
        const double cur_floor = floor_y_for(comp.pos_x, comp.pos_y, comp.character.get());

        if (!was_dragging) {
            on_companion_petted(idx, false);
            if (comp.pos_y < cur_floor - 25.0 * scale_) {
                comp.fall_height = std::max(0.0, cur_floor - comp.pos_y);
                comp.fall_start_y = comp.pos_y;
                comp.state = PetState::FALL;
                comp.vy = 0.0;
            }
        } else {
            double height_above_floor = cur_floor - comp.pos_y;
            comp.fall_height = std::max(0.0, height_above_floor);
            comp.fall_start_y = comp.pos_y;

            if (height_above_floor <= 25.0 * scale_ && comp.cursor_vy <= 150.0) {
                comp.pos_y = cur_floor;
                reposition_companion(idx);
                comp.state = comp.env ? watcher_->get_display_activity_for(*comp.env) : PetState::IDLE;
                comp.vy = 0.0;
            } else if (height_above_floor > 0.0) {
                comp.state = PetState::FALL;
                comp.vy = std::max(0.0, comp.cursor_vy * 0.4);
            } else {
                comp.pos_y = cur_floor;
                reposition_companion(idx);
                comp.state = comp.env ? watcher_->get_display_activity_for(*comp.env) : PetState::IDLE;
                comp.vy = 0.0;
            }
        }
        update_companion_input_shape(idx);
        return true;
    }
    return false;
}

} // namespace aigirl

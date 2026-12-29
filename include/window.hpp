// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include <QPointer>
#include <QScreen>
#include <QSocketNotifier>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QWidget>

#include "binding.hpp"
#include "bubble.hpp"
#include "characters/character.hpp"
#include "demo_timeline.hpp"
#include "hyprland.hpp"
#include "limits_client.hpp"
#include "particles.hpp"
#include "state.hpp"
#include "theme_manager.hpp"
#include "watcher.hpp"

class QMouseEvent;
class QPainter;

namespace aigirl {

std::filesystem::path resolve_app_icon_path();

class PortalShortcuts;
class ThreadStatusClient;
class UpdateManager;
class WelcomeWindow;

class PetWindow {
public:
    PetWindow(
        std::shared_ptr<ModelWatcher> watcher,
        float scale = 1.0f,
        bool layer_overlay = true,
        bool watch_env = false
    );
    ~PetWindow();

    void show();
    void quit(bool user_initiated = true);

    const std::string& get_current_char_key() const { return current_char_key_; }
    const std::string& get_current_display_name() const { return current_display_name_; }
    PetState get_state() const;
    std::string get_pose() const { return sprite_state_key(get_state(), walk_dir_); }
    std::pair<double, double> get_position() const { return {pos_x_, pos_y_}; }
    bool is_wander_enabled() const { return wander_enabled_; }
    void set_wander_enabled(bool e);
    void toggle_wander() { set_wander_enabled(!wander_enabled_); }
    bool is_sound_enabled() const { return sound_enabled_; }
    void set_sound_enabled(bool e);
    bool is_watch_enabled() const { return watch_env_; }
    void set_watch_enabled(bool e);
    void set_watch_preference(bool enable);
    bool is_autostart_enabled() const;
    bool set_autostart_enabled(bool enable);
    void select_character(const std::optional<std::string>& key);
    void select_character_for(EnvKind env, const std::optional<std::string>& key);
    void enable_watch() { set_watch_enabled(true); }

    void apply_binding(const AppConfig& new_config, bool persist = true);
    void set_follow_bound_monitor(bool follow);
    void set_display_monitor(const std::string& monitor_mode);
    void set_limits_visibility(LimitsVisibility vis);
    bool is_multi_agent_enabled() const;
    void set_multi_agent_enabled(bool enabled);
    static constexpr size_t kMaxCompanions = 2;
    struct ActiveSlotInfo {
        EnvKind env;
        std::string char_key;
        std::string display_name;
        bool is_primary{false};
    };

    bool has_companion() const;
    size_t companion_count() const;
    std::optional<EnvKind> get_primary_slot_env() const { return primary_slot_env_; }
    std::optional<EnvKind> get_companion_env() const;
    std::vector<EnvKind> get_companion_envs() const;
    const std::string& get_companion_char_key() const;
    std::vector<std::string> get_companion_char_keys() const;
    std::string get_companion_pose() const;
    std::vector<ActiveSlotInfo> active_slots() const;
    nlohmann::json secondary_status() const;
    nlohmann::json companions_status() const;

    void force_petted(bool show_thanks = false);
    bool is_speech_visible() const { return bubble_.is_visible(); }
    void start_demo();
    bool is_demo_running() const { return is_demo_running_; }
    void show_welcome();
    void hide_welcome();
    void toggle_welcome();
    bool select_panel_page(std::string_view page);
    nlohmann::json panel_status() const;
    bool is_mascot_visible() const;
    void set_panel_open(bool open);
    const AppearanceConfig& appearance() const { return watcher_->get_config().appearance; }
    ThemeManager& themes() { return themes_; }
    const ThemeManager& themes() const { return themes_; }
    void set_appearance(const AppearanceConfig& a);
    void set_mascot_layer(bool overlay) { set_layer(overlay); }
    void init_panel_shortcut();
    void log_startup_snapshot() const;
    std::string set_panel_hotkey(const std::string& key);
    const std::string& panel_hotkey_status() const { return panel_hotkey_status_; }
    void show_diagnostics();
    void set_whats_new_previous_version(std::string previous_version) { whats_new_previous_version_ = std::move(previous_version); }
    void show_whats_new(const std::string& previous_version = {});
    bool select_codex_session(std::string_view id);
    void refresh_welcome();
    bool is_welcome_visible() const;
    bool are_limits_visible() const { return limits_shown_; }

    std::shared_ptr<ModelWatcher> get_watcher() const { return watcher_; }
    UpdateManager* get_updater() const { return updater_.get(); }
    const HyprlandIPC& get_hyprland() const { return hyprland_; }

    void on_draw(QPainter& painter);
    bool on_button_press(QMouseEvent* event);
    bool on_button_release(QMouseEvent* event);
    bool on_motion_notify(QMouseEvent* event);
    bool on_tick();

    void on_model_changed(const std::string& char_key, const std::string& display_name, const std::string& announcement);
    void on_activity_changed(PetState new_activity, const std::string& reason);
    void on_env_changed(EnvKind new_env);

private:
    std::shared_ptr<ModelWatcher> watcher_;
    std::unique_ptr<AntigravityLimitsClient> agy_limits_client_;
    std::unique_ptr<LimitsClient> codex_limits_client_;
    std::shared_ptr<ThreadStatusClient> thread_status_client_;
    std::unique_ptr<UpdateManager> updater_;
    float scale_{1.0f};
    bool layer_overlay_{true};
    bool watch_env_{false};
    bool saw_running_agent_{false};
    bool auto_close_pending_{false};
    int env_miss_count_{0};
    int target_miss_count_{0};
    std::unique_ptr<QTimer> tick_timer_;
    std::unique_ptr<QTimer> config_save_timer_;
    std::unique_ptr<QSocketNotifier> hypr_events_notifier_;
    bool quitting_{};
    double last_watch_check_{0.0};
    double watch_grace_until_{0.0};
    HyprlandIPC hyprland_;
    std::unique_ptr<PortalShortcuts> portal_shortcuts_;
    ThemeManager themes_;
    HyprlandIPC::PanelBinding panel_shortcut_;
    bool panel_open_{}, blur_applied_{}, dim_applied_{}, panel_rules_applied_{};
    int hypr_events_fd_{-1};
    std::string hypr_events_data_, panel_hotkey_status_;
    void install_panel_shortcut(bool interactive = false);
    void apply_blur();
    void resize_mascot(double scale);
    void flush_appearance();
    std::tuple<float, float, float> theme_accent() const;

    // Screen & geometry
    QPointer<QScreen> monitor_;
    int current_monitor_id_{-1};
    int monitor_x_{0};
    int monitor_y_{0};
    int screen_w_{1920};
    int screen_h_{1080};
    bool multi_monitor_span_{false};
    std::vector<QRect> workspace_rects_;
    int win_w_{380};
    int win_h_{420};
    double floor_y_{650.0};
    double pos_x_{500.0};
    double pos_y_{650.0};

    // State & physics
    PetState state_{PetState::IDLE};
    double state_timer_{0.0};
    double walk_speed_{80.0};
    int walk_dir_{1};
    double walk_phase_{0.0};
    bool wander_enabled_{true};
    bool sound_enabled_{true};

    // Dragging & inertia
    bool fullscreen_canvas_{false};
    bool is_dragging_{false};
    bool press_pending_{false};
    QRect prev_dirty_rect_;
    std::pair<int, int> press_position_{0, 0};
    int grab_offset_x_{190};
    int grab_offset_y_{210};
    double drag_cursor_x_{0.0};
    double drag_cursor_y_{0.0};
    double vy_{0.0};
    double gravity_{1400.0};
    double drag_angle_{0.0};
    double drag_angular_vel_{0.0};
    double cursor_vx_{0.0};
    double cursor_vy_{0.0};
    std::optional<double> prev_cursor_x_{std::nullopt};
    std::optional<double> prev_cursor_y_{std::nullopt};
    double fall_height_{0.0};
    double fall_start_y_{0.0};
    double drag_max_lift_{0.0};
    double high_lift_threshold_{80.0};

    // Timers
    double time_start_{0.0};
    double last_tick_{0.0};
    double last_primary_paint_{0.0};
    double last_limits_paint_{0.0};
    bool completion_pending_{};
    double completion_started_at_{};
    double pet_factor_{0.0};
    double blink_factor_{0.0};
    double next_blink_time_{0.0};

    // Graphics & widgets
    QWidget* win_{nullptr};
    QWidget* limits_win_{nullptr};
    bool limits_shown_{false};
    void build_limits_window();
    void update_limits_window();
    QPointF limits_origin_for(double pet_x, double pet_y) const;
    void draw_limits(QPainter& painter);
    void draw_limits_for(QPainter& painter, const nlohmann::json& limits, const Palette& palette);
    bool should_show_limits() const;
    bool should_show_limits_for(EnvKind env) const;
    ParticleSystem particle_system_;
    SpeechBubble bubble_;
    std::unique_ptr<WelcomeWindow> welcome_window_;
    QPointer<QWidget> whats_new_popup_;
    std::string whats_new_previous_version_;
    std::unique_ptr<QSystemTrayIcon> tray_icon_;
    std::unique_ptr<QMenu> tray_menu_;
    QMetaObject::Connection screen_geom_conn_;
    std::vector<QMetaObject::Connection> screen_geom_conns_;
    bool system_sleeping_{false};
    double last_battery_check_{0.0};
    bool on_battery_{false};

    // Character
    std::string current_char_key_{"4-hydrogen"};
    std::string current_display_name_;
    std::shared_ptr<BaseCharacter> character_;

    // Secondary companion mascots when additional AI agents from distinct providers are open
    struct Companion {
        bool active{false};
        bool visible{false};
        std::optional<EnvKind> env;
        std::string char_key;
        std::string display_name;
        std::shared_ptr<BaseCharacter> character;
        QWidget* win{nullptr};
        QWidget* limits_win{nullptr};
        bool limits_shown{false};
        ParticleSystem particles;
        SpeechBubble bubble;
        BubbleRect input_bubble_rect;
        double pos_x{0.0};
        double pos_y{0.0};
        PetState state{PetState::IDLE};
        PetState last_activity{PetState::IDLE};
        double state_timer{0.0};
        int walk_dir{-1};
        double walk_phase{0.0};
        bool is_dragging{false};
        bool press_pending{false};
        QRect prev_dirty_rect;
        std::pair<int, int> press_position{0, 0};
        int grab_offset_x{190};
        int grab_offset_y{210};
        double drag_cursor_x{0.0};
        double drag_cursor_y{0.0};
        double vy{0.0};
        double drag_angle{0.0};
        double drag_angular_vel{0.0};
        double cursor_vx{0.0};
        double cursor_vy{0.0};
        std::optional<double> prev_cursor_x;
        std::optional<double> prev_cursor_y;
        double fall_height{0.0};
        double fall_start_y{0.0};
        double drag_max_lift{0.0};
        bool completion_pending{false};
        double completion_started_at{0.0};
        double pet_factor{0.0};
        double blink_factor{0.0};
        double next_blink_time{0.0};
        double last_paint{0.0};
        double last_limits_paint{0.0};
    };
    std::array<Companion, kMaxCompanions> companions_{};
    EnvKind primary_slot_env_{EnvKind::ANTIGRAVITY_APP};
    PetState primary_last_activity_{PetState::IDLE};

    const Companion* first_active_companion() const;
    nlohmann::json companion_status_json(size_t idx) const;
    void build_companion_windows(size_t idx);
    void init_companion_slot(size_t idx, EnvKind comp_env, double now);
    void sync_companion();
    void show_companion(size_t idx);
    void show_active_companions();
    void hide_companion(size_t idx);
    void hide_all_companions();
    void update_companion(size_t idx, double now, double dt, double t);
    void update_companion_input_shape(size_t idx);
    void update_companion_limits_window(size_t idx);
    PetState get_companion_state(size_t idx) const;
    void on_companion_draw(size_t idx, QPainter& painter);
    bool on_companion_button_press(size_t idx, QMouseEvent* event);
    bool on_companion_button_release(size_t idx, QMouseEvent* event);
    bool on_companion_motion_notify(size_t idx, QMouseEvent* event);
    void on_companion_petted(size_t idx, bool show_thanks = false);

    // Demo
    bool is_demo_running_{false};
    DemoTimeline demo_;
    bool demo_gliding_{false};
    bool demo_swing_{false};
    double glide_start_{0}, glide_duration_{1};
    double glide_x_{0}, glide_y_{0}, glide_target_x_{0}, glide_target_y_{0};
    BubbleRect input_bubble_rect_;

    void build_window();
    void setup_screen_watchers();
    void setup_macos_tray();
    void persist_mascot_position(bool immediate = false);
    void set_monitor(QScreen* mon);
    void watch_all_screens();
    void apply_display_monitor_config(bool preserve_global_pos = true);
    QScreen* find_neighbor_screen(QScreen* from, int dx, int dy) const;
    bool try_wayland_screen_transfer(double& x, double& y, int dx, int dy, bool dragging, size_t comp_idx = kMaxCompanions);
    void on_canvas_resized(int w, int h);
    void invalidate_primary();
    void invalidate_companion(size_t idx);
    void reposition_primary();
    void reposition_companion(size_t idx);
    void cancel_primary_drag();
    void cancel_companion_drag(size_t idx);
    void update_input_shape();
    void sync_monitor_to_bound_window();
    void apply_monitor_geometry(QScreen* mon, const QRect& geom);
    QRectF get_visible_char_bounds(const BaseCharacter* ch = nullptr) const;
    QRect primary_workspace_rect() const;
    QRect monitor_rect_for_pos(double x, double y, const BaseCharacter* ch = nullptr) const;
    bool has_neighbor_rect(const QRect& mon, int dx, int dy, double ref_x, double ref_y) const;
    double min_x_in(const QRect& mon, const BaseCharacter* ch = nullptr) const;
    double max_x_in(const QRect& mon, const BaseCharacter* ch = nullptr) const;
    double min_y_in(const QRect& mon, const BaseCharacter* ch = nullptr) const;
    double floor_y_in(const QRect& mon, const BaseCharacter* ch = nullptr) const;
    double floor_y_for(double x, double y, const BaseCharacter* ch = nullptr) const;
    void clamp_mascot_pos(double& x, double& y, const BaseCharacter* ch = nullptr) const;
    std::pair<double, double> walk_x_bounds_for(double x, double y, const BaseCharacter* ch = nullptr) const;
    std::tuple<int, int, int, int> get_char_rect() const;
    bool is_inside_char(double x, double y) const;
    bool is_high_lift() const;

    void on_petted();
    void show_context_menu(const QPoint& global_pos, QWidget* anchor_win = nullptr);
    void set_layer(bool overlay);
    bool is_watched_env_running() const;

    void demo_glide(double target_x, double target_y, double duration, bool swing = true);
    void update_demo(double now);
    void stop_demo();
    void set_demo_state(PetState state);
    void set_demo_character(const std::string& char_key, const std::string& display_name, PetState state);

    struct TerminalTelemetryState {
        double last_poll_at{-1.0};
        double last_heartbeat_at{-1.0};
        std::string last_procs;
        std::string last_session;
        std::string last_codex_limits;
        std::string last_agy_limits;
        std::string last_claude_limits;
        std::string last_transport;
        std::string last_errors;
        std::string last_companion;
        bool last_dragging{false};
        bool last_panel_open{false};
        int last_watch_miss{0};
    };
    TerminalTelemetryState telemetry_;
    void poll_terminal_telemetry(double now);
};

} // namespace aigirl

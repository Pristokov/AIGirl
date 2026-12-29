// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <vector>
#include <nlohmann/json.hpp>
#include "antigravity_watcher.hpp"
#include "binding.hpp"
#include "claude_watcher.hpp"
#include "codex_watcher.hpp"
#include "deepseek_watcher.hpp"
#include "characters/model_registry.hpp"
#include "hyprland.hpp"
#include "process.hpp"
#include "state.hpp"

namespace aigirl {

struct EnvironmentContext {
    ProcessSnapshot processes;
    std::optional<EnvKind> focused_env;
    std::string focused_workspace;
    std::string antigravity_window_title;
    std::optional<EnvKind> bound_window_env;
    std::string bound_window_workspace;
    bool bound_window_alive{false};
    int bound_monitor_id{-1};
};

// Coordinates Antigravity App/CLI, Codex App/CLI, Claude Code CLI, and DeepSeek Harness watchers with IDE binding.
class ModelWatcher {
public:
    using ModelChangedCb = std::function<void(const std::string& char_key,
                                              const std::string& display_name,
                                              const std::string& announcement)>;
    using ActivityChangedCb = std::function<void(PetState new_activity,
                                                 const std::string& reason)>;
    using EnvChangedCb = std::function<void(EnvKind new_env)>;

    explicit ModelWatcher(AppConfig config = {}, bool background = false);

    void set_on_model_changed(ModelChangedCb cb) { on_model_changed_ = std::move(cb); }
    void set_on_activity_changed(ActivityChangedCb cb) { on_activity_changed_ = std::move(cb); }
    void set_on_env_changed(EnvChangedCb cb) { on_env_changed_ = std::move(cb); }

    void set_on_completed(std::function<void()> cb) { on_completed_ = std::move(cb); }
    void set_on_secondary_completed(std::function<void()> cb) { on_secondary_completed_ = std::move(cb); }
    void set_on_companion_completed(std::function<void(EnvKind)> cb) { on_companion_completed_ = std::move(cb); }

    void set_config(const AppConfig& config);
    void set_watch_preference(bool watch) { config_.watch_environment=watch; }
    void set_appearance(const AppearanceConfig& appearance) { config_.appearance=appearance; }
    const AppConfig& get_config() const { return config_; }

    void set_forced_character(const std::optional<std::string>& char_id);
    void set_forced_character_for(EnvKind env, const std::optional<std::string>& char_id);
    std::optional<std::string> get_forced_character_for(EnvKind env) const;
    void set_forced_activity(const std::optional<PetState>& activity);

    // Optional external context injection for deterministic testing.
    void set_use_system_context(bool enabled) { use_system_context_ = enabled; }
    void set_environment_context(const EnvironmentContext& ctx) { env_context_ = ctx; }
    const EnvironmentContext& get_environment_context() const { return env_context_; }

    void poll(bool force_notify = false);

    EnvKind get_active_env() const { return active_env_; }
    std::optional<EnvKind> get_secondary_env() const { return secondary_env_; }
    const std::vector<EnvKind>& get_secondary_envs() const { return secondary_envs_; }
    const std::string& get_current_character() const { return current_character_; }
    std::string get_character_for(EnvKind env) const;
    std::string get_display_name_for(EnvKind env) const;
    const std::string& get_secondary_character() const { return secondary_character_; }
    const std::string& get_secondary_display_name() const { return secondary_display_name_; }
    const SessionInfo& current_session() const { return current_session_; }
    const SessionInfo& secondary_session() const { return secondary_session_; }
    const SessionInfo& codex_session(EnvKind env) const { return env==EnvKind::CODEX_CLI?codex_cli_.session():codex_app_.session(); }
    bool connection_error(EnvKind env) const;
    SessionInfo environment_session(EnvKind env) const;
    const std::string& get_current_raw_model() const { return current_raw_model_; }
    const std::string& get_secondary_raw_model() const { return secondary_raw_model_; }
    std::optional<std::string> get_forced_character() const { return get_forced_character_for(active_env_); }
    PetState get_current_activity() const { return current_activity_; }
    PetState get_display_activity() const;
    PetState get_activity_for(EnvKind env) const;
    PetState get_display_activity_for(EnvKind env) const;
    PetState get_secondary_activity() const { return secondary_activity_; }
    PetState get_secondary_display_activity() const;
    const std::optional<PetState>& get_forced_activity() const { return force_activity_; }
    std::string get_session_path() const;
    std::string get_session_path_for(EnvKind env) const;
    std::string get_codex_home() const { return path_text(sessions_->codex_home()); }
    std::string get_source_dir(EnvKind env) const;
    std::string get_codex_thread_id() const;

    bool select_session(std::string_view id);
    nlohmann::json diagnostics() const;
    void observe_app_server(std::vector<std::pair<std::string, SessionEvent>> events) {
        if (cli_sessions_ && cli_sessions_ != sessions_) cli_sessions_->observe(events);
        sessions_->observe(std::move(events));
    }
    void update_codex_runtime(std::string id, std::optional<RuntimeStatus> status);
    void set_codex_transport(std::string path, std::string status);
    const std::string& selected_session() const { return config_.codex_session_id; }
    nlohmann::json get_rate_limits() const;
    nlohmann::json get_rate_limits_for(EnvKind env) const;
    void update_account_limits(const nlohmann::json& limits);
    void update_antigravity_limits(const nlohmann::json& usage_data);
    void refresh_claude_limits() { claude_cli_.refresh_limits(); poll(true); }

    static EnvironmentContext gather_system_context(const AppConfig& cfg, const HyprlandIPC& hypr);

private:
    AppConfig config_;
    bool background_{false};
    AntigravityMonitor agy_app_{EnvKind::ANTIGRAVITY_APP};
    AntigravityMonitor agy_cli_{EnvKind::ANTIGRAVITY_CLI};
    ClaudeMonitor claude_cli_;
    DeepSeekMonitor deepseek_harness_;
    std::shared_ptr<SessionManager> sessions_;
    std::shared_ptr<SessionManager> cli_sessions_;
    std::shared_ptr<const SessionInventory> inventory_;
    std::shared_ptr<const SessionInventory> cli_inventory_;
    CodexDesktopMonitor codex_app_;
    CodexCLIMonitor codex_cli_;
    ModelRegistry models_;
    std::string runtime_id_, transport_path_, transport_status_;
    std::optional<RuntimeStatus> runtime_status_;
    SessionInfo current_session_;
    SessionInfo secondary_session_;
    std::array<SessionInfo, 6> prev_env_sessions_{};
    std::function<void()> on_completed_;
    std::function<void()> on_secondary_completed_;
    std::function<void(EnvKind)> on_companion_completed_;

    bool use_system_context_{true};
    HyprlandIPC hyprland_;
    EnvironmentContext env_context_;

    ModelChangedCb on_model_changed_;
    ActivityChangedCb on_activity_changed_;
    EnvChangedCb on_env_changed_;

    EnvKind active_env_{EnvKind::ANTIGRAVITY_APP};
    EnvKind reported_env_{EnvKind::ANTIGRAVITY_APP};
    std::optional<EnvKind> last_focused_env_;
    std::optional<EnvKind> secondary_env_;
    std::vector<EnvKind> secondary_envs_;
    bool had_running_process_{false};
    std::array<bool, 6> env_polled_once_{};
    std::array<double, 6> next_idle_env_poll_{};
    bool codex_polled_once_{false};
    double next_idle_codex_poll_{0.0};
    std::string current_raw_model_{"gemini-4-hydrogen-xhigh"};
    std::string current_character_{"4-hydrogen"};
    std::string secondary_raw_model_;
    std::string secondary_character_;
    std::string secondary_display_name_;
    std::optional<std::string> force_character_;
    std::optional<std::string> force_antigravity_character_;
    std::optional<std::string> force_codex_character_;
    std::optional<std::string> force_claude_character_;
    std::optional<std::string> force_deepseek_character_;
    std::optional<PetState> force_activity_;
    PetState current_activity_{PetState::IDLE};
    PetState reported_activity_{PetState::IDLE};
    PetState secondary_activity_{PetState::IDLE};
    nlohmann::json agy_usage_groups_{nlohmann::json::array()};
    double agy_limits_updated_at_{0.0};
    std::string agy_usage_status_;

    EnvKind resolve_active_env() const;
    std::vector<EnvKind> resolve_secondary_envs() const;
    std::optional<EnvKind> resolve_secondary_env() const;
    bool any_enabled_process_running() const;
    std::string workspace_hint_for(EnvKind env) const;
    PetState activity_for(EnvKind env) const;
    PetState display_activity_for(EnvKind env) const;
    double last_event_time_for(EnvKind env) const;
    bool turn_active_for(EnvKind env) const;

    std::tuple<std::string, std::string, std::string> classify_character(const std::string& model, EnvKind env) const;
    void update_character(bool force_notify);
};

} // namespace aigirl

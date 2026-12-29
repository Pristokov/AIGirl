// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <nlohmann/json.hpp>
#include "appearance.hpp"

namespace aigirl {

enum class EnvKind {
    ANTIGRAVITY_APP,
    ANTIGRAVITY_CLI,
    CODEX_APP,
    CODEX_CLI,
    CLAUDE_CLI,
    DEEPSEEK_HARNESS
};

enum class BindingTarget {
    AUTO,
    ANTIGRAVITY_APP,
    ANTIGRAVITY_CLI,
    CODEX_APP,
    CODEX_CLI,
    CLAUDE_CLI,
    DEEPSEEK_HARNESS,
    BOUND_WINDOW
};

enum class LimitsVisibility {
    AUTO,
    ALWAYS,
    HIDDEN
};

struct WindowBinding {
    std::string address;
    std::string wm_class;
    std::string initial_class;
    std::string title_hint;
    std::optional<EnvKind> target_env;
    std::string workspace_path;

    bool empty() const {
        return address.empty() && wm_class.empty() && initial_class.empty();
    }
};

struct AppConfig {
    BindingTarget target{BindingTarget::AUTO};
    WindowBinding window;
    AppearanceConfig appearance;
    std::string codex_session_id;
    std::optional<std::string> manual_character;
    std::optional<std::string> manual_character_antigravity;
    std::optional<std::string> manual_character_codex;
    std::optional<std::string> manual_character_claude;
    std::optional<std::string> manual_character_deepseek;
    bool watch_environment{true};
    bool track_antigravity_app{true};
    bool track_antigravity_cli{true};
    bool track_codex_app{true};
    bool track_codex_cli{true};
    bool track_claude_cli{true};
    bool track_deepseek_harness{true};
    std::string codex_app_home;
    std::string codex_cli_home;
    std::string antigravity_app_home;
    std::string antigravity_cli_home;
    std::string claude_cli_home;
    std::string deepseek_harness_home;
    bool show_welcome_on_start{true};
    bool follow_bound_monitor{true};
    LimitsVisibility limits_visibility{LimitsVisibility::HIDDEN};
    bool wander_enabled{true};
    bool sound_enabled{true};
    bool layer_overlay{true};
    bool multi_agent_mascots{false};
    bool auto_check_updates{true};
    std::string display_monitor{"all"}; // "all" = span all monitors, "auto" = primary / follow bound window, or QScreen::name()
    std::string last_seen_version;
    std::string update_repo{"Pristokov/AIGirl"};
    std::string update_github_token;
    std::optional<double> mascot_pos_x;
    std::optional<double> mascot_pos_y;
    std::unordered_map<std::string, EnvKind> class_mappings;

    bool is_env_enabled(EnvKind env) const {
        if (target == BindingTarget::ANTIGRAVITY_APP) return env == EnvKind::ANTIGRAVITY_APP;
        if (target == BindingTarget::ANTIGRAVITY_CLI) return env == EnvKind::ANTIGRAVITY_CLI;
        if (target == BindingTarget::CODEX_APP) return env == EnvKind::CODEX_APP;
        if (target == BindingTarget::CODEX_CLI) return env == EnvKind::CODEX_CLI;
        if (target == BindingTarget::CLAUDE_CLI) return env == EnvKind::CLAUDE_CLI;
        if (target == BindingTarget::DEEPSEEK_HARNESS) return env == EnvKind::DEEPSEEK_HARNESS;
        if (target == BindingTarget::BOUND_WINDOW && window.target_env.has_value()) {
            return env == *window.target_env;
        }
        switch (env) {
            case EnvKind::ANTIGRAVITY_APP: return track_antigravity_app;
            case EnvKind::ANTIGRAVITY_CLI: return track_antigravity_cli;
            case EnvKind::CODEX_APP: return track_codex_app;
            case EnvKind::CODEX_CLI: return track_codex_cli;
            case EnvKind::CLAUDE_CLI: return track_claude_cli;
            case EnvKind::DEEPSEEK_HARNESS: return track_deepseek_harness;
        }
        return true;
    }

    bool any_antigravity_enabled() const {
        return is_env_enabled(EnvKind::ANTIGRAVITY_APP) || is_env_enabled(EnvKind::ANTIGRAVITY_CLI);
    }

    bool any_codex_enabled() const {
        return is_env_enabled(EnvKind::CODEX_APP) || is_env_enabled(EnvKind::CODEX_CLI);
    }

    bool any_claude_enabled() const {
        return is_env_enabled(EnvKind::CLAUDE_CLI);
    }

    bool any_deepseek_enabled() const {
        return is_env_enabled(EnvKind::DEEPSEEK_HARNESS);
    }

    const std::string& source_dir(EnvKind env) const {
        switch (env) {
            case EnvKind::ANTIGRAVITY_APP: return antigravity_app_home;
            case EnvKind::ANTIGRAVITY_CLI: return antigravity_cli_home;
            case EnvKind::CODEX_APP: return codex_app_home;
            case EnvKind::CODEX_CLI: return codex_cli_home;
            case EnvKind::CLAUDE_CLI: return claude_cli_home;
            case EnvKind::DEEPSEEK_HARNESS: return deepseek_harness_home;
        }
        return antigravity_app_home;
    }

    void set_source_dir(EnvKind env, std::string path) {
        switch (env) {
            case EnvKind::ANTIGRAVITY_APP: antigravity_app_home = std::move(path); break;
            case EnvKind::ANTIGRAVITY_CLI: antigravity_cli_home = std::move(path); break;
            case EnvKind::CODEX_APP: codex_app_home = std::move(path); break;
            case EnvKind::CODEX_CLI: codex_cli_home = std::move(path); break;
            case EnvKind::CLAUDE_CLI: claude_cli_home = std::move(path); break;
            case EnvKind::DEEPSEEK_HARNESS: deepseek_harness_home = std::move(path); break;
        }
    }
};

std::string env_kind_to_string(EnvKind env);
std::string env_kind_label(EnvKind env);
std::optional<EnvKind> string_to_env_kind(std::string_view s);
inline bool is_codex_env(EnvKind env) {
    return env == EnvKind::CODEX_APP || env == EnvKind::CODEX_CLI;
}
inline bool is_antigravity_env(EnvKind env) {
    return env == EnvKind::ANTIGRAVITY_APP || env == EnvKind::ANTIGRAVITY_CLI;
}
inline bool is_claude_env(EnvKind env) {
    return env == EnvKind::CLAUDE_CLI;
}
inline bool is_deepseek_env(EnvKind env) {
    return env == EnvKind::DEEPSEEK_HARNESS;
}
inline const char* env_provider_label(EnvKind env) {
    if (is_antigravity_env(env)) return "Antigravity";
    if (is_claude_env(env)) return "ClaudeCode";
    if (is_deepseek_env(env)) return "DeepSeekHarness";
    return "Codex";
}
inline bool same_env_provider(EnvKind a, EnvKind b) {
    return is_antigravity_env(a) == is_antigravity_env(b) &&
           is_codex_env(a) == is_codex_env(b) &&
           is_claude_env(a) == is_claude_env(b) &&
           is_deepseek_env(a) == is_deepseek_env(b);
}

std::string binding_target_to_string(BindingTarget target);
std::string binding_target_label(BindingTarget target);
std::optional<BindingTarget> string_to_binding_target(std::string_view s);

std::string limits_visibility_to_string(LimitsVisibility vis);
LimitsVisibility string_to_limits_visibility(std::string_view s);

std::optional<EnvKind> infer_env_from_class(const std::string& wm_class, const std::string& title = "");
bool is_terminal_class(const std::string& wm_class);

nlohmann::json config_to_json(const AppConfig& cfg);
AppConfig config_from_json(const nlohmann::json& j);

std::filesystem::path get_config_path();
AppConfig load_config();
bool save_config(const AppConfig& cfg);

} // namespace aigirl

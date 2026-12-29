// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "watcher.hpp"
#include "characters/catalog.hpp"
#include "platform.hpp"
#ifdef __APPLE__
#include "platform/macos/macos_desktop.hpp"
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <ctime>
#include <iomanip>
#include <sstream>
#include <vector>

namespace aigirl {
namespace {

std::string lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool is_terminal_window(const HyprWindowInfo& w) {
    if (is_terminal_class(w.wm_class) || is_terminal_class(w.initial_class)) return true;
    const auto cls = lower_ascii(w.wm_class);
    const auto init = lower_ascii(w.initial_class);
    auto is_win_term = [](const std::string& s) {
        return s == "consolewindowclass" || s == "cascadia_hosting_window_class" ||
               s == "powershell_ise" || s == "windowspowershell";
    };
    return is_win_term(cls) || is_win_term(init);
}

bool is_generic_windows_system_cwd(const std::string& cwd) {
    auto low = lower_ascii(cwd);
    std::replace(low.begin(), low.end(), '\\', '/');
    return low.find("/windows/system32") != std::string::npos ||
           low.find("/program files/windowsapps/") != std::string::npos;
}

std::optional<EnvKind> resolve_window_env(const AppConfig& cfg,
                                          const HyprWindowInfo& w,
                                          const std::optional<EnvKind>& explicit_target = std::nullopt,
                                          pid_t ignore_pid = -1) {
    if (explicit_target) return explicit_target;

    const auto cls = lower_ascii(w.wm_class);
    const auto init = lower_ascii(w.initial_class);
    if (auto it = cfg.class_mappings.find(cls); it != cfg.class_mappings.end()) {
        return it->second;
    }
    if (auto it = cfg.class_mappings.find(init); it != cfg.class_mappings.end()) {
        return it->second;
    }

    if (is_terminal_window(w)) {
        if (auto term_env = detect_terminal_ai_env(w.pid, "/proc", ignore_pid)) {
            return term_env;
        }
        const auto title_l = lower_ascii(w.title);
        if (title_l.find("codex") != std::string::npos) return EnvKind::CODEX_CLI;
        if (title_l.find("claude") != std::string::npos) return EnvKind::CLAUDE_CLI;
        if (title_l.find("deepseek") != std::string::npos || title_l.find("dsh") != std::string::npos) {
            return EnvKind::DEEPSEEK_HARNESS;
        }
        if (title_l.find("antigravity") != std::string::npos || title_l.find("agy") != std::string::npos) {
            return EnvKind::ANTIGRAVITY_CLI;
        }
        // Windows 11 Default Terminal Handoff / detached PowerShell or CMD window:
        // WindowsTerminal.exe may not be the parent PID of powershell.exe, and PowerShell
        // does not append the running command (`agy`) to the window title like CMD does.
        if (auto detached = detect_detached_terminal_ai_env(w.wm_class, w.title, "/proc", ignore_pid)) {
            return detached;
        }
        if (!w.initial_class.empty()) {
            if (auto detached = detect_detached_terminal_ai_env(w.initial_class, w.title, "/proc", ignore_pid)) {
                return detached;
            }
        }
        return std::nullopt;
    }

    if (auto inferred = infer_env_from_class(w.wm_class, w.title)) return inferred;
    return infer_env_from_class(w.initial_class, w.title);
}

std::string infer_workspace_from_window(const HyprWindowInfo& w,
                                        const std::optional<EnvKind>& resolved_env = std::nullopt,
                                        pid_t ignore_pid = -1) {
    if (w.pid <= 0) return "";
    if (is_terminal_window(w)) {
        if (auto cwd = get_process_cwd(w.pid)) {
            if (!is_generic_windows_system_cwd(*cwd)) return *cwd;
        }
        if (resolved_env && (*resolved_env == EnvKind::ANTIGRAVITY_CLI || *resolved_env == EnvKind::CODEX_CLI ||
                             *resolved_env == EnvKind::CLAUDE_CLI || *resolved_env == EnvKind::DEEPSEEK_HARNESS)) {
            if (auto cli_cwd = get_ai_cli_cwd(*resolved_env, "/proc", ignore_pid)) {
                return *cli_cwd;
            }
        }
    }
    return "";
}

int activity_rank(PetState s) {
    switch (s) {
        case PetState::NOTIFY: return 5;
        case PetState::PETTED: return 4;
        case PetState::WORKING: return 3;
        case PetState::READING: return 2;
        case PetState::THINKING: return 1;
        default: return 0;
    }
}

double system_now_sec() {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

long long parse_utc_iso_epoch(const std::string& ts) {
    if (ts.size() < 19) return 0;
    auto parse_digits = [&](size_t pos, size_t len, int& out) -> bool {
        if (pos + len > ts.size()) return false;
        int v = 0;
        for (size_t i = 0; i < len; ++i) {
            const unsigned char c = static_cast<unsigned char>(ts[pos + i]);
            if (c < '0' || c > '9') return false;
            v = v * 10 + (c - '0');
        }
        out = v;
        return true;
    };
    if (ts[4] != '-' || ts[7] != '-' || (ts[10] != 'T' && ts[10] != 't' && ts[10] != ' ') ||
        ts[13] != ':' || ts[16] != ':') {
        return 0;
    }
    int year = 0, mon = 0, day = 0, hour = 0, min = 0, sec = 0;
    if (!parse_digits(0, 4, year) || !parse_digits(5, 2, mon) || !parse_digits(8, 2, day) ||
        !parse_digits(11, 2, hour) || !parse_digits(14, 2, min) || !parse_digits(17, 2, sec)) {
        return 0;
    }
    if (year < 1970 || mon < 1 || mon > 12 || day < 1 || day > 31 ||
        hour < 0 || hour > 23 || min < 0 || min > 59 || sec < 0 || sec > 60) {
        return 0;
    }
    std::tm tm{};
    tm.tm_year = year - 1900;
    tm.tm_mon = mon - 1;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = min;
    tm.tm_sec = sec;
    const time_t base = utc_timegm(&tm);
    if (base <= 0) return 0;

    size_t pos = 19;
    if (pos < ts.size() && (ts[pos] == '.' || ts[pos] == ',')) {
        ++pos;
        while (pos < ts.size() && std::isdigit(static_cast<unsigned char>(ts[pos]))) ++pos;
    }
    int tz_offset_sec = 0;
    if (pos < ts.size() && (ts[pos] == '+' || ts[pos] == '-')) {
        const int sign = ts[pos] == '+' ? 1 : -1;
        ++pos;
        int tz_h = 0, tz_m = 0;
        if (parse_digits(pos, 2, tz_h)) {
            pos += 2;
            if (pos < ts.size() && ts[pos] == ':') ++pos;
            if (pos + 2 <= ts.size()) parse_digits(pos, 2, tz_m);
            tz_offset_sec = sign * (tz_h * 3600 + tz_m * 60);
        }
    }
    return static_cast<long long>(base - tz_offset_sec);
}

constexpr std::array<EnvKind, 6> kAllEnvs{
    EnvKind::ANTIGRAVITY_APP,
    EnvKind::ANTIGRAVITY_CLI,
    EnvKind::CODEX_APP,
    EnvKind::CODEX_CLI,
    EnvKind::CLAUDE_CLI,
    EnvKind::DEEPSEEK_HARNESS
};

size_t env_index(EnvKind env) {
    switch (env) {
        case EnvKind::ANTIGRAVITY_APP: return 0;
        case EnvKind::ANTIGRAVITY_CLI: return 1;
        case EnvKind::CODEX_APP: return 2;
        case EnvKind::CODEX_CLI: return 3;
        case EnvKind::CLAUDE_CLI: return 4;
        case EnvKind::DEEPSEEK_HARNESS: return 5;
    }
    return 0;
}

std::string first_string_field(const nlohmann::json& obj, std::initializer_list<const char*> keys) {
    if (!obj.is_object()) return "";
    for (const char* key : keys) {
        if (auto it = obj.find(key); it != obj.end() && it->is_string()) {
            return it->get<std::string>();
        }
    }
    return "";
}

std::optional<double> first_number_field(const nlohmann::json& obj, std::initializer_list<const char*> keys) {
    if (!obj.is_object()) return std::nullopt;
    for (const char* key : keys) {
        if (auto it = obj.find(key); it != obj.end() && it->is_number()) {
            const double val = it->get<double>();
            if (std::isfinite(val)) return val;
        }
    }
    return std::nullopt;
}

std::vector<std::string> build_model_keywords(const std::string& raw_model) {
    std::vector<std::string> keywords;
    auto push_unique = [&](const std::string& kw) {
        if (kw.empty()) return;
        if (std::find(keywords.begin(), keywords.end(), kw) == keywords.end()) {
            keywords.push_back(kw);
        }
    };

    if (raw_model.empty()) {
        push_unique("hydrogen");
        push_unique("gemini");
    } else {
        const auto family = get_character_info(character_for_model(raw_model, EnvKind::ANTIGRAVITY_APP)).family;
        switch (family) {
            case ModelFamily::Gemini: push_unique("gemini"); break;
            case ModelFamily::Claude: push_unique("claude"); break;
            case ModelFamily::Gpt: push_unique("gpt"); break;
            case ModelFamily::DeepSeek: push_unique("deepseek"); break;
        }
    }

    const auto lower_model = lower_ascii(raw_model);
    std::string token;
    auto flush_token = [&]() {
        if (token.size() >= 3 &&
            token != "high" && token != "low" && token != "xhigh" &&
            token != "medium" && token != "max" && token != "model" && token != "models") {
            push_unique(token);
        }
        token.clear();
    };
    for (unsigned char c : lower_model) {
        if (std::isalnum(c)) token.push_back(static_cast<char>(c));
        else flush_token();
    }
    flush_token();
    return keywords;
}

const nlohmann::json* pick_antigravity_group(const nlohmann::json& groups,
                                             const std::string& raw_model) {
    if (!groups.is_array() || groups.empty()) return nullptr;
    const auto keywords = build_model_keywords(raw_model);
    const nlohmann::json* best = nullptr;
    int best_score = -1;

    for (const auto& group : groups) {
        if (!group.is_object() || !group.contains("buckets") || !group["buckets"].is_array() ||
            group["buckets"].empty()) {
            continue;
        }
        const auto name = lower_ascii(first_string_field(group, {"name", "displayName", "display_name"}));
        const auto desc = lower_ascii(first_string_field(group, {"description", "subtitle"}));
        std::string ids;
        for (const auto& b : group["buckets"]) {
            if (b.is_object()) {
                ids += " " + lower_ascii(first_string_field(b, {"id", "bucketId", "bucket_id"}));
                ids += " " + lower_ascii(first_string_field(b, {"displayName", "display_name", "name"}));
            }
        }

        int score = 0;
        for (const auto& kw : keywords) {
            if (desc.find(kw) != std::string::npos) score += 25;
            if (name.find(kw) != std::string::npos || ids.find(kw) != std::string::npos) score += 10;
        }
        if (!best || score > best_score) {
            best = &group;
            best_score = score;
        }
    }
    return best;
}

nlohmann::json normalize_antigravity_limits(const nlohmann::json& groups,
                                            const std::string& raw_model,
                                            double updated_at) {
    nlohmann::json result = {{"source", "antigravity"}, {"updated_at", updated_at}};
    const auto* group = pick_antigravity_group(groups, raw_model);
    if (!group) return result;

    result["group"] = first_string_field(*group, {"name", "displayName", "display_name"});
    const double now_epoch = system_now_sec();

    for (const auto& bucket : (*group)["buckets"]) {
        if (!bucket.is_object()) continue;
        const auto win = lower_ascii(first_string_field(bucket, {"window", "windowType", "window_type"}));
        const auto id = lower_ascii(first_string_field(bucket, {"id", "bucketId", "bucket_id"}));
        const auto bname = lower_ascii(first_string_field(bucket, {"displayName", "display_name", "name"}));
        const std::string hint = id + " " + bname;

        const char* key = nullptr;
        int window_minutes = 0;
        if (win == "5h" || win == "five_hour" || win == "five-hour" || win == "5_hour" ||
            win == "5-hour" || win == "5_hours" || win == "5 hours" || win == "300m" ||
            hint.find("5h") != std::string::npos || hint.find("five hour") != std::string::npos ||
            hint.find("five-hour") != std::string::npos || hint.find("five_hour") != std::string::npos ||
            hint.find("5 hour") != std::string::npos) {
            key = "primary";
            window_minutes = 300;
        } else if (win == "weekly" || win == "7d" || win == "week" || win == "1w" ||
                   win == "7_day" || win == "7-day" || win == "7_days" || win == "7 days" ||
                   win == "10080m" || hint.find("weekly") != std::string::npos ||
                   hint.find("7d") != std::string::npos || hint.find("week") != std::string::npos) {
            key = "secondary";
            window_minutes = 10080;
        }
        if (!key) continue;

        double pct = 0.0;
        bool has_pct = false;
        if (auto frac = first_number_field(bucket, {"remaining_fraction", "remainingFraction"})) {
            pct = std::clamp(*frac * 100.0, 0.0, 100.0);
            has_pct = true;
        } else if (auto rp = first_number_field(bucket, {"remaining_percent", "remainingPercent"})) {
            pct = std::clamp(*rp, 0.0, 100.0);
            has_pct = true;
        }
        if (!has_pct) continue;

        const long long resets_at = parse_utc_iso_epoch(first_string_field(bucket, {"reset_time", "resetTime"}));
        const bool expired = (resets_at > 0 && now_epoch >= static_cast<double>(resets_at));
        result[key] = {
            {"remaining_percent", expired ? nlohmann::json(nullptr) : nlohmann::json(pct)},
            {"window_minutes", window_minutes},
            {"resets_at", resets_at}
        };
    }
    return result;
}

} // namespace

ModelWatcher::ModelWatcher(AppConfig config, bool background)
    : config_(std::move(config)),
      background_(background),
      sessions_(std::make_shared<SessionManager>(background_, utf8_path(config_.codex_app_home))),
      cli_sessions_(config_.codex_cli_home == config_.codex_app_home
          ? sessions_
          : std::make_shared<SessionManager>(background_, utf8_path(config_.codex_cli_home))),
      codex_app_(sessions_),
      codex_cli_(cli_sessions_) {
    if (!config_.antigravity_app_home.empty()) agy_app_.set_home_dir(config_.antigravity_app_home);
    if (!config_.antigravity_cli_home.empty()) agy_cli_.set_home_dir(config_.antigravity_cli_home);
    if (!config_.claude_cli_home.empty()) claude_cli_.set_home_dir(config_.claude_cli_home);
    if (!config_.deepseek_harness_home.empty()) deepseek_harness_.set_home_dir(config_.deepseek_harness_home);
    if (config_.manual_character) force_character_=config_.manual_character;
    if (config_.manual_character_antigravity) force_antigravity_character_=config_.manual_character_antigravity;
    if (config_.manual_character_codex) force_codex_character_=config_.manual_character_codex;
    if (config_.manual_character_claude) force_claude_character_=config_.manual_character_claude;
    if (config_.manual_character_deepseek) force_deepseek_character_=config_.manual_character_deepseek;
    poll(true);
}

void ModelWatcher::set_config(const AppConfig& config) {
    const bool codex_app_changed = config.codex_app_home != config_.codex_app_home;
    const bool codex_cli_changed = config.codex_cli_home != config_.codex_cli_home;
    const bool agy_app_changed = config.antigravity_app_home != config_.antigravity_app_home;
    const bool agy_cli_changed = config.antigravity_cli_home != config_.antigravity_cli_home;
    const bool claude_cli_changed = config.claude_cli_home != config_.claude_cli_home;
    const bool deepseek_changed = config.deepseek_harness_home != config_.deepseek_harness_home;
    const bool were_shared = (cli_sessions_ == sessions_);
    config_ = config;
    if (codex_app_changed) {
        sessions_ = std::make_shared<SessionManager>(background_, utf8_path(config_.codex_app_home));
        inventory_.reset();
        codex_app_.set_manager(sessions_);
        prev_env_sessions_[env_index(EnvKind::CODEX_APP)] = {};
    }
    if (codex_cli_changed || codex_app_changed) {
        if (config_.codex_cli_home == config_.codex_app_home) {
            if (cli_sessions_ != sessions_) {
                cli_sessions_ = sessions_;
                cli_inventory_.reset();
                codex_cli_.set_manager(cli_sessions_);
            }
        } else if (codex_cli_changed || !were_shared) {
            if (cli_sessions_ == sessions_) {
                cli_sessions_ = std::make_shared<SessionManager>(background_, utf8_path(config_.codex_cli_home));
                cli_inventory_.reset();
                codex_cli_.set_manager(cli_sessions_);
            } else if (codex_cli_changed) {
                cli_sessions_ = std::make_shared<SessionManager>(background_, utf8_path(config_.codex_cli_home));
                cli_inventory_.reset();
                codex_cli_.set_manager(cli_sessions_);
            }
        }
        if (codex_cli_changed) prev_env_sessions_[env_index(EnvKind::CODEX_CLI)] = {};
    }
    if (agy_app_changed) {
        agy_app_.set_home_dir(config_.antigravity_app_home);
        prev_env_sessions_[env_index(EnvKind::ANTIGRAVITY_APP)] = {};
    }
    if (agy_cli_changed) {
        agy_cli_.set_home_dir(config_.antigravity_cli_home);
        prev_env_sessions_[env_index(EnvKind::ANTIGRAVITY_CLI)] = {};
    }
    if (claude_cli_changed) {
        claude_cli_.set_home_dir(config_.claude_cli_home);
        prev_env_sessions_[env_index(EnvKind::CLAUDE_CLI)] = {};
    }
    if (deepseek_changed) {
        deepseek_harness_.set_home_dir(config_.deepseek_harness_home);
        prev_env_sessions_[env_index(EnvKind::DEEPSEEK_HARNESS)] = {};
    }
    force_character_=config_.manual_character;
    force_antigravity_character_=config_.manual_character_antigravity;
    force_codex_character_=config_.manual_character_codex;
    force_claude_character_=config_.manual_character_claude;
    force_deepseek_character_=config_.manual_character_deepseek;
    poll(true);
}

void ModelWatcher::set_forced_character(const std::optional<std::string>& char_id) {
    set_forced_character_for(active_env_, char_id);
}

void ModelWatcher::set_forced_character_for(EnvKind env, const std::optional<std::string>& char_id) {
    std::optional<std::string> resolved;
    if (char_id && !char_id->empty()) {
        resolved = character_for_model(*char_id, env);
    }
    if (is_antigravity_env(env)) {
        force_antigravity_character_ = resolved;
        config_.manual_character_antigravity = resolved;
    } else if (is_claude_env(env)) {
        force_claude_character_ = resolved;
        config_.manual_character_claude = resolved;
    } else if (is_deepseek_env(env)) {
        force_deepseek_character_ = resolved;
        config_.manual_character_deepseek = resolved;
    } else {
        force_codex_character_ = resolved;
        config_.manual_character_codex = resolved;
    }
    if (same_env_provider(env, active_env_)) {
        force_character_ = std::nullopt;
        config_.manual_character = std::nullopt;
    }
    update_character(true);
    if (secondary_env_) {
        const EnvKind sec = *secondary_env_;
        secondary_character_ = get_character_for(sec);
        secondary_display_name_ = get_display_name_for(sec);
    }
}

std::optional<std::string> ModelWatcher::get_forced_character_for(EnvKind env) const {
    if (is_antigravity_env(env) && force_antigravity_character_) return force_antigravity_character_;
    if (is_codex_env(env) && force_codex_character_) return force_codex_character_;
    if (is_claude_env(env) && force_claude_character_) return force_claude_character_;
    if (is_deepseek_env(env) && force_deepseek_character_) return force_deepseek_character_;
    if (env == active_env_ && force_character_) return force_character_;
    return std::nullopt;
}

void ModelWatcher::set_forced_activity(const std::optional<PetState>& activity) {
    force_activity_ = activity;
    if (activity) {
        current_activity_ = *activity;
        reported_activity_ = *activity;
        if (on_activity_changed_) on_activity_changed_(*activity, "Ручной режим активности");
    } else {
        poll(true);
    }
}

EnvironmentContext ModelWatcher::gather_system_context(const AppConfig& cfg, const HyprlandIPC& hypr) {
    EnvironmentContext ctx;
    const pid_t self_pid = current_process_id();
    ctx.processes = detect_processes_fast(self_pid);

    if (!hypr.available()) {
        if (cfg.target == BindingTarget::BOUND_WINDOW && !cfg.window.empty()) {
            ctx.bound_window_env = cfg.window.target_env.has_value()
                ? cfg.window.target_env
                : infer_env_from_class(cfg.window.wm_class, cfg.window.title_hint);
            ctx.bound_window_workspace = cfg.window.workspace_path;
            ctx.bound_window_alive = is_window_class_running(cfg.window.wm_class);
        }
        return ctx;
    }

    if (auto active = hypr.get_active_window()) {
        ctx.focused_env = resolve_window_env(cfg, *active, std::nullopt, self_pid);
        ctx.focused_workspace = infer_workspace_from_window(*active, ctx.focused_env, self_pid);
        if (ctx.focused_env == EnvKind::ANTIGRAVITY_APP && !active->title.empty()) {
            ctx.antigravity_window_title = active->title;
        }
    }

    if (cfg.target == BindingTarget::BOUND_WINDOW && !cfg.window.empty()) {
        if (auto bound = hypr.find_window(cfg.window)) {
            ctx.bound_window_alive = true;
            ctx.bound_monitor_id = bound->monitor_id;
            ctx.bound_window_env = resolve_window_env(cfg, *bound, cfg.window.target_env, self_pid);
            ctx.bound_window_workspace = !cfg.window.workspace_path.empty()
                ? cfg.window.workspace_path
                : infer_workspace_from_window(*bound, ctx.bound_window_env, self_pid);
            if (ctx.bound_window_env == EnvKind::ANTIGRAVITY_APP && !bound->title.empty()) {
                ctx.antigravity_window_title = bound->title;
            }
        } else {
            ctx.bound_window_alive = false;
            ctx.bound_window_env = cfg.window.target_env;
            ctx.bound_window_workspace = cfg.window.workspace_path;
        }
    }

    if (ctx.antigravity_window_title.empty() && ctx.processes.antigravity_app) {
        for (const auto& w : hypr.list_windows()) {
            if (w.title.empty()) continue;
            if (resolve_window_env(cfg, w, std::nullopt, self_pid) == EnvKind::ANTIGRAVITY_APP) {
                ctx.antigravity_window_title = w.title;
                break;
            }
        }
    }

    return ctx;
}

std::string ModelWatcher::workspace_hint_for(EnvKind env) const {
    if (config_.target == BindingTarget::BOUND_WINDOW) {
        if (!config_.window.workspace_path.empty()) return config_.window.workspace_path;
        if (!env_context_.bound_window_workspace.empty()) return env_context_.bound_window_workspace;
    }
    if (env_context_.focused_env == env && !env_context_.focused_workspace.empty()) {
        return env_context_.focused_workspace;
    }
    return "";
}

PetState ModelWatcher::activity_for(EnvKind env) const {
    switch (env) {
        case EnvKind::ANTIGRAVITY_APP: return agy_app_.activity();
        case EnvKind::ANTIGRAVITY_CLI: return agy_cli_.activity();
        case EnvKind::CODEX_APP: return codex_app_.activity();
        case EnvKind::CODEX_CLI: return codex_cli_.activity();
        case EnvKind::CLAUDE_CLI: return claude_cli_.activity();
        case EnvKind::DEEPSEEK_HARNESS: return deepseek_harness_.activity();
    }
    return PetState::IDLE;
}

PetState ModelWatcher::display_activity_for(EnvKind env) const {
    switch (env) {
        case EnvKind::ANTIGRAVITY_APP: return agy_app_.display_activity();
        case EnvKind::ANTIGRAVITY_CLI: return agy_cli_.display_activity();
        case EnvKind::CODEX_APP: return codex_app_.display_activity();
        case EnvKind::CODEX_CLI: return codex_cli_.display_activity();
        case EnvKind::CLAUDE_CLI: return claude_cli_.display_activity();
        case EnvKind::DEEPSEEK_HARNESS: return deepseek_harness_.display_activity();
    }
    return PetState::IDLE;
}

double ModelWatcher::last_event_time_for(EnvKind env) const {
    switch (env) {
        case EnvKind::ANTIGRAVITY_APP: return agy_app_.last_event_time();
        case EnvKind::ANTIGRAVITY_CLI: return agy_cli_.last_event_time();
        case EnvKind::CODEX_APP: return codex_app_.last_event_time();
        case EnvKind::CODEX_CLI: return codex_cli_.last_event_time();
        case EnvKind::CLAUDE_CLI: return claude_cli_.last_event_time();
        case EnvKind::DEEPSEEK_HARNESS: return deepseek_harness_.last_event_time();
    }
    return 0.0;
}

bool ModelWatcher::turn_active_for(EnvKind env) const {
    switch (env) {
        case EnvKind::ANTIGRAVITY_APP: return agy_app_.is_turn_active();
        case EnvKind::ANTIGRAVITY_CLI: return agy_cli_.is_turn_active();
        case EnvKind::CODEX_APP: return codex_app_.is_turn_active();
        case EnvKind::CODEX_CLI: return codex_cli_.is_turn_active();
        case EnvKind::CLAUDE_CLI: return claude_cli_.is_turn_active();
        case EnvKind::DEEPSEEK_HARNESS: return deepseek_harness_.is_turn_active();
    }
    return false;
}

bool ModelWatcher::any_enabled_process_running() const {
    for (EnvKind env : kAllEnvs) {
        if (config_.is_env_enabled(env) && env_context_.processes.has_env(env)) return true;
    }
    return false;
}

EnvKind ModelWatcher::resolve_active_env() const {
    switch (config_.target) {
        case BindingTarget::ANTIGRAVITY_APP: return EnvKind::ANTIGRAVITY_APP;
        case BindingTarget::ANTIGRAVITY_CLI: return EnvKind::ANTIGRAVITY_CLI;
        case BindingTarget::CODEX_APP: return EnvKind::CODEX_APP;
        case BindingTarget::CODEX_CLI: return EnvKind::CODEX_CLI;
        case BindingTarget::CLAUDE_CLI: return EnvKind::CLAUDE_CLI;
        case BindingTarget::DEEPSEEK_HARNESS: return EnvKind::DEEPSEEK_HARNESS;
        case BindingTarget::BOUND_WINDOW:
            if (config_.window.target_env) return *config_.window.target_env;
            break;
        case BindingTarget::AUTO:
            break;
    }

    std::vector<EnvKind> candidates;
    for (EnvKind env : kAllEnvs) {
        if (config_.is_env_enabled(env)) candidates.push_back(env);
    }
    if (candidates.empty()) return active_env_;

    const bool any_enabled_running = any_enabled_process_running();
    // Once tracked agents have been running and all of them exit, freeze active_env_
    // instead of hopping across dead sessions / stale timestamps right before auto-close.
    if (had_running_process_ && !any_enabled_running) {
        return config_.is_env_enabled(active_env_) ? active_env_ : candidates.front();
    }

    if (!config_.codex_session_id.empty()) {
        const bool procs_known = env_context_.processes.has_any();
        if (config_.is_env_enabled(EnvKind::CODEX_APP) && codex_app_.thread_id() == config_.codex_session_id &&
            (!procs_known || env_context_.processes.has_env(EnvKind::CODEX_APP)))
            return EnvKind::CODEX_APP;
        if (config_.is_env_enabled(EnvKind::CODEX_CLI) && codex_cli_.thread_id() == config_.codex_session_id &&
            (!procs_known || env_context_.processes.has_env(EnvKind::CODEX_CLI)))
            return EnvKind::CODEX_CLI;
    }

    if (config_.target == BindingTarget::AUTO && env_context_.focused_env &&
        config_.is_env_enabled(*env_context_.focused_env) &&
        (!env_context_.processes.has_any() || env_context_.processes.has_env(*env_context_.focused_env))) {
        return *env_context_.focused_env;
    }
    if (config_.target == BindingTarget::AUTO && !config_.multi_agent_mascots &&
        last_focused_env_ && config_.is_env_enabled(*last_focused_env_) &&
        env_context_.processes.has_env(*last_focused_env_)) {
        return *last_focused_env_;
    }
    if (config_.target == BindingTarget::BOUND_WINDOW && env_context_.bound_window_env &&
        config_.is_env_enabled(*env_context_.bound_window_env)) {
        return *env_context_.bound_window_env;
    }

    // 1. Prefer any environment with an active turn (NOTIFY > PETTED > WORKING > READING > THINKING)
    EnvKind best = active_env_;
    int best_rank = -1;
    bool best_running = false;
    double best_ts = -1.0;

    for (EnvKind env : candidates) {
        const PetState act = display_activity_for(env);
        // The current Codex turn remains selected when its tool/think sprite changes.
        const int rank = is_codex_env(env) ? (turn_active_for(env) ? 3 : 0) : activity_rank(act);
        if (rank <= 0) continue;
        const bool running = env_context_.processes.has_env(env);
        // Never let a non-running environment (e.g. an abandoned rollout stuck in TOOL_CALL)
        // hijack active focus when process state is known.
        if (!running && (use_system_context_ || env_context_.processes.has_any())) continue;
        const double ts = env == EnvKind::CODEX_APP ? codex_app_.session().turn_started_at :
                          env == EnvKind::CODEX_CLI ? codex_cli_.session().turn_started_at : last_event_time_for(env);
        if (rank > best_rank ||
            (rank == best_rank && running && !best_running) ||
            (rank == best_rank && running == best_running && ts > best_ts)) {
            best = env;
            best_rank = rank;
            best_running = running;
            best_ts = ts;
        }
    }
    if (best_rank > 0) return best;

    // 2. If processes are running, keep the last focused AI agent if still running;
    // otherwise pick among running processes by newest session event.
    if (env_context_.processes.has_any()) {
        if (last_focused_env_ && config_.is_env_enabled(*last_focused_env_) &&
            env_context_.processes.has_env(*last_focused_env_)) {
            return *last_focused_env_;
        }
        EnvKind best_proc = active_env_;
        double best_proc_ts = -1.0;
        bool found_proc = false;
        for (EnvKind env : candidates) {
            if (!env_context_.processes.has_env(env)) continue;
            const double ts = last_event_time_for(env);
            if (!found_proc || ts > best_proc_ts || (ts == best_proc_ts && env == active_env_)) {
                best_proc = env;
                best_proc_ts = ts;
                found_proc = true;
            }
        }
        if (found_proc) return best_proc;
    }

    // 3. Fallback: pick whichever enabled environment has the newest session event.
    EnvKind newest_env = config_.is_env_enabled(active_env_) ? active_env_ : candidates.front();
    double newest_ts = last_event_time_for(newest_env);
    for (EnvKind env : candidates) {
        const double ts = last_event_time_for(env);
        if (ts > newest_ts) {
            newest_ts = ts;
            newest_env = env;
        }
    }
    return newest_env;
}

std::vector<EnvKind> ModelWatcher::resolve_secondary_envs() const {
    if (!config_.multi_agent_mascots) return {};
    if (config_.target != BindingTarget::AUTO) return {};

    const bool procs_known = env_context_.processes.has_any() || had_running_process_;
    const auto env_running = [&](EnvKind env) {
        if (procs_known) return env_context_.processes.has_env(env);
        return env_context_.focused_env == env;
    };

    if (!env_running(active_env_) || !config_.is_env_enabled(active_env_)) return {};

    auto score_env = [&](EnvKind env) -> std::pair<int, double> {
        const int rank = is_codex_env(env) ? (turn_active_for(env) ? 3 : 0) : activity_rank(display_activity_for(env));
        double ts = last_event_time_for(env);
        if (rank > 0) {
            if (env == EnvKind::CODEX_APP) ts = codex_app_.session().turn_started_at;
            else if (env == EnvKind::CODEX_CLI) ts = codex_cli_.session().turn_started_at;
        }
        return {rank, ts};
    };

    // Keep at most one best running environment per distinct non-active provider.
    std::vector<EnvKind> chosen;
    for (EnvKind env : kAllEnvs) {
        if (same_env_provider(env, active_env_)) continue;
        if (!config_.is_env_enabled(env) || !env_running(env)) continue;
        auto it = std::find_if(chosen.begin(), chosen.end(), [&](EnvKind existing) {
            return same_env_provider(existing, env);
        });
        if (it == chosen.end()) {
            chosen.push_back(env);
        } else if (score_env(env) > score_env(*it)) {
            *it = env;
        }
    }
    std::stable_sort(chosen.begin(), chosen.end(), [&](EnvKind a, EnvKind b) {
        return score_env(a) > score_env(b);
    });
    return chosen;
}

std::optional<EnvKind> ModelWatcher::resolve_secondary_env() const {
    const auto secs = resolve_secondary_envs();
    if (secs.empty()) return std::nullopt;
    return secs.front();
}

std::tuple<std::string, std::string, std::string>
ModelWatcher::classify_character(const std::string& model, EnvKind env) const {
    if (const auto forced = get_forced_character_for(env)) {
        const auto key = character_for_model(*forced, env);
        return {key, character_display_name(key), env_kind_label(env)};
    }
    const auto registered = models_.resolve(model, env);
    return {registered.character, registered.display_name, env_kind_label(env)};
}

void ModelWatcher::update_character(bool force_notify) {
    const auto forced = get_forced_character_for(active_env_);
    const auto target_key_input = forced.value_or(current_raw_model_);
    auto [key, name, announcement] = classify_character(target_key_input, active_env_);
    const bool changed = current_character_ != key;
    current_character_ = key;
    if ((force_notify || changed) && on_model_changed_) {
        on_model_changed_(key, name, announcement);
    }
}

void ModelWatcher::poll(bool force_notify) {
    if (use_system_context_) {
        env_context_ = gather_system_context(config_, hyprland_);
    }

    const bool any_enabled_running = any_enabled_process_running();
    if (any_enabled_running) {
        had_running_process_ = true;
    }
    const bool all_agents_exited = had_running_process_ && !any_enabled_running;

    const bool procs_known = env_context_.processes.has_any() || had_running_process_;
    if (env_context_.focused_env && config_.is_env_enabled(*env_context_.focused_env) &&
        (!procs_known || env_context_.processes.has_env(*env_context_.focused_env))) {
        last_focused_env_ = *env_context_.focused_env;
    } else if (last_focused_env_ &&
               (!config_.is_env_enabled(*last_focused_env_) ||
                !env_context_.processes.has_env(*last_focused_env_))) {
        last_focused_env_.reset();
    }

    const EnvKind prev_env = active_env_;
    const std::string prev_model = current_raw_model_;
    const auto prev_env_sessions = prev_env_sessions_;

    const double now_poll = std::chrono::duration<double>(
        std::chrono::steady_clock::now().time_since_epoch()).count();

    const bool codex_running = env_context_.processes.codex_app || env_context_.processes.codex_cli;
    const bool codex_pinned = (config_.target == BindingTarget::CODEX_APP ||
                               config_.target == BindingTarget::CODEX_CLI ||
                               config_.target == BindingTarget::BOUND_WINDOW);
    const bool codex_active_now = !use_system_context_ || codex_running || codex_pinned;
    if (sessions_) sessions_->set_active(codex_active_now);
    if (cli_sessions_ && cli_sessions_ != sessions_) cli_sessions_->set_active(codex_active_now);

    const bool should_poll_codex = background_ || codex_active_now || force_notify ||
                                   !codex_polled_once_ || now_poll >= next_idle_codex_poll_;
    if (should_poll_codex) {
        codex_polled_once_ = true;
        if (!codex_active_now) next_idle_codex_poll_ = now_poll + 10.0;
        inventory_ = sessions_->poll();
        cli_inventory_ = (cli_sessions_ == sessions_) ? inventory_ : cli_sessions_->poll();
    }
    codex_app_.select(inventory_, workspace_hint_for(EnvKind::CODEX_APP), config_.codex_session_id);
    codex_cli_.select(cli_inventory_, workspace_hint_for(EnvKind::CODEX_CLI), config_.codex_session_id);
    codex_app_.update_runtime(runtime_id_, runtime_status_);
    codex_cli_.update_runtime(runtime_id_, runtime_status_);

    auto poll_env = [&](EnvKind env, bool force_env = false) {
        const size_t idx = env_index(env);
        if (use_system_context_ && !force_notify && !force_env && env_polled_once_[idx] &&
            !env_context_.processes.has_env(env)) {
            if (now_poll < next_idle_env_poll_[idx]) return;
            next_idle_env_poll_[idx] = now_poll + 10.0;
        }
        env_polled_once_[idx] = true;
        const auto ws = workspace_hint_for(env);
        switch (env) {
            case EnvKind::ANTIGRAVITY_APP: agy_app_.poll(ws, env_context_.antigravity_window_title); break;
            case EnvKind::ANTIGRAVITY_CLI: agy_cli_.poll(ws); break;
            case EnvKind::CLAUDE_CLI: claude_cli_.poll(ws); break;
            case EnvKind::DEEPSEEK_HARNESS: deepseek_harness_.poll(ws); break;
            case EnvKind::CODEX_APP:
            case EnvKind::CODEX_CLI: break;
        }
    };

    switch (config_.target) {
        case BindingTarget::ANTIGRAVITY_APP: poll_env(EnvKind::ANTIGRAVITY_APP, true); break;
        case BindingTarget::ANTIGRAVITY_CLI: poll_env(EnvKind::ANTIGRAVITY_CLI, true); break;
        case BindingTarget::CODEX_APP: poll_env(EnvKind::CODEX_APP, true); break;
        case BindingTarget::CODEX_CLI: poll_env(EnvKind::CODEX_CLI, true); break;
        case BindingTarget::CLAUDE_CLI: poll_env(EnvKind::CLAUDE_CLI, true); break;
        case BindingTarget::DEEPSEEK_HARNESS: poll_env(EnvKind::DEEPSEEK_HARNESS, true); break;
        case BindingTarget::BOUND_WINDOW:
            if (config_.window.target_env) {
                poll_env(*config_.window.target_env, true);
            } else if (env_context_.bound_window_env) {
                poll_env(*env_context_.bound_window_env, true);
            } else {
                for (EnvKind env : kAllEnvs) poll_env(env);
            }
            break;
        case BindingTarget::AUTO:
            if (!all_agents_exited) {
                for (EnvKind env : kAllEnvs) {
                    if (config_.is_env_enabled(env)) poll_env(env);
                }
            }
            break;
    }

    active_env_ = resolve_active_env();

    switch (active_env_) {
        case EnvKind::CODEX_APP: current_session_ = codex_app_.session(); break;
        case EnvKind::CODEX_CLI: current_session_ = codex_cli_.session(); break;
        case EnvKind::ANTIGRAVITY_APP: current_session_ = agy_app_.session(); break;
        case EnvKind::ANTIGRAVITY_CLI: current_session_ = agy_cli_.session(); break;
        case EnvKind::CLAUDE_CLI: current_session_ = claude_cli_.session(); break;
        case EnvKind::DEEPSEEK_HARNESS: current_session_ = deepseek_harness_.session(); break;
    }
    current_raw_model_ = current_session_.model;

    PetState activity = config_.is_env_enabled(active_env_) ? activity_for(active_env_) : PetState::IDLE;
    if (force_activity_) activity = *force_activity_;
    current_activity_ = activity;

    // Resolve secondary_envs_ BEFORE invoking any callbacks so listeners (e.g. sync_companion)
    // always observe a consistent (active_env_, secondary_envs_) set and never swap mascot slots.
    secondary_envs_ = resolve_secondary_envs();
    secondary_env_ = secondary_envs_.empty() ? std::nullopt : std::optional<EnvKind>(secondary_envs_.front());
    if (secondary_env_) {
        const EnvKind sec = *secondary_env_;
        secondary_session_ = environment_session(sec);
        secondary_raw_model_ = secondary_session_.model;
        secondary_character_ = get_character_for(sec);
        secondary_display_name_ = get_display_name_for(sec);
        secondary_activity_ = activity_for(sec);
    } else {
        secondary_session_ = {};
        secondary_raw_model_.clear();
        secondary_character_.clear();
        secondary_display_name_.clear();
        secondary_activity_ = PetState::IDLE;
    }

    if (active_env_ != reported_env_) {
        reported_env_ = active_env_;
        if (on_env_changed_) on_env_changed_(active_env_);
    }

    if (force_notify || prev_env != active_env_ || prev_model != current_raw_model_)
        update_character(true);

    const PetState display_act = get_display_activity();
    if (display_act != reported_activity_ || prev_env != active_env_ || force_notify) {
        reported_activity_ = display_act;
        if (on_activity_changed_) {
            on_activity_changed_(display_act, env_kind_label(active_env_) + ": " + state_to_string(display_act));
        }
    }
    const auto& previous = prev_env_sessions[env_index(active_env_)];
    const bool live_completion = current_session_.completion_serial > previous.completion_serial;
    const bool history_completion = is_codex_env(active_env_) &&
        previous.last_event == "thread_history.thread_turns" &&
        current_session_.last_event == "thread_history.thread_turns" &&
        previous.turn_id == current_session_.turn_id && task_is_active(previous.state);
    if (!force_notify && !force_activity_ && on_completed_ && config_.is_env_enabled(active_env_) &&
        !previous.id.empty() && previous.id == current_session_.id &&
        current_session_.state == TaskState::COMPLETED && (live_completion || history_completion)) on_completed_();

    for (EnvKind sec : secondary_envs_) {
        const auto sec_session = environment_session(sec);
        const auto& prev_sec = prev_env_sessions[env_index(sec)];
        const bool sec_live_completion = sec_session.completion_serial > prev_sec.completion_serial;
        const bool sec_history_completion = is_codex_env(sec) &&
            prev_sec.last_event == "thread_history.thread_turns" &&
            sec_session.last_event == "thread_history.thread_turns" &&
            prev_sec.turn_id == sec_session.turn_id &&
            task_is_active(prev_sec.state);
        if (!force_notify && config_.is_env_enabled(sec) &&
            !prev_sec.id.empty() && prev_sec.id == sec_session.id &&
            sec_session.state == TaskState::COMPLETED && (sec_live_completion || sec_history_completion)) {
            if (on_secondary_completed_ && secondary_env_ == sec) on_secondary_completed_();
            if (on_companion_completed_) on_companion_completed_(sec);
        }
    }

    for (EnvKind env : kAllEnvs) {
        prev_env_sessions_[env_index(env)] = environment_session(env);
    }
}

PetState ModelWatcher::get_display_activity() const {
    if (force_activity_) return *force_activity_;
    return config_.is_env_enabled(active_env_) ? display_activity_for(active_env_) : PetState::IDLE;
}

PetState ModelWatcher::get_activity_for(EnvKind env) const {
    if (env == active_env_ && force_activity_) return *force_activity_;
    return config_.is_env_enabled(env) ? activity_for(env) : PetState::IDLE;
}

PetState ModelWatcher::get_display_activity_for(EnvKind env) const {
    if (env == active_env_ && force_activity_) return *force_activity_;
    return config_.is_env_enabled(env) ? display_activity_for(env) : PetState::IDLE;
}

std::string ModelWatcher::get_character_for(EnvKind env) const {
    if (const auto forced = get_forced_character_for(env)) {
        return character_for_model(*forced, env);
    }
    if (env == active_env_) return current_character_;
    return models_.resolve(environment_session(env).model, env).character;
}

std::string ModelWatcher::get_display_name_for(EnvKind env) const {
    if (const auto forced = get_forced_character_for(env)) {
        return character_display_name(character_for_model(*forced, env));
    }
    if (env == active_env_) {
        return models_.resolve(current_raw_model_, active_env_).display_name;
    }
    return models_.resolve(environment_session(env).model, env).display_name;
}

PetState ModelWatcher::get_secondary_display_activity() const {
    if (!secondary_env_) return PetState::IDLE;
    return display_activity_for(*secondary_env_);
}

bool ModelWatcher::connection_error(EnvKind env) const {
    if (!is_codex_env(env)) return false;
    const auto& session=codex_session(env);
    if (session.has_rollout || (!session.id.empty() && session.state!=TaskState::UNKNOWN)) return false;
    const auto& inv = (env == EnvKind::CODEX_CLI) ? cli_inventory_ : inventory_;
    return (inv && !inv->errors.empty()) ||
           transport_status_=="connection_failed" || transport_status_=="connection_lost_or_timed_out";
}

SessionInfo ModelWatcher::environment_session(EnvKind env) const {
    switch (env) {
        case EnvKind::CODEX_APP:
        case EnvKind::CODEX_CLI: return codex_session(env);
        case EnvKind::ANTIGRAVITY_APP: return agy_app_.session();
        case EnvKind::ANTIGRAVITY_CLI: return agy_cli_.session();
        case EnvKind::CLAUDE_CLI: return claude_cli_.session();
        case EnvKind::DEEPSEEK_HARNESS: return deepseek_harness_.session();
    }
    return {};
}

std::string ModelWatcher::get_session_path_for(EnvKind env) const {
    switch (env) {
        case EnvKind::ANTIGRAVITY_APP: return agy_app_.session_path();
        case EnvKind::ANTIGRAVITY_CLI: return agy_cli_.session_path();
        case EnvKind::CODEX_APP: return codex_app_.session_path();
        case EnvKind::CODEX_CLI: return codex_cli_.session_path();
        case EnvKind::CLAUDE_CLI: return claude_cli_.session_path();
        case EnvKind::DEEPSEEK_HARNESS: return deepseek_harness_.session_path();
    }
    return "";
}

std::string ModelWatcher::get_source_dir(EnvKind env) const {
    switch (env) {
        case EnvKind::ANTIGRAVITY_APP: return agy_app_.home_dir();
        case EnvKind::ANTIGRAVITY_CLI: return agy_cli_.home_dir();
        case EnvKind::CODEX_APP: return path_text(sessions_->codex_home());
        case EnvKind::CODEX_CLI: return path_text(cli_sessions_->codex_home());
        case EnvKind::CLAUDE_CLI: return claude_cli_.home_dir();
        case EnvKind::DEEPSEEK_HARNESS: return deepseek_harness_.home_dir();
    }
    return "";
}

std::string ModelWatcher::get_session_path() const {
    return get_session_path_for(active_env_);
}

std::string ModelWatcher::get_codex_thread_id() const {
    auto local_app_thread = [&]() -> std::string {
        const auto& s = codex_app_.session();
        if (s.mode == "chat" || s.mode == "work") return {};
        return s.id;
    };
    auto local_cli_thread = [&]() -> std::string {
        const auto& s = codex_cli_.session();
        if (s.id.starts_with("codex-cli:")) return {};
        return s.id;
    };
    if (active_env_ == EnvKind::CODEX_APP) return local_app_thread();
    if (active_env_ == EnvKind::CODEX_CLI) return local_cli_thread();
    for (EnvKind sec : secondary_envs_) {
        if (sec == EnvKind::CODEX_APP) {
            if (auto id = local_app_thread(); !id.empty()) return id;
        }
        if (sec == EnvKind::CODEX_CLI) {
            if (auto id = local_cli_thread(); !id.empty()) return id;
        }
    }
    if (auto id = local_app_thread(); !id.empty()) return id;
    return local_cli_thread();
}

bool ModelWatcher::select_session(std::string_view id) {
    if (id.empty() || id == "auto") {
        config_.codex_session_id.clear();
    } else {
        const auto available_in = [&](const std::shared_ptr<const SessionInventory>& inv, CodexSessionFilter filter) {
            if (!inv) return false;
            return std::any_of(inv->sessions.begin(), inv->sessions.end(), [&](const SessionInfo& session) {
                const bool ok_filter = matches_codex_filter(session, filter);
                const bool ok_env = (filter == CodexSessionFilter::APP_ONLY)
                    ? config_.is_env_enabled(EnvKind::CODEX_APP)
                    : config_.is_env_enabled(EnvKind::CODEX_CLI);
                return ok_filter && ok_env && session.id == id && !session.archived && !session.helper;
            });
        };
        if (!available_in(inventory_, CodexSessionFilter::APP_ONLY) &&
            !available_in(cli_inventory_, CodexSessionFilter::CLI_ONLY)) {
            return false;
        }
        config_.codex_session_id = id;
    }
    poll(true);
    return true;
}

nlohmann::json ModelWatcher::diagnostics() const {
    auto active = session_diagnostics(current_session_);
    const auto active_model = models_.resolve(current_session_.model, active_env_);
    active["display_name"] = active_model.display_name;
    active["character"] = current_character_;
    const bool split_codex = cli_inventory_ && cli_inventory_ != inventory_;
    auto sources = inventory_ ? inventory_->sources : nlohmann::json::array();
    auto errors = inventory_ ? inventory_->errors : nlohmann::json::array();
    if (split_codex) {
        for (auto src : cli_inventory_->sources) {
            if (src.is_object()) src["scope"] = "codex-cli";
            sources.push_back(std::move(src));
        }
        for (const auto& err : cli_inventory_->errors) errors.push_back(err);
    }
    if (!models_.error().empty()) errors.push_back(models_.error());
    if (!transport_path_.empty()) sources.push_back({{"type", "app_server"}, {"path", transport_path_},
                                                   {"status", transport_status_}});
    auto list = nlohmann::json::array();
    auto push_session = [&](const SessionInfo& session) {
        auto item = session_diagnostics(session);
        const auto env = session.source == SessionSource::CODEX_CLI ? EnvKind::CODEX_CLI : EnvKind::CODEX_APP;
        item["display_name"] = models_.resolve(session.model, env).display_name;
        item["selectable"] = !session.archived && !session.helper && session.source != SessionSource::UNKNOWN &&
                             config_.is_env_enabled(env);
        if (session.id == current_session_.id) item.update(active);
        list.push_back(std::move(item));
    };
    if (inventory_) {
        for (const auto& session : inventory_->sessions) {
            if (split_codex && !matches_codex_filter(session, CodexSessionFilter::APP_ONLY)) continue;
            push_session(session);
        }
    }
    if (split_codex) {
        for (const auto& session : cli_inventory_->sessions) {
            if (!matches_codex_filter(session, CodexSessionFilter::CLI_ONLY)) continue;
            push_session(session);
        }
    }
    for (const auto& session : {agy_app_.session(), agy_cli_.session(), claude_cli_.session(), deepseek_harness_.session()}) {
        if (session.id.empty() && !session.has_rollout) continue;
        sources.push_back({{"type", source_name(session.source)}, {"path", path_text(session.path)}});
        list.push_back(session_diagnostics(session));
    }
    nlohmann::json diag = {{"active", std::move(active)}, {"sessions", std::move(list)},
                           {"sources", std::move(sources)}, {"errors", std::move(errors)},
                           {"pinned_session", config_.codex_session_id}};
    if (inventory_ && !inventory_->desktop_mode.empty()) diag["desktop_mode"] = inventory_->desktop_mode;
#ifdef __APPLE__
    {
        const auto perms = macos_permissions_diagnostics();
        diag["macos"] = {
            {"version", perms.macos_version},
            {"architecture", perms.architecture},
            {"running_from_app_bundle", perms.running_from_app_bundle},
            {"sm_app_service_available", perms.sm_app_service_available},
            {"accessibility_trusted", perms.accessibility_trusted},
            {"screen_recording_granted", perms.screen_recording_granted},
            {"window_titles_available", perms.screen_recording_granted},
            {"note", perms.screen_recording_granted
                ? "Полный трекинг окон, процессов и логов активен."
                : "Трекинг процессов, активного приложения и логов работает без Screen Recording; разрешение Screen Recording требуется только для чтения заголовков окон других приложений."}
        };
    }
#endif
    return diag;
}

void ModelWatcher::update_codex_runtime(std::string id, std::optional<RuntimeStatus> status) {
    runtime_id_ = std::move(id);
    runtime_status_ = status;
}

void ModelWatcher::set_codex_transport(std::string path, std::string status) {
    transport_path_ = std::move(path);
    transport_status_ = std::move(status);
}

nlohmann::json ModelWatcher::get_rate_limits_for(EnvKind env) const {
    if (is_claude_env(env)) {
        return claude_cli_.get_rate_limits();
    }
    if (is_deepseek_env(env)) {
        // DeepSeek limits tracking is temporarily disabled for the initial public release.
        return {{"source", "deepseek"}, {"status", "disabled"}};
    }
    if (is_antigravity_env(env)) {
        const auto model = env == active_env_ ? current_raw_model_ : environment_session(env).model;
        auto limits = normalize_antigravity_limits(agy_usage_groups_, model, agy_limits_updated_at_);
        if (!agy_usage_status_.empty()) limits["usage_status"] = agy_usage_status_;
        return limits;
    }

    if (env == EnvKind::CODEX_APP) {
        auto l = codex_app_.get_rate_limits();
        if (l.contains("primary") || l.contains("secondary")) return l;
    }
    auto cli_l = codex_cli_.get_rate_limits();
    if (cli_l.contains("primary") || cli_l.contains("secondary")) return cli_l;
    return codex_app_.get_rate_limits();
}

nlohmann::json ModelWatcher::get_rate_limits() const {
    return get_rate_limits_for(active_env_);
}

void ModelWatcher::update_account_limits(const nlohmann::json& limits) {
    codex_app_.update_account_limits(limits);
    codex_cli_.update_account_limits(limits);
}

void ModelWatcher::update_antigravity_limits(const nlohmann::json& usage_data) {
    if (!usage_data.is_object()) return;
    if (usage_data.contains("groups") && usage_data["groups"].is_array()) {
        agy_usage_groups_ = usage_data["groups"];
        agy_limits_updated_at_ = system_now_sec();
        agy_usage_status_ = "available";
    } else if (const auto status = usage_data.find("usage_status"); status != usage_data.end() && status->is_string()) {
        agy_usage_status_ = status->get<std::string>();
        agy_usage_groups_.clear();
        agy_limits_updated_at_ = 0.0;
    }
}

} // namespace aigirl

// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "binding.hpp"
#include "platform.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#ifndef _WIN32
#include <sys/stat.h>
#endif

namespace aigirl {
namespace {

std::string lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

nlohmann::json appearance_json(const AppearanceConfig& a) {
    return {{"mode", a.mode == ThemeMode::Fixed ? "fixed" : a.mode == ThemeMode::Neutral ? "neutral" : "auto"},
            {"fixed_character", a.fixed_character}, {"hotkey", a.hotkey}, {"mascot_scale", a.mascot_scale},
            {"mascot_opacity", a.mascot_opacity}, {"panel_opacity", a.panel_opacity}, {"glow", a.glow},
            {"particles", a.particles}, {"speed", a.speed}, {"show_model", a.show_model},
            {"show_state", a.show_state}, {"animate", a.animate}, {"dim", a.dim}, {"blur", a.blur},
            {"power_save", a.power_save}};
}

AppearanceConfig parse_appearance(const nlohmann::json& j) {
    AppearanceConfig a;
    if (!j.is_object()) return a;
    const auto text=[&](const char* key,const std::string& fallback) {
        const auto it=j.find(key);
        return it!=j.end() && it->is_string() ? it->get<std::string>() : fallback;
    };
    const auto number=[&](const char* key,double& factor,double lo,double hi) {
        const auto it=j.find(key);
        if (it!=j.end() && it->is_number()) factor=std::clamp(it->get<double>(),lo,hi);
    };
    const auto boolean=[&](const char* key,bool& out) {
        const auto it=j.find(key);
        if (it!=j.end() && it->is_boolean()) out=it->get<bool>();
    };
    const auto mode=text("mode","auto");
    if (mode=="fixed") a.mode=ThemeMode::Fixed;
    if (mode=="neutral") a.mode=ThemeMode::Neutral;
    a.fixed_character=text("fixed_character",a.fixed_character);
    a.hotkey=text("hotkey",a.hotkey);
    number("mascot_scale",a.mascot_scale,.55,1.65);
    number("mascot_opacity",a.mascot_opacity,.25,1.);
    number("panel_opacity",a.panel_opacity,.94,1.);
    number("glow",a.glow,0,1.8);
    number("particles",a.particles,0,1);
    number("speed",a.speed,.5,2.);
    boolean("show_model",a.show_model);
    boolean("show_state",a.show_state);
    boolean("animate",a.animate);
    boolean("dim",a.dim);
    boolean("blur",a.blur);
    boolean("power_save",a.power_save);
    return a;
}

} // namespace

std::string env_kind_to_string(EnvKind env) {
    switch (env) {
        case EnvKind::ANTIGRAVITY_APP: return "antigravity-app";
        case EnvKind::ANTIGRAVITY_CLI: return "antigravity-cli";
        case EnvKind::CODEX_APP: return "codex-app";
        case EnvKind::CODEX_CLI: return "codex-cli";
        case EnvKind::CLAUDE_CLI: return "claude-cli";
        case EnvKind::DEEPSEEK_HARNESS: return "deepseek-harness";
    }
    return "antigravity-app";
}

std::string env_kind_label(EnvKind env) {
    switch (env) {
        case EnvKind::ANTIGRAVITY_APP: return "Antigravity App";
        case EnvKind::ANTIGRAVITY_CLI: return "Antigravity CLI";
        case EnvKind::CODEX_APP: return "Codex App";
        case EnvKind::CODEX_CLI: return "Codex CLI";
        case EnvKind::CLAUDE_CLI: return "Claude Code CLI";
        case EnvKind::DEEPSEEK_HARNESS: return "DeepSeek Harness";
    }
    return "Antigravity App";
}

std::optional<EnvKind> string_to_env_kind(std::string_view s) {
    auto v = lower_ascii(std::string(s));
    if (v == "antigravity-app" || v == "antigravity_app" || v == "antigravity-ide" || v == "agy-app" || v == "agy-ide")
        return EnvKind::ANTIGRAVITY_APP;
    if (v == "antigravity-cli" || v == "antigravity_cli" || v == "agy-cli" || v == "agy")
        return EnvKind::ANTIGRAVITY_CLI;
    if (v == "codex-app" || v == "codex_app" || v == "codex-desktop" || v == "codex-ide" || v == "chatgpt")
        return EnvKind::CODEX_APP;
    if (v == "codex-cli" || v == "codex_cli" || v == "codex")
        return EnvKind::CODEX_CLI;
    if (v == "claude-cli" || v == "claude_cli" || v == "claude-code" || v == "claude_code" || v == "claude")
        return EnvKind::CLAUDE_CLI;
    if (v == "deepseek-harness" || v == "deepseek_harness" || v == "deepseek-cli" ||
        v == "deepseek_cli" || v == "deepseek" || v == "dsh")
        return EnvKind::DEEPSEEK_HARNESS;
    return std::nullopt;
}

std::string binding_target_to_string(BindingTarget target) {
    switch (target) {
        case BindingTarget::AUTO: return "auto";
        case BindingTarget::ANTIGRAVITY_APP: return "antigravity-app";
        case BindingTarget::ANTIGRAVITY_CLI: return "antigravity-cli";
        case BindingTarget::CODEX_APP: return "codex-app";
        case BindingTarget::CODEX_CLI: return "codex-cli";
        case BindingTarget::CLAUDE_CLI: return "claude-cli";
        case BindingTarget::DEEPSEEK_HARNESS: return "deepseek-harness";
        case BindingTarget::BOUND_WINDOW: return "window";
    }
    return "auto";
}

std::string binding_target_label(BindingTarget target) {
    switch (target) {
        case BindingTarget::AUTO: return "Авто (активная среда)";
        case BindingTarget::ANTIGRAVITY_APP: return "Antigravity App";
        case BindingTarget::ANTIGRAVITY_CLI: return "Antigravity CLI";
        case BindingTarget::CODEX_APP: return "Codex App";
        case BindingTarget::CODEX_CLI: return "Codex CLI";
        case BindingTarget::CLAUDE_CLI: return "Claude Code CLI";
        case BindingTarget::DEEPSEEK_HARNESS: return "DeepSeek Harness";
        case BindingTarget::BOUND_WINDOW: return "Привязанное окно IDE";
    }
    return "Авто";
}

std::optional<BindingTarget> string_to_binding_target(std::string_view s) {
    auto v = lower_ascii(std::string(s));
    if (v == "auto") return BindingTarget::AUTO;
    if (v == "window" || v == "ide") return BindingTarget::BOUND_WINDOW;
    if (auto env = string_to_env_kind(v)) {
        switch (*env) {
            case EnvKind::ANTIGRAVITY_APP: return BindingTarget::ANTIGRAVITY_APP;
            case EnvKind::ANTIGRAVITY_CLI: return BindingTarget::ANTIGRAVITY_CLI;
            case EnvKind::CODEX_APP: return BindingTarget::CODEX_APP;
            case EnvKind::CODEX_CLI: return BindingTarget::CODEX_CLI;
            case EnvKind::CLAUDE_CLI: return BindingTarget::CLAUDE_CLI;
            case EnvKind::DEEPSEEK_HARNESS: return BindingTarget::DEEPSEEK_HARNESS;
        }
    }
    return std::nullopt;
}

std::string limits_visibility_to_string(LimitsVisibility vis) {
    switch (vis) {
        case LimitsVisibility::AUTO: return "auto";
        case LimitsVisibility::ALWAYS: return "always";
        case LimitsVisibility::HIDDEN: return "hidden";
    }
    return "auto";
}

LimitsVisibility string_to_limits_visibility(std::string_view s) {
    auto v = lower_ascii(std::string(s));
    if (v == "always") return LimitsVisibility::ALWAYS;
    if (v == "hidden" || v == "off" || v == "hide") return LimitsVisibility::HIDDEN;
    return LimitsVisibility::AUTO;
}

bool is_terminal_class(const std::string& wm_class) {
    auto cls = lower_ascii(wm_class);
    return cls == "kitty" || cls == "net.kovidgoyal.kitty" ||
           cls == "alacritty" || cls == "org.alacritty" ||
           cls == "foot" || cls == "footclient" ||
           cls == "wezterm" || cls == "wezterm-gui" || cls == "org.wezfurlong.wezterm" || cls == "com.github.wez.wezterm" ||
           cls == "com.mitchellh.ghostty" || cls == "ghostty" || cls == "konsole" ||
           cls == "org.kde.konsole" || cls == "gnome-terminal" || cls == "gnome-terminal-server" ||
           cls == "xterm" || cls == "st" || cls == "st-256color" || cls == "urxvt" ||
           cls == "rio" || cls == "com.raphaelamorim.rio" ||
           cls == "xfce4-terminal" || cls == "tilix" || cls == "terminator" ||
           cls == "terminal" || cls == "com.apple.terminal" ||
           cls == "iterm2" || cls == "iterm" || cls == "com.googlecode.iterm2" ||
           cls == "warp" || cls == "dev.warp.warp-stable" ||
           cls == "hyper" || cls == "co.zeit.hyper" ||
           cls == "tabby" || cls == "org.tabby" ||
           cls == "windowsterminal" || cls == "wt" || cls == "openconsole" || cls == "conhost" ||
           cls == "powershell" || cls == "pwsh" || cls == "cmd" || cls == "mintty";
}

std::optional<EnvKind> infer_env_from_class(const std::string& wm_class, const std::string& title) {
    auto cls = lower_ascii(wm_class);
    auto t = lower_ascii(title);

    if (cls.find("antigravity") != std::string::npos || cls == "agy") {
        return EnvKind::ANTIGRAVITY_APP;
    }
    if (cls == "chatgpt" || cls == "codex" || cls.find("openai") != std::string::npos ||
        cls == "com.openai.chat" || cls == "com.openai.codex") {
        return EnvKind::CODEX_APP;
    }
    if (cls.find("deepseek") != std::string::npos || cls == "dsh") {
        return EnvKind::DEEPSEEK_HARNESS;
    }
    if (cls == "code" || cls == "code-oss" || cls == "vscodium" || cls == "cursor" || cls == "windsurf" ||
        cls == "com.microsoft.vscode" || cls == "com.vscodium" ||
        cls == "com.todesktop.230313mzl4w4u92" || cls == "com.exafunction.windsurf") {
        if (t.find("antigravity") != std::string::npos) return EnvKind::ANTIGRAVITY_APP;
        if (t.find("codex") != std::string::npos) return EnvKind::CODEX_APP;
    }
    return std::nullopt;
}

nlohmann::json config_to_json(const AppConfig& cfg) {
    nlohmann::json win = {
        {"address", cfg.window.address},
        {"wm_class", cfg.window.wm_class},
        {"initial_class", cfg.window.initial_class},
        {"title_hint", cfg.window.title_hint},
        {"workspace_path", cfg.window.workspace_path}
    };
    if (cfg.window.target_env) {
        win["target_env"] = env_kind_to_string(*cfg.window.target_env);
    }

    nlohmann::json mappings = nlohmann::json::object();
    for (const auto& [cls, env] : cfg.class_mappings) {
        mappings[cls] = env_kind_to_string(env);
    }

    return {
        {"target", binding_target_to_string(cfg.target)},
        {"appearance", appearance_json(cfg.appearance)},
        {"window", win},
        {"codex_session_id", cfg.codex_session_id},
        {"manual_character", cfg.manual_character.value_or("")},
        {"manual_character_antigravity", cfg.manual_character_antigravity.value_or("")},
        {"manual_character_codex", cfg.manual_character_codex.value_or("")},
        {"manual_character_claude", cfg.manual_character_claude.value_or("")},
        {"manual_character_deepseek", cfg.manual_character_deepseek.value_or("")},
        {"watch_environment", cfg.watch_environment},
        {"track_antigravity_app", cfg.track_antigravity_app},
        {"track_antigravity_cli", cfg.track_antigravity_cli},
        {"track_codex_app", cfg.track_codex_app},
        {"track_codex_cli", cfg.track_codex_cli},
        {"track_claude_cli", cfg.track_claude_cli},
        {"track_deepseek_harness", cfg.track_deepseek_harness},
        {"codex_app_home", cfg.codex_app_home},
        {"codex_cli_home", cfg.codex_cli_home},
        {"antigravity_app_home", cfg.antigravity_app_home},
        {"antigravity_cli_home", cfg.antigravity_cli_home},
        {"claude_cli_home", cfg.claude_cli_home},
        {"deepseek_harness_home", cfg.deepseek_harness_home},
        {"show_welcome_on_start", cfg.show_welcome_on_start},
        {"follow_bound_monitor", cfg.follow_bound_monitor},
        {"limits_visibility", limits_visibility_to_string(cfg.limits_visibility)},
        {"wander_enabled", cfg.wander_enabled},
        {"sound_enabled", cfg.sound_enabled},
        {"layer_overlay", cfg.layer_overlay},
        {"multi_agent_mascots", cfg.multi_agent_mascots},
        {"display_monitor", cfg.display_monitor},
        {"last_seen_version", cfg.last_seen_version},
        {"auto_check_updates", cfg.auto_check_updates},
        {"update_repo", cfg.update_repo},
        {"update_github_token", cfg.update_github_token},
        {"mascot_pos_x", cfg.mascot_pos_x ? nlohmann::json(*cfg.mascot_pos_x) : nlohmann::json(nullptr)},
        {"mascot_pos_y", cfg.mascot_pos_y ? nlohmann::json(*cfg.mascot_pos_y) : nlohmann::json(nullptr)},
        {"class_mappings", mappings}
    };
}

AppConfig config_from_json(const nlohmann::json& j) {
    AppConfig cfg;
    if (!j.is_object()) return cfg;
    const auto str_field = [](const nlohmann::json& obj, const char* key, const std::string& fallback = "") {
        const auto it = obj.find(key);
        return (it != obj.end() && it->is_string()) ? it->get<std::string>() : fallback;
    };
    const auto bool_field = [](const nlohmann::json& obj, const char* key, bool fallback) {
        const auto it = obj.find(key);
        return (it != obj.end() && it->is_boolean()) ? it->get<bool>() : fallback;
    };
    if (const auto it=j.find("appearance"); it!=j.end()) cfg.appearance=parse_appearance(*it);
    if (j.contains("target") && j["target"].is_string()) {
        if (auto t = string_to_binding_target(j["target"].get<std::string>())) {
            cfg.target = *t;
        }
    }
    if (j.contains("window") && j["window"].is_object()) {
        const auto& w = j["window"];
        cfg.window.address = str_field(w, "address");
        cfg.window.wm_class = str_field(w, "wm_class");
        cfg.window.initial_class = str_field(w, "initial_class");
        cfg.window.title_hint = str_field(w, "title_hint");
        cfg.window.workspace_path = str_field(w, "workspace_path");
        if (w.contains("target_env") && w["target_env"].is_string()) {
            cfg.window.target_env = string_to_env_kind(w["target_env"].get<std::string>());
        }
    }
    if (auto pin = j.find("codex_session_id"); pin != j.end() && pin->is_string())
        cfg.codex_session_id = pin->get<std::string>();
    if (const auto key=j.find("manual_character"); key!=j.end() && key->is_string() && !key->get_ref<const std::string&>().empty())
        cfg.manual_character=key->get<std::string>();
    if (const auto key=j.find("manual_character_antigravity"); key!=j.end() && key->is_string() && !key->get_ref<const std::string&>().empty())
        cfg.manual_character_antigravity=key->get<std::string>();
    if (const auto key=j.find("manual_character_codex"); key!=j.end() && key->is_string() && !key->get_ref<const std::string&>().empty())
        cfg.manual_character_codex=key->get<std::string>();
    if (const auto key=j.find("manual_character_claude"); key!=j.end() && key->is_string() && !key->get_ref<const std::string&>().empty())
        cfg.manual_character_claude=key->get<std::string>();
    if (const auto key=j.find("manual_character_deepseek"); key!=j.end() && key->is_string() && !key->get_ref<const std::string&>().empty())
        cfg.manual_character_deepseek=key->get<std::string>();
    cfg.watch_environment = bool_field(j, "watch_environment", true);
    cfg.track_antigravity_app = bool_field(j, "track_antigravity_app", true);
    cfg.track_antigravity_cli = bool_field(j, "track_antigravity_cli", true);
    cfg.track_codex_app = bool_field(j, "track_codex_app", true);
    cfg.track_codex_cli = bool_field(j, "track_codex_cli", true);
    cfg.track_claude_cli = bool_field(j, "track_claude_cli", true);
    cfg.track_deepseek_harness = bool_field(j, "track_deepseek_harness", true);
    cfg.codex_app_home = str_field(j, "codex_app_home");
    cfg.codex_cli_home = str_field(j, "codex_cli_home");
    cfg.antigravity_app_home = str_field(j, "antigravity_app_home");
    cfg.antigravity_cli_home = str_field(j, "antigravity_cli_home");
    cfg.claude_cli_home = str_field(j, "claude_cli_home");
    cfg.deepseek_harness_home = str_field(j, "deepseek_harness_home");
    cfg.show_welcome_on_start = bool_field(j, "show_welcome_on_start", true);
    cfg.follow_bound_monitor = bool_field(j, "follow_bound_monitor", true);
    if (j.contains("limits_visibility") && j["limits_visibility"].is_string()) {
        cfg.limits_visibility = string_to_limits_visibility(j["limits_visibility"].get<std::string>());
    }
    cfg.wander_enabled = bool_field(j, "wander_enabled", true);
    cfg.sound_enabled = bool_field(j, "sound_enabled", true);
    cfg.layer_overlay = bool_field(j, "layer_overlay", true);
    cfg.multi_agent_mascots = bool_field(j, "multi_agent_mascots", false);
    cfg.display_monitor = str_field(j, "display_monitor", "all");
    cfg.last_seen_version = str_field(j, "last_seen_version");
    cfg.auto_check_updates = bool_field(j, "auto_check_updates", true);
    cfg.update_repo = str_field(j, "update_repo", "Pristokov/AIGirl");
    cfg.update_github_token = str_field(j, "update_github_token");
    if (const auto it = j.find("mascot_pos_x"); it != j.end() && it->is_number()) {
        cfg.mascot_pos_x = it->get<double>();
    }
    if (const auto it = j.find("mascot_pos_y"); it != j.end() && it->is_number()) {
        cfg.mascot_pos_y = it->get<double>();
    }

    if (j.contains("class_mappings") && j["class_mappings"].is_object()) {
        for (const auto& [cls, val] : j["class_mappings"].items()) {
            if (val.is_string()) {
                if (auto env = string_to_env_kind(val.get<std::string>())) {
                    cfg.class_mappings[lower_ascii(cls)] = *env;
                }
            }
        }
    }
    return cfg;
}

std::filesystem::path get_config_path() {
    if (const char* custom = std::getenv("AIGIRL_CONFIG_FILE"); custom && *custom) {
        return custom;
    }
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) {
        return std::filesystem::path(xdg) / "aigirl" / "config.json";
    }
#ifdef _WIN32
    if (const char* appdata = std::getenv("APPDATA"); appdata && *appdata) {
        return utf8_to_path(appdata) / "aigirl" / "config.json";
    }
#elif defined(__APPLE__)
    const auto mac_cfg = macos_app_support_dir() / "config.json";
    std::error_code ec;
    if (std::filesystem::exists(mac_cfg, ec)) {
        return mac_cfg;
    }
    const auto legacy_cfg = utf8_to_path(user_home_dir()) / ".config" / "aigirl" / "config.json";
    if (std::filesystem::exists(legacy_cfg, ec)) {
        return legacy_cfg;
    }
    return mac_cfg;
#endif
    const char* home = std::getenv("HOME");
    return std::filesystem::path(home ? home : ".") / ".config" / "aigirl" / "config.json";
}

AppConfig load_config() {
    if (const char* disabled = std::getenv("AIGIRL_NO_CONFIG"); disabled && std::string_view(disabled) == "1") {
        return {};
    }
    const auto path = get_config_path();
    std::ifstream in(path);
    if (!in) return {};
    auto parsed = nlohmann::json::parse(in, nullptr, false);
    return parsed.is_object() ? config_from_json(parsed) : AppConfig{};
}

bool save_config(const AppConfig& cfg) {
    if (const char* disabled = std::getenv("AIGIRL_NO_CONFIG"); disabled && std::string_view(disabled) == "1") {
        return true;
    }
    const auto path = get_config_path();
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    if (ec) return false;
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream out(tmp, std::ios::trunc);
        if (!out) return false;
        out << config_to_json(cfg).dump(2, ' ', false, nlohmann::json::error_handler_t::replace) << '\n';
        out.flush();
        out.close();
        if (!out) {
            std::filesystem::remove(tmp, ec);
            return false;
        }
    }
#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        std::error_code rm_ec;
        std::filesystem::remove(tmp, rm_ec);
        return false;
    }
#else
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::error_code rm_ec;
        std::filesystem::remove(tmp, rm_ec);
        return false;
    }
    if (!cfg.update_github_token.empty()) {
        ::chmod(path.c_str(), 0600);
    }
#endif
    return true;
}

} // namespace aigirl

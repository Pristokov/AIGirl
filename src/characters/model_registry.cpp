// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "characters/model_registry.hpp"
#include "characters/catalog.hpp"
#include "session_state.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>

namespace aigirl {
namespace {

std::string normalized_id(std::string id) {
    std::transform(id.begin(), id.end(), id.begin(), [](unsigned char ch) { return std::tolower(ch); });
    if (id.starts_with("openai/")) id.erase(0, 7);
    return id;
}

std::string resolve_gpt_character_key(const std::string& raw_model) {
    auto key = normalized_id(raw_model);
    if (key.empty()) return {};

    const bool explicit_gpt = key.starts_with("gpt-");
    if (explicit_gpt) key.erase(0, 4);

    auto valid_codex_key = [](const std::string& candidate) {
        return !candidate.empty() && !is_antigravity_character(candidate) &&
               !character_sprite_directory(candidate).empty();
    };

    if (valid_codex_key(key)) return key;

    // Strip GPT Work (-wm) and Chat variant/effort suffixes (e.g. gpt-6.3-astra-wm, gpt-6-2-thinking).
    bool is_pro = false;
    bool is_fast = false;
    bool stripped = true;
    while (stripped) {
        stripped = false;
        for (const std::string_view suffix : {
                "-wm", "-thinking", "-instant", "-extended", "-xhigh", "-high",
                "-medium", "-low", "-minimal", "-max", "-pro", "-mini", "-nano", "-latest"}) {
            if (key.size() > suffix.size() && key.ends_with(suffix)) {
                if (suffix == "-pro") is_pro = true;
                if (suffix == "-mini" || suffix == "-nano") is_fast = true;
                key.erase(key.size() - suffix.size());
                stripped = true;
                break;
            }
        }
    }

    // Convert hyphenated Chat version numbers like "6-2" or "6-2-sol" to "6.2" / "6.2-sol".
    if (key.size() >= 3 && std::isdigit(static_cast<unsigned char>(key[0])) && key[1] == '-' &&
        std::isdigit(static_cast<unsigned char>(key[2])) &&
        (key.size() == 3 || key[3] == '-')) {
        key[1] = '.';
    }

    if (valid_codex_key(key)) return key;

    // Map version-only ChatGPT slugs (e.g. gpt-6-2-thinking -> 6.2 -> 6.2-sol / 6.2-astra).
    if (explicit_gpt) {
        const auto pick_first = [&](std::initializer_list<const char*> candidates) -> std::string {
            for (const char* candidate : candidates) {
                if (valid_codex_key(candidate)) return candidate;
            }
            return {};
        };
        if (key == "6.3") return pick_first({"6.3-astra"});
        if (key == "6.2") return is_pro ? pick_first({"6.2-astra", "6.2-sol"})
                                        : pick_first({"6.2-sol", "6.2-astra"});
        if (key == "6.1") return is_fast ? pick_first({"6.1-terra", "6.1-sol"})
                                         : pick_first({"6.1-sol", "6.1-terra"});
        if (key == "6") return is_pro ? pick_first({"6-astra", "6-sol", "6-luna"})
                                      : (is_fast ? pick_first({"6-luna", "6-sol", "6-astra"})
                                                 : pick_first({"6-sol", "6-astra", "6-luna"}));
        if (key == "5.6") return is_fast ? pick_first({"5.6-luna", "5.6-terra", "5.6-sol"})
                                         : pick_first({"5.6-sol", "5.6-terra", "5.6-luna"});
    }

    return {};
}

} // namespace

ModelRegistry::ModelRegistry(std::filesystem::path path) {
    if (path.empty()) {
        const auto* override_path = std::getenv("AIGIRL_MODELS_FILE");
        path = override_path && *override_path ? utf8_path(override_path)
                                                : get_config_path().parent_path() / "models.json";
    }
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) return;
    std::ifstream input(path);
    auto config = nlohmann::json::parse(input, nullptr, false);
    if (!config.is_object()) {
        error_ = "model_registry_invalid";
        return;
    }
    for (auto item = config.begin(); item != config.end(); ++item) {
        const auto character = item->is_object() ? item->find("character") : item->end();
        const auto display_name = item->is_object() ? item->find("display_name") : item->end();
        if (item.key().empty() || character == item->end() || !character->is_string() ||
            character_sprite_directory(character->get<std::string>()).empty() ||
            (display_name != item->end() && !display_name->is_string())) {
            error_ = "model_registry_entry_invalid";
            continue;
        }
        entries_.insert_or_assign(normalized_id(item.key()), RegisteredModel{
            display_name != item->end() ? display_name->get<std::string>() : item.key(),
            character->get<std::string>()});
    }
}

RegisteredModel ModelRegistry::resolve(const std::string& model, EnvKind environment) const {
    if (const auto it = entries_.find(normalized_id(model)); it != entries_.end()) return it->second;
    if (is_antigravity_env(environment) || is_claude_env(environment) || is_deepseek_env(environment)) {
        const auto key = character_for_model(model, environment);
        return {character_display_name(key), key};
    }

    if (auto key = resolve_gpt_character_key(model); !key.empty()) {
        return {character_display_name(key), key};
    }
    const auto key = character_for_model("", environment);
    return {model.empty() ? character_display_name(key) : model, key};
}

} // namespace aigirl

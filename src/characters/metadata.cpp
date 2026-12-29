// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "characters/metadata.hpp"
#include "characters/catalog.hpp"
#include "platform.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <map>
#include <mutex>
#include <nlohmann/json.hpp>

namespace aigirl {
namespace {

namespace fs = std::filesystem;
using nlohmann::json;

bool is_valid_iso_date(std::string_view s) {
    if (s.size() != 10 || s[4] != '-' || s[7] != '-') return false;
    for (size_t i = 0; i < s.size(); ++i) {
        if (i == 4 || i == 7) continue;
        if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
    }
    const int year = std::stoi(std::string(s.substr(0, 4)));
    const int month = std::stoi(std::string(s.substr(5, 2)));
    const int day = std::stoi(std::string(s.substr(8, 2)));
    return year >= 1900 && year <= 2100 && month >= 1 && month <= 12 && day >= 1 && day <= 31;
}

std::string string_field(const json& obj, const char* key) {
    auto it = obj.find(key);
    if (it != obj.end() && it->is_string()) return it->get<std::string>();
    return {};
}

ModelMetadata fallback_metadata(const std::string& character_key) {
    const auto info = get_character_info(character_key);
    ModelMetadata meta;
    meta.character_key = info.key;
    meta.id = info.key;
    meta.display_name = info.title;
    meta.family = model_family_label(info.family);
    switch (info.family) {
        case ModelFamily::Gemini: meta.developer = "Google DeepMind"; break;
        case ModelFamily::Claude: meta.developer = "Anthropic"; break;
        case ModelFamily::Gpt: meta.developer = "OpenAI"; break;
        case ModelFamily::DeepSeek: meta.developer = "DeepSeek"; break;
    }
    meta.release_date = std::nullopt;
    meta.model_class = "Не указан";
    meta.specialization = "Не указана";
    meta.description = "Описание для данной модели пока не добавлено.";
    return meta;
}

struct MetadataCache {
    std::mutex mutex;
    bool loaded{false};
    std::map<std::string, ModelMetadata> by_key;
    std::map<std::string, ModelMetadata> by_id;

    void ensure_loaded() {
        if (loaded) return;
        loaded = true;
        const auto path = find_models_metadata_path();
        if (path.empty()) return;
        for (auto& entry : load_models_metadata_from_file(path)) {
            if (!entry.character_key.empty()) {
                by_key[entry.character_key] = entry;
            }
            if (!entry.id.empty()) {
                by_id[entry.id] = entry;
            }
        }
    }
};

MetadataCache& cache() {
    static MetadataCache instance;
    return instance;
}

} // namespace

std::filesystem::path find_models_metadata_path() {
    std::error_code ec;
    if (const char* custom = std::getenv("AIGIRL_MODELS_METADATA"); custom && *custom) {
        fs::path p = utf8_to_path(custom);
        if (fs::is_regular_file(p, ec)) return p;
    }

    std::vector<fs::path> roots;
#ifdef __APPLE__
    if (const auto res = macos_bundle_resources_dir(); !res.empty()) {
        roots.push_back(res / "assets");
        roots.push_back(res);
    }
#endif
    const auto self = current_executable_path();
    if (!self.empty()) {
        const auto beside = self.parent_path();
        const auto parent = beside.parent_path();
        roots.push_back(beside / "assets");
        roots.push_back(beside);
        roots.push_back(parent / "assets");
        roots.push_back(parent);
    }
    roots.emplace_back("assets");
    roots.emplace_back(".");
    const fs::path home = utf8_to_path(user_home_dir());
    if (!home.empty()) {
#ifdef __APPLE__
        roots.push_back(macos_app_support_dir() / "assets");
#endif
        roots.push_back(home / ".local/share/ai-girl/assets");
    }

    for (const auto& root : roots) {
        const auto candidate = root / "models_metadata.json";
        if (fs::is_regular_file(candidate, ec)) return candidate;
    }
    return {};
}

std::vector<ModelMetadata> load_models_metadata_from_file(const std::filesystem::path& path) {
    std::vector<ModelMetadata> out;
    if (path.empty()) return out;
    std::error_code ec;
    const auto size = fs::file_size(path, ec);
    if (ec || size == 0 || size > 4 * 1024 * 1024) return out;

    std::ifstream input(path);
    if (!input) return out;
    const json doc = json::parse(input, nullptr, false);
    if (!doc.is_object() || !doc.contains("models") || !doc["models"].is_array()) return out;

    for (const auto& item : doc["models"]) {
        if (!item.is_object()) continue;
        ModelMetadata m;
        m.character_key = string_field(item, "character_key");
        m.id = string_field(item, "id");
        if (m.character_key.empty()) m.character_key = m.id;
        if (m.id.empty()) m.id = m.character_key;
        if (m.character_key.empty()) continue;

        m.display_name = string_field(item, "display_name");
        m.developer = string_field(item, "developer");
        m.family = string_field(item, "family");
        if (auto it = item.find("release_date"); it != item.end() && it->is_string()) {
            const auto raw = it->get<std::string>();
            if (is_valid_iso_date(raw)) {
                m.release_date = raw;
            }
        }
        m.model_class = string_field(item, "model_class");
        m.specialization = string_field(item, "specialization");
        m.description = string_field(item, "description");
        if (auto it = item.find("strengths"); it != item.end() && it->is_array()) {
            for (const auto& s : *it) {
                if (s.is_string()) {
                    const auto val = s.get<std::string>();
                    if (!val.empty()) m.strengths.push_back(val);
                }
            }
        }
        out.push_back(std::move(m));
    }
    return out;
}

ModelMetadata get_model_metadata(const std::string& character_key) {
    auto& c = cache();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.ensure_loaded();
    if (auto it = c.by_key.find(character_key); it != c.by_key.end()) {
        return it->second;
    }
    if (auto it = c.by_id.find(character_key); it != c.by_id.end()) {
        return it->second;
    }
    return fallback_metadata(character_key);
}

std::optional<ModelMetadata> find_model_metadata_by_id(std::string_view model_id) {
    auto& c = cache();
    std::lock_guard<std::mutex> lock(c.mutex);
    c.ensure_loaded();
    if (auto it = c.by_id.find(std::string(model_id)); it != c.by_id.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::string format_release_date(const std::optional<std::string>& iso_date) {
    if (!iso_date || !is_valid_iso_date(*iso_date)) {
        return "Не указана";
    }
    const std::string& s = *iso_date;
    // Russian locale short date: DD.MM.YYYY
    return s.substr(8, 2) + "." + s.substr(5, 2) + "." + s.substr(0, 4);
}

const char* developer_logo_icon(std::string_view developer, std::string_view family) {
    if (developer.find("OpenAI") != std::string_view::npos || family == "GPT") {
        return "openai";
    }
    if (developer.find("Google") != std::string_view::npos || family == "Gemini") {
        return "google";
    }
    if (developer.find("Anthropic") != std::string_view::npos || family == "Claude") {
        return "anthropic";
    }
    if (developer.find("DeepSeek") != std::string_view::npos || family == "DeepSeek") {
        return "deepseek";
    }
    return "model";
}

} // namespace aigirl

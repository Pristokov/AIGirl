// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "characters/catalog.hpp"
#include "platform.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <regex>
#include <set>
#include <string_view>

namespace aigirl {
namespace {

namespace fs = std::filesystem;

struct NamedCharacter {
    std::string_view key;
    std::string_view title;
    ModelFamily family;
};

constexpr NamedCharacter named_characters[] = {
    {"4-hydrogen", "4 Hydrogen", ModelFamily::Gemini},
    {"4-carbon", "4 Carbon", ModelFamily::Gemini},
    {"4-neon", "4 Neon", ModelFamily::Gemini},
    {"4-helium", "4 Helium", ModelFamily::Gemini},
    {"6.3-astra", "GPT-6.3 Astra", ModelFamily::Gpt},
    {"6.2-sol", "GPT-6.2 Sol", ModelFamily::Gpt},
    {"6.2-astra", "GPT-6.2 Astra", ModelFamily::Gpt},
    {"6.1-sol", "GPT-6.1 Sol", ModelFamily::Gpt},
    {"6.1-terra", "GPT-6.1 Terra", ModelFamily::Gpt},
    {"6-sol", "GPT-6 Sol", ModelFamily::Gpt},
    {"6-luna", "GPT-6 Luna", ModelFamily::Gpt},
    {"6-astra", "GPT-6 Astra", ModelFamily::Gpt},
    {"5.6-sol", "GPT-5.6 Sol", ModelFamily::Gpt},
    {"5.6-luna", "GPT-5.6 Luna", ModelFamily::Gpt},
    {"5.6-terra", "GPT-5.6 Terra", ModelFamily::Gpt},
    {"claude-5.6-opus", "Opus 5.6", ModelFamily::Claude},
    {"claude-5.6-sonnet", "Sonnet 5.6", ModelFamily::Claude},
    {"claude-5.5-opus", "Opus 5.5", ModelFamily::Claude},
    {"claude-5.5-sonnet", "Sonnet 5.5", ModelFamily::Claude},
    {"claude-5.5-haiku", "Haiku 5.5", ModelFamily::Claude},
    {"claude-5.2-fable", "Fable 5.2", ModelFamily::Claude},
    {"deepseek-v4-pro", "DeepSeek V4 Pro", ModelFamily::DeepSeek},
    {"deepseek-v4.1-flash-1214", "DeepSeek V4.1 Flash 1214", ModelFamily::DeepSeek}
};

std::vector<fs::path> sprite_roots() {
    if (const char* custom = std::getenv("AIGIRL_SPRITES_DIR"); custom && *custom) return {custom};
    if (const char* legacy = std::getenv("CODEXGIRL_SPRITES_DIR"); legacy && *legacy) return {legacy};

    std::vector<fs::path> roots;
    std::error_code ec;
#ifdef __APPLE__
    if (const auto res = macos_bundle_resources_dir(); !res.empty()) {
        const auto bundled = res / "sprites";
        if (fs::is_directory(bundled, ec)) roots.push_back(bundled);
    }
#endif
    const auto exe = current_executable_path();
    if (!exe.empty()) {
        const auto beside = exe.parent_path() / "sprites";
        if (fs::is_directory(beside, ec)) roots.push_back(beside);
        const auto rel = exe.parent_path().parent_path() / "sprites";
        if (fs::is_directory(rel, ec)) roots.push_back(rel);
    }
    roots.push_back("sprites");
    const fs::path home = utf8_to_path(user_home_dir());
    roots.push_back(home / "AIGirl/sprites");
#ifdef __APPLE__
    roots.push_back(macos_app_support_dir() / "sprites");
#endif
    roots.push_back(home / ".local/share/ai-girl/sprites");
    return roots;
}

bool has_idle(const fs::path& dir) {
    auto is_idle_filename = [](std::string_view fname) {
        std::string low;
        low.reserve(fname.size());
        for (unsigned char ch : fname) low.push_back(static_cast<char>(std::tolower(ch)));
        const auto dot = low.rfind('.');
        if (dot == std::string::npos) return false;
        const std::string_view ext(low.data() + dot + 1, low.size() - dot - 1);
        if (ext != "png" && ext != "webp" && ext != "jpg" && ext != "jpeg" && ext != "gif") {
            return false;
        }
        std::string_view stem(low.data(), dot);
        if (stem.starts_with("idle")) stem.remove_prefix(4);
        else if (stem.starts_with("ilde")) stem.remove_prefix(4);
        else return false;
        if (stem.empty()) return true;
        if (stem.front() != '_' || stem.size() == 1) return false;
        stem.remove_prefix(1);
        for (char ch : stem) {
            if (!std::isdigit(static_cast<unsigned char>(ch))) return false;
        }
        return true;
    };

    std::error_code ec;
    fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec), end;
    while (!ec && it != end) {
        if (it->is_regular_file(ec) && is_idle_filename(it->path().filename().string())) return true;
        it.increment(ec);
    }
    return false;
}

struct CatalogCache {
    std::mutex mutex;
    std::string env_key;
    std::vector<std::pair<std::string, fs::file_time_type>> root_stamps;
    std::chrono::steady_clock::time_point expires{};
    std::vector<std::string> keys;
    std::vector<CharacterInfo> infos;
    bool has_keys{false};
    bool has_infos{false};
};

CatalogCache& catalog_cache() {
    static CatalogCache cache;
    return cache;
}

std::string current_sprite_env_key() {
    const char* custom = std::getenv("AIGIRL_SPRITES_DIR");
    const char* legacy = std::getenv("CODEXGIRL_SPRITES_DIR");
    return std::string(custom ? custom : "") + "\n" + std::string(legacy ? legacy : "");
}

std::vector<std::pair<std::string, fs::file_time_type>> current_root_stamps(const std::vector<fs::path>& roots) {
    std::vector<std::pair<std::string, fs::file_time_type>> stamps;
    stamps.reserve(roots.size());
    for (const auto& r : roots) {
        std::error_code ec;
        if (!fs::is_directory(r, ec)) continue;
        const auto mt = fs::last_write_time(r, ec);
        stamps.emplace_back(path_utf8(r), ec ? fs::file_time_type::min() : mt);
    }
    return stamps;
}

std::string normalize(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
    std::string out;
    out.reserve(s.size());
    for (char ch : s) {
        if (ch == '(' || ch == ')') {
            out.push_back('-');
        } else if (ch == ' ' || ch == '_') {
            out.push_back('-');
        } else {
            out.push_back(ch);
        }
    }
    // Collapse multiple dashes and trim ends
    std::string collapsed;
    for (char ch : out) {
        if (ch == '-' && (collapsed.empty() || collapsed.back() == '-')) continue;
        collapsed.push_back(ch);
    }
    while (!collapsed.empty() && collapsed.back() == '-') collapsed.pop_back();

    for (const std::string_view prefix : {"openai/", "google/", "anthropic/", "deepseek/", "gpt-", "gemini-"}) {
        if (collapsed.starts_with(prefix)) collapsed.erase(0, prefix.size());
    }
    // Strip context window annotations like "[1m]" emitted by Claude Code CLI.
    if (const auto br = collapsed.find('['); br != std::string::npos && collapsed.back() == ']') {
        collapsed.erase(br);
        while (!collapsed.empty() && collapsed.back() == '-') collapsed.pop_back();
    }
    bool stripped = true;
    while (stripped) {
        stripped = false;
        for (const std::string_view suffix : {
                "-xhigh", "-high", "-medium", "-low", "-minimal", "-lite",
                "-thinking", "-max", "-wm", "-instant", "-extended"}) {
            if (collapsed.size() > suffix.size() && collapsed.ends_with(suffix)) {
                collapsed.erase(collapsed.size() - suffix.size());
                stripped = true;
                break;
            }
        }
    }

    static const std::regex dash_ver(R"((^|-|v)(\d+)-(\d+)(?=$|-))");
    collapsed = std::regex_replace(collapsed, dash_ver, "$1$2.$3");

    static const std::regex claude_variant_first(R"(^(?:claude-)?(opus|sonnet|haiku|fable)-(\d+(?:\.\d+)?)(?=$|-))");
    collapsed = std::regex_replace(collapsed, claude_variant_first, "claude-$2-$1");

    return collapsed;
}

bool contains_key(const std::vector<std::string>& keys, std::string_view target) {
    return std::find(keys.begin(), keys.end(), target) != keys.end();
}

} // namespace

const char* model_family_label(ModelFamily family) {
    switch (family) {
        case ModelFamily::Gemini: return "Gemini";
        case ModelFamily::Gpt: return "GPT";
        case ModelFamily::Claude: return "Claude";
        case ModelFamily::DeepSeek: return "DeepSeek";
    }
    return "";
}

bool is_antigravity_character(const std::string& key) {
    return key == "4-hydrogen" || key == "4-carbon" || key == "4-neon" ||
           key == "4-helium" || key == "claude-5.6-opus" || key == "claude-5.6-sonnet" ||
           key == "claude-5.5-opus" || key == "claude-5.5-sonnet" ||
           key == "claude-5.5-haiku" || key == "claude-5.2-fable" ||
           key == "deepseek-v4-pro" || key == "deepseek-v4.1-flash-1214";
}

std::vector<std::string> available_characters() {
    auto& cache = catalog_cache();
    const std::string env_key = current_sprite_env_key();
    const auto now = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lock(cache.mutex);
        if (cache.has_keys && cache.env_key == env_key && now < cache.expires) {
            return cache.keys;
        }
    }
    const auto roots = sprite_roots();
    const auto stamps = current_root_stamps(roots);
    {
        std::lock_guard<std::mutex> lock(cache.mutex);
        if (cache.has_keys && cache.env_key == env_key && cache.root_stamps == stamps) {
            cache.expires = now + std::chrono::seconds(10);
            return cache.keys;
        }
    }
    std::set<std::string> keys;
    for (const auto& root : roots) {
        std::error_code ec;
        fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
        while (!ec && it != end) {
            if (it->is_directory(ec) && has_idle(it->path())) keys.insert(it->path().filename().string());
            it.increment(ec);
        }
    }
    std::vector<std::string> result(keys.begin(), keys.end());
    {
        std::lock_guard<std::mutex> lock(cache.mutex);
        if (cache.env_key != env_key || cache.root_stamps != stamps || cache.keys != result) {
            cache.has_infos = false;
            cache.infos.clear();
        }
        cache.env_key = env_key;
        cache.root_stamps = stamps;
        cache.keys = result;
        cache.has_keys = true;
        cache.expires = now + std::chrono::seconds(10);
    }
    return result;
}

std::string character_sprite_directory(const std::string& key) {
    if (key.empty() || key == "." || key == ".." || key.find_first_of("/\\") != std::string::npos) return "";
    for (const auto& root : sprite_roots()) {
        auto path = root / key;
        if (has_idle(path)) return path.string();
    }
    return "";
}

std::string character_for_model(const std::string& model, EnvKind env_hint) {
    const auto keys = available_characters();
    const auto name = normalize(model);

    // 1. Direct normalized folder match
    for (const auto& key : keys) {
        if (normalize(key) == name) return key;
    }

    // 2. Match model names with additional provider or effort labels.
    std::string best_sub;
    size_t best_len = 0;
    for (const auto& key : keys) {
        const auto nk = normalize(key);
        if (!nk.empty() && name.find(nk) != std::string::npos && nk.size() > best_len) {
            best_sub = key;
            best_len = nk.size();
        }
    }
    if (!best_sub.empty()) return best_sub;

    // 3. Family fallbacks before environment default.
    if (name.find("helium") != std::string::npos && contains_key(keys, "4-helium")) {
        return "4-helium";
    }
    if (name.find("neon") != std::string::npos && contains_key(keys, "4-neon")) {
        return "4-neon";
    }
    if (name.find("carbon") != std::string::npos && contains_key(keys, "4-carbon")) {
        return "4-carbon";
    }
    if (name.find("deepseek") != std::string::npos) {
        if (name.find("flash") != std::string::npos && contains_key(keys, "deepseek-v4.1-flash-1214")) {
            return "deepseek-v4.1-flash-1214";
        }
        if (contains_key(keys, "deepseek-v4-pro")) return "deepseek-v4-pro";
        if (contains_key(keys, "deepseek-v4.1-flash-1214")) return "deepseek-v4.1-flash-1214";
    }
    if (name.find("fable") != std::string::npos && contains_key(keys, "claude-5.2-fable")) {
        return "claude-5.2-fable";
    }
    if (name.find("haiku") != std::string::npos && contains_key(keys, "claude-5.5-haiku")) {
        return "claude-5.5-haiku";
    }
    if (name.find("opus") != std::string::npos) {
        if (contains_key(keys, "claude-5.6-opus")) return "claude-5.6-opus";
        if (contains_key(keys, "claude-5.5-opus")) return "claude-5.5-opus";
    }
    if (name.find("sonnet") != std::string::npos) {
        if (contains_key(keys, "claude-5.6-sonnet")) return "claude-5.6-sonnet";
        if (contains_key(keys, "claude-5.5-sonnet")) return "claude-5.5-sonnet";
    }
    if (is_claude_env(env_hint)) {
        for (const char* fallback_key : {"claude-5.6-sonnet", "claude-5.5-sonnet", "claude-5.6-opus",
                                         "claude-5.5-opus", "claude-5.2-fable", "claude-5.5-haiku"}) {
            if (contains_key(keys, fallback_key)) return fallback_key;
        }
    }
    if (is_antigravity_env(env_hint) || name.find("hydrogen") != std::string::npos ||
        name.find("gemini") != std::string::npos) {
        if (contains_key(keys, "4-hydrogen")) return "4-hydrogen";
    } else {
        if (contains_key(keys, "6.1-sol")) return "6.1-sol";
    }
    return keys.empty() ? "6.1-sol" : keys.front();
}

std::string character_display_name(const std::string& key) {
    return get_character_info(key).title;
}

std::tuple<float, float, float> character_accent_color(const std::string& key) {
    if (key == "4-hydrogen") return {0.24f, 0.72f, 1.00f};
    return {0.68f, 0.38f, 0.92f};
}

CharacterInfo get_character_info(const std::string& key) {
    CharacterInfo info;
    info.key = key;
    info.accent = character_accent_color(key);
    info.is_antigravity = is_antigravity_character(key);
    info.provider = info.is_antigravity ? "Antigravity" : "Codex";

    const auto entry = std::ranges::find(named_characters, key, &NamedCharacter::key);
    if (entry != std::end(named_characters)) {
        info.title = entry->title;
        info.family = entry->family;
    } else {
        info.title = key;
        if (key.starts_with("gemini-")) info.family = ModelFamily::Gemini;
        else if (key.starts_with("claude-")) info.family = ModelFamily::Claude;
        else if (key.starts_with("deepseek-")) info.family = ModelFamily::DeepSeek;
    }
    if (info.family == ModelFamily::DeepSeek) info.provider = "DeepSeek";
    return info;
}

std::vector<CharacterInfo> list_character_infos() {
    const auto keys = available_characters();
    auto& cache = catalog_cache();
    {
        std::lock_guard<std::mutex> lock(cache.mutex);
        if (cache.has_infos && cache.keys == keys) {
            return cache.infos;
        }
    }
    std::vector<CharacterInfo> characters;
    for (const auto& entry : named_characters) {
        if (contains_key(keys, entry.key)) characters.push_back(get_character_info(std::string(entry.key)));
    }
    for (const auto& key : keys) {
        if (std::ranges::find(named_characters, key, &NamedCharacter::key) == std::end(named_characters))
            characters.push_back(get_character_info(key));
    }

    std::ranges::stable_sort(characters, {}, &CharacterInfo::family);
    {
        std::lock_guard<std::mutex> lock(cache.mutex);
        if (cache.keys == keys) {
            cache.infos = characters;
            cache.has_infos = true;
        }
    }
    return characters;
}

} // namespace aigirl

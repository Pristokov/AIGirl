// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "state.hpp"
#include "platform.hpp"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <vector>
#include <nlohmann/json.hpp>

namespace aigirl {
namespace fs = std::filesystem;

std::string get_quote(const std::string& char_key, const std::string& category) {
    std::vector<fs::path> candidates;
    const auto exe = current_executable_path();
    if (!exe.empty()) {
        candidates.push_back(exe.parent_path() / "quotes.json");
        candidates.push_back(exe.parent_path().parent_path() / "quotes.json");
    }
    candidates.emplace_back("quotes.json");
    const fs::path base = utf8_to_path(user_home_dir());
    candidates.push_back(base / "AIGirl/quotes.json");
    candidates.push_back(base / ".local/share/ai-girl/quotes.json");

    std::vector<std::string> keys = {char_key};
    keys.emplace_back("default");

    for (const auto& path : candidates) {
        std::ifstream file(path);
        if (!file) continue;
        const auto quotes = nlohmann::json::parse(file, nullptr, false);
        if (!quotes.is_object()) continue;
        for (const auto& key : keys) {
            const auto character = quotes.find(key);
            if (character == quotes.end() || !character->is_object()) continue;
            const auto pool = character->find(category);
            if (pool == character->end() || !pool->is_array()) continue;
            std::vector<std::string> phrases;
            for (const auto& phrase : *pool) {
                if (phrase.is_string() && !phrase.get_ref<const std::string&>().empty()) {
                    phrases.push_back(phrase.get<std::string>());
                }
            }
            if (phrases.empty()) continue;
            static std::mt19937 rng{std::random_device{}()};
            std::uniform_int_distribution<size_t> choose(0, phrases.size() - 1);
            return phrases[choose(rng)];
        }
    }

    return category == "thanks" ? "Всегда пожалуйста! Рада помочь!" : "Готова к новой задаче!";
}

} // namespace aigirl

// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <array>
#include <string>
#include <tuple>
#include <vector>
#include "binding.hpp"

namespace aigirl {

enum class ModelFamily { Gemini, Gpt, Claude, DeepSeek };
inline constexpr std::array model_families{
    ModelFamily::Gemini, ModelFamily::Gpt, ModelFamily::Claude, ModelFamily::DeepSeek
};

struct CharacterInfo {
    std::string key;
    std::string title;
    std::string provider;
    std::tuple<float, float, float> accent;
    bool is_antigravity{false};
    ModelFamily family{ModelFamily::Gpt};
};

const char* model_family_label(ModelFamily family);
std::vector<std::string> available_characters();
std::vector<CharacterInfo> list_character_infos();
CharacterInfo get_character_info(const std::string& key);
std::string character_sprite_directory(const std::string& key);
std::string character_for_model(const std::string& model, EnvKind env_hint = EnvKind::CODEX_CLI);
std::string character_display_name(const std::string& key);
std::tuple<float, float, float> character_accent_color(const std::string& key);
bool is_antigravity_character(const std::string& key);

} // namespace aigirl

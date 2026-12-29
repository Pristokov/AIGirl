// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "characters/registry.hpp"
#include "characters/sprite.hpp"
#include "characters/catalog.hpp"

#include <algorithm>

namespace aigirl {

std::shared_ptr<BaseCharacter> CharacterManager::get(const std::string& char_key, const std::string& custom_label) {
    const auto key = character_sprite_directory(char_key).empty() ? character_for_model(char_key) : char_key;
    const auto label = custom_label.empty() ? character_display_name(key) : custom_label;
    const auto cached = std::find_if(recent_.begin(), recent_.end(), [&](const auto& character) {
        return character->get_id() == key && character->get_name() == label;
    });
    if (cached != recent_.end()) {
        recent_.splice(recent_.begin(), recent_, cached);
        return recent_.front();
    }
    auto character = std::make_shared<SpriteRenderer>(
        character_sprite_directory(key), label, key, character_accent_color(key));
    recent_.push_front(character);
    if (recent_.size() > 3) recent_.pop_back();
    return character;
}

std::shared_ptr<BaseCharacter> get_character(const std::string& char_key, const std::string& custom_label) {
    static CharacterManager characters;
    return characters.get(char_key, custom_label);
}

} // namespace aigirl

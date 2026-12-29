// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <list>
#include <memory>
#include <string>
#include "character.hpp"

namespace aigirl {

class CharacterManager {
public:
    std::shared_ptr<BaseCharacter> get(const std::string& char_key, const std::string& custom_label = "");

private:
    std::list<std::shared_ptr<BaseCharacter>> recent_;
};

std::shared_ptr<BaseCharacter> get_character(const std::string& char_key, const std::string& custom_label = "");

} // namespace aigirl

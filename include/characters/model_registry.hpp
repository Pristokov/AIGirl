// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <filesystem>
#include <string>
#include <unordered_map>
#include "binding.hpp"

namespace aigirl {

struct RegisteredModel {
    std::string display_name;
    std::string character;
};

class ModelRegistry {
public:
    explicit ModelRegistry(std::filesystem::path config = {});
    RegisteredModel resolve(const std::string& model, EnvKind environment) const;
    const std::string& error() const { return error_; }

private:
    std::unordered_map<std::string, RegisteredModel> entries_;
    std::string error_;
};

} // namespace aigirl

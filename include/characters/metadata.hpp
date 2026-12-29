// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace aigirl {

struct ModelMetadata {
    std::string character_key;
    std::string id;
    std::string display_name;
    std::string developer;
    std::string family;
    std::optional<std::string> release_date; // ISO 8601 YYYY-MM-DD or nullopt
    std::string model_class;
    std::string specialization;
    std::string description;
    std::vector<std::string> strengths;
};

std::filesystem::path find_models_metadata_path();
std::vector<ModelMetadata> load_models_metadata_from_file(const std::filesystem::path& path);
ModelMetadata get_model_metadata(const std::string& character_key);
std::optional<ModelMetadata> find_model_metadata_by_id(std::string_view model_id);
std::string format_release_date(const std::optional<std::string>& iso_date);
const char* developer_logo_icon(std::string_view developer, std::string_view family);

} // namespace aigirl

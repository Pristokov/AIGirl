// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <memory>
#include <string>
#include "appearance.hpp"
#include "palette.hpp"

namespace aigirl {

std::filesystem::path aigirl_asset(std::string_view filename);
bool export_palette(const std::filesystem::path& path, const PaletteDraft& draft);
std::optional<PaletteDraft> import_palette(const std::filesystem::path& path);

class ThemeManager {
public:
    explicit ThemeManager(std::filesystem::path config_directory={}, std::filesystem::path author_file={});
    ~ThemeManager();

    void select_character(std::string key);
    void preview_character(std::string key);
    void set_appearance(const AppearanceConfig& appearance);
    void request_analysis(const std::string& key, bool regenerate=false);
    bool tick(double time, bool visible);
    const PaletteAnalysis* analysis(const std::string& key) const;
    bool analysis_pending(const std::string& key) const;
    PaletteDraft original(const std::string& key) const;
    PaletteDraft editable(const std::string& key) const;
    Palette character_palette(const std::string& key) const;
    bool has_custom(const std::string& key) const;
    bool save_custom(const std::string& key, const std::optional<PaletteDraft>& draft);
    const Palette& palette() const { return current_; }
    const Palette& target_palette() const { return target_; }
    const std::string& theme_character() const { return theme_character_; }

private:
    struct Storage;
    std::unique_ptr<Storage> storage_;
    AppearanceConfig appearance_;
    std::string active_, preview_, theme_character_;
    Palette from_{neutral_palette()}, current_{from_}, target_{from_};
    double transition_start_{-1};
    bool dirty_{true};
};

} // namespace aigirl

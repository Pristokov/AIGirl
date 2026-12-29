// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <string>

namespace aigirl {

enum class ThemeMode { Automatic, Fixed, Neutral };

struct AppearanceConfig {
    ThemeMode mode{ThemeMode::Automatic};
    std::string fixed_character{"6.2-sol"};
    std::string hotkey{"SUPER + SHIFT + G"};
    double mascot_scale{1};
    double mascot_opacity{1};
    double panel_opacity{1};
    double glow{1};
    double particles{.65};
    double speed{1};
    bool show_model{true};
    bool show_state{true};
    bool animate{true};
    bool dim{false};
    bool blur{false};
    bool power_save{false};
    bool operator==(const AppearanceConfig&) const = default;
};

} // namespace aigirl

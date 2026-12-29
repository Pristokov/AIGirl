// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <array>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include <QImage>
#include <nlohmann/json.hpp>

namespace aigirl {

struct Color {
    double r{}, g{}, b{};
    bool operator==(const Color&) const = default;
};

struct Oklch { double l, c, h; };
struct Hsl { double h, s, l; };

enum class Token {
    Background, Sidebar, Surface, SurfaceHover, Border, Accent, AccentHover, AccentSecondary,
    AccentGlow, TextPrimary, TextSecondary, TextOnAccent, ParticleColor, GradientStart, GradientEnd, Count
};
inline constexpr std::array<std::string_view, static_cast<size_t>(Token::Count)> token_names{
    "background", "sidebar", "surface", "surfaceHover", "border", "accent", "accentHover", "accentSecondary",
    "accentGlow", "textPrimary", "textSecondary", "textOnAccent", "particleColor", "gradientStart", "gradientEnd"
};
enum class ParticleStyle { Dots, Stars, Orbit };

struct Palette {
    std::array<Color, token_names.size()> colors{};
    ParticleStyle particles{ParticleStyle::Dots};
    double glow{1};
    Color& operator[](Token token) { return colors[static_cast<size_t>(token)]; }
    Color operator[](Token token) const { return colors[static_cast<size_t>(token)]; }
    bool operator==(const Palette&) const = default;
};

struct PaletteDraft {
    Color accent{.66, .72, .87}, secondary{.78, .82, .93};
    double hue{}, saturation{1}, brightness{}, glow{1};
    ParticleStyle particles{ParticleStyle::Dots};
    std::map<Token, Color> overrides;
    bool operator==(const PaletteDraft&) const = default;
};

struct PaletteAnalysis {
    std::string hash;
    std::vector<Color> candidates;
    PaletteDraft draft;
};

inline constexpr Color success_color{.64, .89, .74};
inline constexpr Color warning_color{1., .84, .57};
inline constexpr Color error_color{1., .76, .75};

Color mix(Color first, Color second, double fraction);
Oklch to_oklch(Color color);
Color from_oklch(Oklch color);
Hsl to_hsl(Color color);
Color from_hsl(Hsl color);
double contrast(Color first, Color second);
std::optional<Color> parse_color(std::string_view text);
std::string color_hex(Color color);
std::string color_text(Color color, unsigned format);
Palette generate_palette(const PaletteDraft& draft);
Palette neutral_palette();
Palette interpolate_palette(const Palette& from, const Palette& to, double progress);
PaletteAnalysis analyze_sprite(const QImage& image);
std::filesystem::path sprite_frame_path(std::string_view directory, std::string_view state);
nlohmann::json draft_to_json(const PaletteDraft& draft);
std::optional<PaletteDraft> draft_from_json(const nlohmann::json& json);

} // namespace aigirl

// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <QPainter>
#include <QRectF>
#include <string>
#include <tuple>
#include "state.hpp"

namespace aigirl {

class BaseCharacter {
public:
    virtual ~BaseCharacter() = default;

    virtual const std::string& get_name() const = 0;
    virtual const std::string& get_id() const = 0;
    virtual std::tuple<float, float, float> get_accent_color() const = 0;
    virtual QRectF visible_sprite_bounds() const { return QRectF(0.25, 0.03, 0.50, 0.94); }

    virtual void draw(
        QPainter& painter,
        float cx,
        float cy,
        PetState state,
        float t,
        int walk_direction = 1,
        float walk_phase = 0.0f,
        float pet_factor = 0.0f,
        float blink_factor = 0.0f,
        float scale = 1.0f,
        float drag_angle = 0.0f
    ) = 0;
};

} // namespace aigirl

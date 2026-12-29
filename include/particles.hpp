// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <QPainter>
#include <random>
#include <string>
#include <tuple>
#include <vector>

namespace aigirl {

struct Particle {
    float x{0.0f}, y{0.0f};
    float vx{0.0f}, vy{0.0f};
    std::string kind{"heart"};
    std::tuple<float, float, float> color{1.0f, 0.4f, 0.6f};
    float scale{1.0f};
    float life{1.0f};
    float decay{0.8f};
    float alpha{1.0f};

    bool update(float dt);
};

class ParticleSystem {
public:
    ParticleSystem();

    void update(float dt);
    void spawn_hearts(float cx, float cy, float scale = 1.0f, int count = 5);
    void spawn_stars(float cx, float cy, float scale = 1.0f,
                     const std::tuple<float, float, float>& color = {1.0f, 0.9f, 0.4f}, int count = 8);
    void draw(QPainter& painter);
    bool has_active() const { return !particles_.empty(); }

private:
    std::vector<Particle> particles_;
    std::mt19937 rng_;

    void draw_heart(QPainter& painter, float cx, float cy, float size);
    void draw_star(QPainter& painter, float cx, float cy, float r_outer, float r_inner,
                   float r, float g, float b, float a);
};

} // namespace aigirl

// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "particles.hpp"

#include <QColor>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

namespace aigirl {

bool Particle::update(float dt) {
    x += vx * dt;
    y += vy * dt;
    life -= decay * dt;
    alpha = std::max(0.0f, life);
    return life > 0.0f;
}

ParticleSystem::ParticleSystem() : rng_(std::random_device{}()) {}

void ParticleSystem::update(float dt) {
    for (auto it = particles_.begin(); it != particles_.end();) {
        if (!it->update(dt)) {
            it = particles_.erase(it);
        } else {
            ++it;
        }
    }
    if (particles_.size() > 15) {
        particles_.erase(particles_.begin(), particles_.begin() + (particles_.size() - 15));
    }
}

void ParticleSystem::spawn_hearts(float cx, float cy, float scale, int count) {
    std::uniform_real_distribution<float> vx_dist(-25.0f, 25.0f);
    std::uniform_real_distribution<float> vy_dist(-70.0f, -35.0f);
    std::uniform_real_distribution<float> decay_dist(0.6f, 1.2f);
    std::uniform_real_distribution<float> scale_dist(0.8f, 1.2f);

    for (int i = 0; i < count; ++i) {
        Particle p;
        p.x = cx;
        p.y = cy;
        p.vx = vx_dist(rng_);
        p.vy = vy_dist(rng_);
        p.kind = "heart";
        p.color = {1.0f, 0.45f, 0.65f};
        p.decay = decay_dist(rng_);
        p.scale = scale_dist(rng_) * scale;
        particles_.push_back(p);
    }
}

void ParticleSystem::spawn_stars(float cx, float cy, float scale,
                                 const std::tuple<float, float, float>& color, int count) {
    std::uniform_real_distribution<float> angle_dist(0.0f, 2.0f * 3.14159265f);
    std::uniform_real_distribution<float> speed_dist(40.0f, 110.0f);
    std::uniform_real_distribution<float> decay_dist(0.7f, 1.3f);
    std::uniform_real_distribution<float> scale_dist(0.7f, 1.2f);

    for (int i = 0; i < count; ++i) {
        const float angle = angle_dist(rng_);
        const float speed = speed_dist(rng_);
        Particle p;
        p.x = cx;
        p.y = cy;
        p.vx = std::cos(angle) * speed;
        p.vy = std::sin(angle) * speed - 20.0f;
        p.kind = "star";
        p.color = color;
        p.decay = decay_dist(rng_);
        p.scale = scale_dist(rng_) * scale;
        particles_.push_back(p);
    }
}

void ParticleSystem::draw(QPainter& painter) {
    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    for (const auto& p : particles_) {
        auto [r, g, b] = p.color;
        if (p.kind == "heart") {
            painter.setBrush(QColor::fromRgbF(r, g, b, p.alpha));
            draw_heart(painter, p.x, p.y, 8.0f * p.scale);
        } else if (p.kind == "star") {
            draw_star(painter, p.x, p.y, 6.0f * p.scale, 2.2f * p.scale, r, g, b, p.alpha);
        }
    }
    painter.restore();
}

void ParticleSystem::draw_heart(QPainter& painter, float cx, float cy, float size) {
    painter.save();
    painter.translate(cx, cy);
    painter.scale(size / 10.0, size / 10.0);
    QPainterPath path;
    path.moveTo(0.0, 3.0);
    path.cubicTo(-5.0, -4.0, -10.0, 1.0, 0.0, 9.0);
    path.cubicTo(10.0, 1.0, 5.0, -4.0, 0.0, 3.0);
    path.closeSubpath();
    painter.drawPath(path);
    painter.restore();
}

void ParticleSystem::draw_star(QPainter& painter, float cx, float cy, float r_outer, float r_inner,
                               float r, float g, float b, float a) {
    constexpr double PI = 3.14159265358979323846;
    QPainterPath path;
    for (int i = 0; i < 8; ++i) {
        const double angle = i * PI / 4.0 - PI / 2.0;
        const double rad = (i % 2 == 0) ? r_outer : r_inner;
        const double px = cx + std::cos(angle) * rad;
        const double py = cy + std::sin(angle) * rad;
        if (i == 0) path.moveTo(px, py);
        else path.lineTo(px, py);
    }
    path.closeSubpath();
    painter.setBrush(QColor::fromRgbF(r, g, b, a));
    painter.drawPath(path);
}

} // namespace aigirl

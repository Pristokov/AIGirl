// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <QImage>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "character.hpp"

namespace aigirl {

QImage downscale_sprite_hq(const QImage& input, int target_w, int target_h);

class SpriteRenderer : public BaseCharacter {
public:
    explicit SpriteRenderer(
        const std::string& sprite_dir,
        const std::string& name = "AIGirl",
        const std::string& char_id = "6.1-sol",
        const std::tuple<float, float, float>& accent_color = {0.24f, 0.72f, 1.0f}
    );

    const std::string& get_name() const override { return name_; }
    const std::string& get_id() const override { return id_; }
    std::tuple<float, float, float> get_accent_color() const override { return accent_color_; }
    QRectF visible_sprite_bounds() const override;

    bool has_frames() const;

    void draw(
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
    ) override;

private:
    std::string sprite_dir_;
    std::string name_;
    std::string id_;
    std::tuple<float, float, float> accent_color_;
    float frame_duration_{0.25f};

    struct Frame {
        struct ScaledEntry {
            int width = 0;
            int height = 0;
            QImage image;
        };

        std::string path;
        QImage image;
        std::vector<ScaledEntry> scaled_cache;
        float bottom_margin = 0.0f;
        QRectF content_box{0.25, 0.03, 0.50, 0.94};
        bool load();
        const QImage& for_display(int width, int height);
        explicit Frame(const std::string& filename) : path(filename) {}
    };
    std::map<std::string, std::vector<Frame>> frames_;

    void load_sprites();
    static void compute_frame_metrics(const QImage& image, float& out_bottom_margin, QRectF& out_content_box);
    void draw_star(QPainter& painter, float cx, float cy, float r_outer, float r_inner,
                   float r, float g, float b, float a, int points = 4);
};

using SpriteCharacter = SpriteRenderer;

} // namespace aigirl

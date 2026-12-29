// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <QPainter>
#include <string>
#include <tuple>

namespace aigirl {

struct BubbleRect {
    int x{0}, y{0}, w{0}, h{0};
    bool is_empty() const { return w <= 0 || h <= 0; }
};

class SpeechBubble {
public:
    SpeechBubble();

    void say(const std::string& text,
             const std::tuple<float, float, float>& char_color = {0.24f, 0.72f, 1.0f},
             float duration = 4.5f);
    void dismiss();
    bool is_visible() const { return visible_ && alpha_ > 0.01f; }
    BubbleRect get_rect() const;
    bool is_inside(float x, float y) const;

    bool update(double now_sec);
    void draw(QPainter& painter, float max_w, float pet_center_x, float bubble_bottom_y);

private:
    std::string text_;
    std::tuple<float, float, float> char_color_{0.24f, 0.72f, 1.0f};
    float duration_{4.5f};
    bool visible_{false};
    double start_time_{0.0};
    float alpha_{0.0f};
    float fade_duration_{0.4f};
    BubbleRect rect_;
};

} // namespace aigirl

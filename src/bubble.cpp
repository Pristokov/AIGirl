// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "bubble.hpp"

#include <QColor>
#include <QFont>
#include <QFontMetricsF>
#include <QPainterPath>
#include <QPen>
#include <QTextOption>
#include <algorithm>
#include <cmath>

namespace aigirl {

SpeechBubble::SpeechBubble() = default;

void SpeechBubble::say(const std::string& text,
                       const std::tuple<float, float, float>& char_color,
                       float duration) {
    text_ = text;
    char_color_ = char_color;
    duration_ = duration;
    visible_ = true;
    alpha_ = 0.05f;
    start_time_ = 0.0;
    rect_ = {0, 0, 0, 0};
}

void SpeechBubble::dismiss() {
    visible_ = false;
    alpha_ = 0.0f;
    rect_ = {0, 0, 0, 0};
}

BubbleRect SpeechBubble::get_rect() const {
    if (!visible_ || alpha_ <= 0.05f) {
        return {0, 0, 0, 0};
    }
    return rect_;
}

bool SpeechBubble::is_inside(float x, float y) const {
    if (!visible_ || alpha_ <= 0.05f) return false;
    return (x >= rect_.x && x <= rect_.x + rect_.w &&
            y >= rect_.y && y <= rect_.y + rect_.h);
}

bool SpeechBubble::update(double now_sec) {
    if (!visible_) {
        rect_ = {0, 0, 0, 0};
        return false;
    }

    if (start_time_ <= 0.0) {
        start_time_ = now_sec;
    }

    const double elapsed = std::max(0.0, now_sec - start_time_);
    if (elapsed > static_cast<double>(duration_)) {
        visible_ = false;
        alpha_ = 0.0f;
        rect_ = {0, 0, 0, 0};
        start_time_ = 0.0;
        return false;
    } else if (elapsed > static_cast<double>(duration_ - fade_duration_)) {
        alpha_ = static_cast<float>(std::max(0.0, (static_cast<double>(duration_) - elapsed) / fade_duration_));
    } else {
        alpha_ = static_cast<float>(std::clamp(elapsed / 0.2, 0.05, 1.0));
    }
    return true;
}

void SpeechBubble::draw(QPainter& painter, float max_w, float pet_center_x, float bubble_bottom_y) {
    if (!visible_ || alpha_ <= 0.01f || text_.empty()) {
        return;
    }

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);

    const float pad_x = 20.0f;
    const float pad_y = 12.0f;
    const float radius = 14.0f;

    QFont font(QStringLiteral("Sans"));
    font.setBold(true);
    font.setPointSize(text_.size() > 45 ? 10 : 11);
    painter.setFont(font);

    const float max_text_w = std::max(60.0f, max_w - 2.0f * pad_x - 16.0f);
    const QString qtext = QString::fromUtf8(text_.data(), static_cast<qsizetype>(text_.size()));
    const QFontMetricsF fm(font);
    const QRectF text_bounds = fm.boundingRect(
        QRectF(0, 0, max_text_w, 1000.0),
        Qt::AlignHCenter | Qt::TextWordWrap,
        qtext);

    const float bw = std::max(90.0f, std::min(max_w - 16.0f, static_cast<float>(text_bounds.width()) + pad_x * 2.0f));
    const float bh = static_cast<float>(text_bounds.height()) + pad_y * 2.0f + 4.0f;

    const float bx = std::max(8.0f, std::min(max_w - bw - 8.0f, pet_center_x - bw / 2.0f));
    const float by = std::max(6.0f, bubble_bottom_y - bh - 8.0f);
    rect_ = {static_cast<int>(bx), static_cast<int>(by), static_cast<int>(bw), static_cast<int>(bh)};

    // Drop shadow
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor::fromRgbF(0.0, 0.0, 0.0, 0.35 * alpha_));
    painter.drawRoundedRect(QRectF(bx + 2.0f, by + 3.0f, bw, bh), radius, radius);

    // Bubble fill + accent border
    auto [r, g, b] = char_color_;
    painter.setBrush(QColor::fromRgbF(0.08, 0.09, 0.12, 0.94 * alpha_));
    painter.setPen(QPen(QColor::fromRgbF(r, g, b, 0.95 * alpha_), 2.2));
    painter.drawRoundedRect(QRectF(bx, by, bw, bh), radius, radius);

    // Tail
    const float tx = std::max(bx + 18.0f, std::min(bx + bw - 18.0f, pet_center_x));
    QPainterPath tail;
    tail.moveTo(tx - 7.0f, by + bh - 0.5f);
    tail.lineTo(tx, by + bh + 9.0f);
    tail.lineTo(tx + 7.0f, by + bh - 0.5f);
    tail.closeSubpath();
    painter.setBrush(QColor::fromRgbF(0.08, 0.09, 0.12, 0.94 * alpha_));
    painter.setPen(QPen(QColor::fromRgbF(r, g, b, 0.95 * alpha_), 2.0));
    painter.drawPath(tail);

    // Text
    painter.setPen(QColor::fromRgbF(0.96, 0.97, 1.0, alpha_));
    QTextOption opt(Qt::AlignCenter);
    opt.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    painter.drawText(QRectF(bx + pad_x, by + pad_y, bw - 2.0f * pad_x, bh - 2.0f * pad_y), qtext, opt);

    painter.restore();
}

} // namespace aigirl

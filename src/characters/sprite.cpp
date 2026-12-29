// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "characters/sprite.hpp"

#include <QColor>
#include <QFont>
#include <QPainterPath>
#include <QPen>
#include <QTransform>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <regex>

namespace aigirl {

namespace {

double lanczos2(double x) {
    x = std::abs(x);
    if (x < 1e-8) return 1.0;
    if (x >= 2.0) return 0.0;
    constexpr double pi = 3.14159265358979323846;
    const double pix = pi * x;
    return (std::sin(pix) / pix) * (std::sin(pix * 0.5) / (pix * 0.5));
}

struct TapSpan {
    int start = 0;
    int offset = 0;
    int count = 0;
};

void build_lanczos2_taps(int src_len, int dst_len, std::vector<TapSpan>& spans, std::vector<float>& weights) {
    spans.resize(static_cast<size_t>(dst_len));
    const double scale = static_cast<double>(src_len) / static_cast<double>(dst_len);
    const double filter_scale = std::max(1.0, scale);
    const double support = 2.0 * filter_scale;
    const double inv_filter_scale = 1.0 / filter_scale;
    weights.clear();
    weights.reserve(static_cast<size_t>(dst_len) * static_cast<size_t>(std::ceil(support * 2.0 + 2.0)));

    for (int d = 0; d < dst_len; ++d) {
        const double center = (d + 0.5) * scale - 0.5;
        const int left = std::max(0, static_cast<int>(std::floor(center - support)));
        const int right = std::min(src_len - 1, static_cast<int>(std::ceil(center + support)));
        const int offset = static_cast<int>(weights.size());
        double sum = 0.0;
        for (int s = left; s <= right; ++s) {
            const double w = lanczos2((s - center) * inv_filter_scale);
            weights.push_back(static_cast<float>(w));
            sum += w;
        }
        const int count = right - left + 1;
        if (sum != 0.0) {
            const float inv = static_cast<float>(1.0 / sum);
            for (int i = 0; i < count; ++i) {
                weights[static_cast<size_t>(offset + i)] *= inv;
            }
        }
        spans[static_cast<size_t>(d)] = {left, offset, count};
    }
}

} // namespace

QImage downscale_sprite_hq(const QImage& input, int target_w, int target_h) {
    if (input.isNull() || target_w <= 0 || target_h <= 0) return {};

    QImage src = input.format() == QImage::Format_ARGB32_Premultiplied
        ? input
        : input.convertToFormat(QImage::Format_ARGB32_Premultiplied);

    const int dst_w = std::min(target_w, src.width());
    const int dst_h = std::min(target_h, src.height());
    if (dst_w == src.width() && dst_h == src.height()) {
        return src;
    }

    // For large downscale factors (>4x), fast area-averaged halving steps in premultiplied ARGB32
    // bring the source into the [2x..4x] band before the final separable Lanczos-2 pass.
    while (src.width() > dst_w * 4 || src.height() > dst_h * 4) {
        const int next_w = src.width() > dst_w * 4 ? std::max(dst_w * 2, src.width() / 2) : src.width();
        const int next_h = src.height() > dst_h * 4 ? std::max(dst_h * 2, src.height() / 2) : src.height();
        if (next_w == src.width() && next_h == src.height()) break;
        src = src.scaled(next_w, next_h, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        if (src.format() != QImage::Format_ARGB32_Premultiplied) {
            src = src.convertToFormat(QImage::Format_ARGB32_Premultiplied);
        }
    }

    const int src_w = src.width();
    const int src_h = src.height();

    std::vector<TapSpan> x_spans;
    std::vector<TapSpan> y_spans;
    std::vector<float> x_weights;
    std::vector<float> y_weights;
    build_lanczos2_taps(src_w, dst_w, x_spans, x_weights);
    build_lanczos2_taps(src_h, dst_h, y_spans, y_weights);

    std::vector<std::uint8_t> row_nonempty(static_cast<size_t>(src_h), 0);
    std::vector<float> tmp(static_cast<size_t>(src_h) * static_cast<size_t>(dst_w) * 4u, 0.0f);

    for (int y = 0; y < src_h; ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(src.constScanLine(y));
        bool any = false;
        for (int x = 0; x < src_w; ++x) {
            if (row[x] != 0) {
                any = true;
                break;
            }
        }
        if (!any) continue;
        row_nonempty[static_cast<size_t>(y)] = 1;
        float* dst_row = tmp.data() + static_cast<size_t>(y) * static_cast<size_t>(dst_w) * 4u;
        for (int dx = 0; dx < dst_w; ++dx) {
            const auto& sp = x_spans[static_cast<size_t>(dx)];
            const float* w = x_weights.data() + sp.offset;
            float a = 0.0f;
            float r = 0.0f;
            float g = 0.0f;
            float b = 0.0f;
            for (int i = 0; i < sp.count; ++i) {
                const QRgb px = row[sp.start + i];
                if (px == 0) continue;
                const float wi = w[i];
                a += static_cast<float>(qAlpha(px)) * wi;
                r += static_cast<float>(qRed(px)) * wi;
                g += static_cast<float>(qGreen(px)) * wi;
                b += static_cast<float>(qBlue(px)) * wi;
            }
            dst_row[static_cast<size_t>(dx) * 4u + 0u] = a;
            dst_row[static_cast<size_t>(dx) * 4u + 1u] = r;
            dst_row[static_cast<size_t>(dx) * 4u + 2u] = g;
            dst_row[static_cast<size_t>(dx) * 4u + 3u] = b;
        }
    }

    QImage out(dst_w, dst_h, QImage::Format_ARGB32_Premultiplied);
    out.fill(0);
    for (int dy = 0; dy < dst_h; ++dy) {
        const auto& sp = y_spans[static_cast<size_t>(dy)];
        const float* w = y_weights.data() + sp.offset;
        bool any = false;
        for (int i = 0; i < sp.count; ++i) {
            if (row_nonempty[static_cast<size_t>(sp.start + i)]) {
                any = true;
                break;
            }
        }
        if (!any) continue;
        auto* out_row = reinterpret_cast<QRgb*>(out.scanLine(dy));
        for (int dx = 0; dx < dst_w; ++dx) {
            float a = 0.0f;
            float r = 0.0f;
            float g = 0.0f;
            float b = 0.0f;
            for (int i = 0; i < sp.count; ++i) {
                const int sy = sp.start + i;
                if (!row_nonempty[static_cast<size_t>(sy)]) continue;
                const float wi = w[i];
                const float* p = tmp.data() + (static_cast<size_t>(sy) * static_cast<size_t>(dst_w) + static_cast<size_t>(dx)) * 4u;
                a += p[0] * wi;
                r += p[1] * wi;
                g += p[2] * wi;
                b += p[3] * wi;
            }
            const int ia = std::clamp(static_cast<int>(std::lround(a)), 0, 255);
            if (ia == 0) {
                out_row[dx] = 0;
            } else {
                const int ir = std::clamp(static_cast<int>(std::lround(r)), 0, ia);
                const int ig = std::clamp(static_cast<int>(std::lround(g)), 0, ia);
                const int ib = std::clamp(static_cast<int>(std::lround(b)), 0, ia);
                out_row[dx] = qRgba(ir, ig, ib, ia);
            }
        }
    }
    return out;
}

SpriteRenderer::SpriteRenderer(
    const std::string& sprite_dir,
    const std::string& name,
    const std::string& char_id,
    const std::tuple<float, float, float>& accent_color
) : sprite_dir_(sprite_dir), name_(name), id_(char_id), accent_color_(accent_color) {
    load_sprites();
}

bool SpriteRenderer::has_frames() const {
    auto it = frames_.find("idle");
    return it != frames_.end() && !it->second.empty();
}

void SpriteRenderer::load_sprites() {
    std::error_code ec;
    if (!std::filesystem::is_directory(sprite_dir_, ec)) return;

    std::vector<std::string> all_files;
    std::filesystem::directory_iterator it(sprite_dir_, std::filesystem::directory_options::skip_permission_denied, ec), end;
    while (!ec && it != end) {
        if (it->is_regular_file(ec)) {
            std::string ext = it->path().extension().string();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            if (ext == ".png" || ext == ".webp" || ext == ".jpg" || ext == ".jpeg" || ext == ".gif") {
                all_files.push_back(it->path().filename().string());
            }
        }
        ec.clear();
        it.increment(ec);
    }
    std::sort(all_files.begin(), all_files.end());

    std::vector<std::string> state_keys = {
        "idle", "walk", "walk_left", "walk_right", "drag", "fall", "petted",
        "bounce", "thinking", "reading", "working", "notify", "task_complete"
    };

    std::map<std::string, std::string> patterns = {
        {"drag", "^(drag|drug)(_\\d+)?\\.(png|webp|jpg|jpeg|gif)$"},
        {"idle", "^(idle|ilde)(_\\d+)?\\.(png|webp|jpg|jpeg|gif)$"}
    };

    for (const auto& state_key : state_keys) {
        std::string pattern_str = patterns.contains(state_key) ? patterns[state_key] :
            ("^" + state_key + "(_\\d+)?\\.(png|webp|jpg|jpeg|gif)$");
        std::regex re(pattern_str, std::regex_constants::icase);

        for (const auto& fname : all_files) {
            if (std::regex_match(fname, re)) {
                std::string full_path = sprite_dir_ + "/" + fname;
                Frame frame{full_path};
                if (state_key != "idle" || frame.load()) {
                    frames_[state_key].push_back(std::move(frame));
                }
            }
        }
    }

    if (has_frames()) return;

    const std::regex shime_re(R"(shime([1-4])\.png)", std::regex_constants::icase);
    for (const auto& fname : all_files) {
        std::smatch m;
        if (!std::regex_match(fname, m, shime_re)) continue;
        const auto full_path = sprite_dir_ + "/" + fname;
        Frame frame{full_path};
        if (frame.load()) {
            frames_[m[1] == "1" ? "idle" : m[1] == "4" ? "drag" : "walk"].push_back(std::move(frame));
        }
    }
}

QRectF SpriteRenderer::visible_sprite_bounds() const {
    const auto it = frames_.find("idle");
    if (it != frames_.end() && !it->second.empty() && !it->second.front().image.isNull()) {
        return it->second.front().content_box;
    }
    return QRectF(0.25, 0.03, 0.50, 0.94);
}

bool SpriteRenderer::Frame::load() {
    if (!image.isNull()) return true;
    QImage loaded(QString::fromStdString(path));
    if (loaded.isNull()) return false;
    image = loaded.convertToFormat(QImage::Format_ARGB32_Premultiplied);
    compute_frame_metrics(image, bottom_margin, content_box);
    return true;
}

void SpriteRenderer::compute_frame_metrics(const QImage& image, float& out_bottom_margin, QRectF& out_content_box) {
    out_bottom_margin = 0.0f;
    out_content_box = QRectF(0.25, 0.03, 0.50, 0.94);
    if (image.isNull()) return;
    const int w = image.width();
    const int h = image.height();
    if (w <= 0 || h <= 0) return;

    int min_x = w;
    int max_x = -1;
    int min_y = h;
    int max_y = -1;
    const int step = (w >= 512 && h >= 512) ? 2 : 1;
    for (int y = 0; y < h; y += step) {
        const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
        int row_min_x = -1;
        int row_max_x = -1;
        for (int x = 0; x < w; x += step) {
            if (qAlpha(row[x]) > 25) {
                row_min_x = x;
                break;
            }
        }
        if (row_min_x < 0) continue;
        for (int x = w - 1; x >= row_min_x; x -= step) {
            if (qAlpha(row[x]) > 25) {
                row_max_x = x;
                break;
            }
        }
        if (row_min_x < min_x) min_x = row_min_x;
        if (row_max_x > max_x) max_x = row_max_x;
        if (y < min_y) min_y = y;
        if (y > max_y) max_y = y;
    }

    if (max_x >= min_x && max_y >= min_y) {
        // Refine the bottom edge row-by-row from max_y downwards for exact feet alignment.
        for (int y = h - 1; y > max_y; --y) {
            const auto* row = reinterpret_cast<const QRgb*>(image.constScanLine(y));
            bool found = false;
            for (int x = min_x; x <= max_x; x += 2) {
                if (qAlpha(row[x]) > 25) {
                    max_y = y;
                    found = true;
                    break;
                }
            }
            if (found) break;
        }
        out_bottom_margin = static_cast<float>(h - 1 - max_y);
        const double nx = std::clamp(static_cast<double>(min_x) / w, 0.0, 0.9);
        const double ny = std::clamp(static_cast<double>(min_y) / h, 0.0, 0.9);
        const double nr = std::clamp(static_cast<double>(max_x + 1) / w, nx + 0.05, 1.0);
        const double nb = std::clamp(static_cast<double>(max_y + 1) / h, ny + 0.05, 1.0);
        out_content_box = QRectF(nx, ny, nr - nx, nb - ny);
    }
}

const QImage& SpriteRenderer::Frame::for_display(int width, int height) {
    if (width <= 0 || height <= 0 || (width >= image.width() && height >= image.height())) {
        return image;
    }
    const int clamped_w = std::min(width, image.width());
    const int clamped_h = std::min(height, image.height());
    for (auto it = scaled_cache.begin(); it != scaled_cache.end(); ++it) {
        if (it->width == clamped_w && it->height == clamped_h && !it->image.isNull()) {
            if (it != scaled_cache.begin()) {
                std::rotate(scaled_cache.begin(), it, it + 1);
            }
            return scaled_cache.front().image;
        }
    }
    constexpr size_t max_entries = 4;
    QImage scaled = downscale_sprite_hq(image, clamped_w, clamped_h);
    if (scaled.isNull()) {
        return image;
    }
    if (scaled_cache.size() >= max_entries) {
        scaled_cache.pop_back();
    }
    scaled_cache.insert(scaled_cache.begin(), ScaledEntry{clamped_w, clamped_h, std::move(scaled)});
    return scaled_cache.front().image;
}

void SpriteRenderer::draw_star(QPainter& painter, float cx, float cy, float r_outer, float r_inner,
                               float r, float g, float b, float a, int points) {
    constexpr double PI = 3.14159265358979323846;
    QPainterPath path;
    for (int i = 0; i < points * 2; ++i) {
        const double angle = i * PI / points - PI / 2.0;
        const double rad = (i % 2 == 0) ? r_outer : r_inner;
        const double px = cx + std::cos(angle) * rad;
        const double py = cy + std::sin(angle) * rad;
        if (i == 0) path.moveTo(px, py);
        else path.lineTo(px, py);
    }
    path.closeSubpath();
    painter.save();
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor::fromRgbF(r, g, b, a));
    painter.drawPath(path);
    painter.restore();
}

void SpriteRenderer::draw(
    QPainter& painter,
    float cx,
    float cy,
    PetState state,
    float t,
    int walk_direction,
    float walk_phase,
    float pet_factor,
    float blink_factor,
    float scale,
    float drag_angle
) {
    (void)pet_factor;
    (void)blink_factor;
    auto it = frames_.find(sprite_state_key(state, walk_direction));
    if (it == frames_.end() && state == PetState::WALK) it = frames_.find("walk");
    const auto idle = frames_.find("idle");
    if (it == frames_.end()) it = idle;
    if (it == frames_.end()) return;

    auto& anim_frames = it->second;
    size_t idx = 0;
    if (state == PetState::IDLE) {
        idx = 0;
    } else if (state == PetState::WALK) {
        idx = static_cast<size_t>(walk_phase * anim_frames.size()) % anim_frames.size();
    } else if (state == PetState::TASK_COMPLETE) {
        idx = std::min(static_cast<size_t>(t / frame_duration_), anim_frames.size() - 1);
    } else {
        idx = static_cast<size_t>(t / frame_duration_) % anim_frames.size();
    }

    if (!anim_frames[idx].load()) {
        if (idle == frames_.end()) return;
        it = idle;
        idx = 0;
        if (!it->second[idx].load()) return;
    }
    auto& frame = it->second[idx];
    const int orig_w = frame.image.width();
    const int orig_h = frame.image.height();

    const float max_dim = 270.0f * scale;
    const float fit_scale = std::min(max_dim / std::max(1, orig_w), max_dim / std::max(1, orig_h));
    const int draw_w = std::max(16, static_cast<int>(orig_w * fit_scale));
    const int draw_h = std::max(16, static_cast<int>(orig_h * fit_scale));

    float bob_y = 0.0f;
    float tilt_angle = 0.0f;
    constexpr double PI = 3.14159265358979323846;

    if (state == PetState::IDLE) {
        bob_y = std::sin(t * 2.2f) * 2.8f * scale;
        tilt_angle = std::sin(t * 1.6f) * 0.025f;
    } else if (state == PetState::WALK) {
        bob_y = std::abs(std::sin(walk_phase * PI)) * -9.0f * scale;
        tilt_angle = std::sin(walk_phase * PI) * (walk_direction < 0 ? -0.065f : 0.065f);
    } else if (state == PetState::DRAG) {
        tilt_angle = drag_angle;
        bob_y = std::sin(t * 6.0f) * 1.5f * scale;
    } else if (state == PetState::FALL) {
        tilt_angle = drag_angle * 0.4f;
        bob_y = std::sin(t * 10.0f) * 2.0f * scale;
    } else if (state == PetState::BOUNCE) {
        bob_y = std::sin(t * 15.0f) * 8.0f * scale;
    } else if (state == PetState::PETTED) {
        bob_y = std::abs(std::sin(t * 12.0f)) * -8.0f * scale;
    } else if (state == PetState::THINKING) {
        bob_y = std::sin(t * 3.5f) * 2.5f * scale;
        tilt_angle = std::sin(t * 2.0f) * 0.025f;
    } else if (state == PetState::READING) {
        bob_y = std::sin(t * 2.0f) * 1.5f * scale;
    } else if (state == PetState::WORKING) {
        bob_y = std::sin(t * 12.0f) * 2.0f * scale;
    } else if (state == PetState::NOTIFY) {
        bob_y = std::sin(t * 16.0f) * 3.5f * scale;
        tilt_angle = std::sin(t * 10.0f) * 0.03f;
    }

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    // Measure device-pixel scale before applying tilt rotation so sin/cos rounding
    // does not jitter cached dimensions during 60fps idle/walk/drag animation.
    // Note: QPainter::combinedTransform() already includes devicePixelRatioF() in Qt6.
    const QTransform tf = painter.combinedTransform();
    double device_scale_x = std::hypot(tf.m11(), tf.m12());
    double device_scale_y = std::hypot(tf.m21(), tf.m22());
    if (device_scale_x <= 0.0 || device_scale_y <= 0.0) {
        const double dpr = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;
        device_scale_x = device_scale_y = std::max(1.0, dpr);
    }
    const int target_px_w = std::max(1, static_cast<int>(std::lround(draw_w * device_scale_x)));
    const int target_px_h = std::max(1, static_cast<int>(std::lround(draw_h * device_scale_y)));

    const float draw_x = cx - draw_w / 2.0f;
    const float draw_y = (cy - draw_h / 2.0f) + bob_y;

    if (std::abs(tilt_angle) > 1e-4f) {
        const float pivot_x = cx;
        float pivot_y = 0.0f;
        if (state == PetState::DRAG || state == PetState::FALL) {
            pivot_y = (cy - draw_h / 2.0f) + (15.0f * scale) + bob_y;
        } else {
            const float bottom_margin_px = frame.bottom_margin * fit_scale;
            pivot_y = (cy + draw_h / 2.0f) - bottom_margin_px + bob_y;
        }
        painter.translate(pivot_x, pivot_y);
        painter.rotate(tilt_angle * 180.0 / PI);
        painter.translate(-pivot_x, -pivot_y);
    }

    const QImage& display = frame.for_display(target_px_w, target_px_h);
    painter.drawImage(QRectF(draw_x, draw_y, draw_w, draw_h), display);

    const bool is_fallback = (it == idle);
    if (is_fallback && (state == PetState::THINKING || state == PetState::READING ||
                        state == PetState::WORKING || state == PetState::NOTIFY)) {
        auto [r, g, b] = accent_color_;
        if (state == PetState::THINKING) {
            const float spark_y = draw_y - 15.0f * scale + std::sin(t * 4.0f) * 6.0f * scale;
            draw_star(painter, cx + 45.0f * scale, spark_y, 16.0f * scale, 6.0f * scale, r, g, b, 0.9f, 4);
        } else if (state == PetState::READING) {
            const float doc_y = draw_y + draw_h * 0.45f + std::sin(t * 3.0f) * 4.0f * scale;
            painter.save();
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(QColor::fromRgbF(r, g, b, 0.85), 2.0 * scale));
            painter.drawRect(QRectF(cx - 30.0f * scale, doc_y, 60.0f * scale, 40.0f * scale));
            painter.restore();
        } else if (state == PetState::WORKING) {
            const float code_y = draw_y + draw_h * 0.4f + std::sin(t * 8.0f) * 3.0f * scale;
            painter.save();
            painter.setPen(QColor::fromRgbF(r, g, b, 0.9));
            QFont font(QStringLiteral("Monospace"));
            font.setBold(true);
            font.setPixelSize(std::max(10, static_cast<int>(18.0f * scale)));
            painter.setFont(font);
            painter.drawText(QPointF(cx - 28.0f * scale, code_y), QStringLiteral("</>"));
            painter.restore();
        } else if (state == PetState::NOTIFY) {
            const float alert_y = draw_y - 15.0f * scale + std::sin(t * 6.0f) * 5.0f * scale;
            painter.save();
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor::fromRgbF(1.0, 0.35, 0.35, 0.95));
            painter.drawEllipse(QPointF(cx + 45.0f * scale, alert_y), 14.0 * scale, 14.0 * scale);
            painter.setPen(Qt::white);
            QFont font(QStringLiteral("Sans"));
            font.setBold(true);
            font.setPixelSize(std::max(10, static_cast<int>(18.0f * scale)));
            painter.setFont(font);
            painter.drawText(QRectF(cx + 31.0f * scale, alert_y - 14.0f * scale, 28.0f * scale, 28.0f * scale),
                             Qt::AlignCenter, QStringLiteral("!"));
            painter.restore();
        }
    }

    painter.restore();
}

} // namespace aigirl

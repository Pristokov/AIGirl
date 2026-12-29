#include "characters/catalog.hpp"
#include "characters/registry.hpp"
#include "characters/sprite.hpp"

#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QRectF>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void verify_premultiplied(const QImage& img, const std::string& label) {
    if (img.isNull()) throw std::runtime_error("Null downscaled image for " + label);
    if (img.format() != QImage::Format_ARGB32_Premultiplied) {
        throw std::runtime_error("Expected ARGB32_Premultiplied format for " + label);
    }
    int semi_transparent = 0;
    int opaque = 0;
    for (int y = 0; y < img.height(); ++y) {
        const auto* row = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < img.width(); ++x) {
            const int a = qAlpha(row[x]);
            const int r = qRed(row[x]);
            const int g = qGreen(row[x]);
            const int b = qBlue(row[x]);
            if (r > a || g > a || b > a) {
                throw std::runtime_error("Premultiplied alpha invariant violated for " + label);
            }
            if (a > 0 && a < 255) ++semi_transparent;
            if (a == 255) ++opaque;
        }
    }
    if (opaque == 0 || semi_transparent == 0) {
        throw std::runtime_error("Expected opaque interior and antialiased edges for " + label);
    }
}

void verify_synthetic_antialiasing() {
    // High-frequency 2px black / 2px white vertical stripes at 512x512.
    // Single-pass bilinear downscaling to 128x128 or 64x64 aliases severely (extreme dark/bright bands),
    // while high-quality prefiltered downscaling converges cleanly to mid-gray (~127.5).
    QImage stripes(512, 512, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < 512; ++y) {
        auto* row = reinterpret_cast<QRgb*>(stripes.scanLine(y));
        for (int x = 0; x < 512; ++x) {
            const int v = ((x / 2) % 2 == 0) ? 255 : 0;
            row[x] = qRgba(v, v, v, 255);
        }
    }

    for (const int target : {128, 64}) {
        const QImage down = aigirl::downscale_sprite_hq(stripes, target, target);
        if (down.width() != target || down.height() != target) {
            throw std::runtime_error("Unexpected downscaled dimensions");
        }
        int min_v = 255;
        int max_v = 0;
        for (int y = 4; y < target - 4; ++y) {
            const auto* row = reinterpret_cast<const QRgb*>(down.constScanLine(y));
            for (int x = 4; x < target - 4; ++x) {
                const int v = qRed(row[x]);
                min_v = std::min(min_v, v);
                max_v = std::max(max_v, v);
            }
        }
        if (min_v < 110 || max_v > 145) {
            throw std::runtime_error("High-frequency aliasing detected in downscale_sprite_hq: range [" +
                                     std::to_string(min_v) + ", " + std::to_string(max_v) + "]");
        }
    }
}

} // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 1;
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }
    QGuiApplication app(argc, argv);
    setenv("AIGIRL_SPRITES_DIR", argv[1], 1);
    try {
        verify_synthetic_antialiasing();

        const auto keys = aigirl::available_characters();
        if (keys.size() != 23) throw std::runtime_error("Expected 23 sprite folders");
        bool verified_dpr_scaling = false;
        for (const auto& key : keys) {
            const auto character = aigirl::get_character(key);
            if (character->get_id() != key) throw std::runtime_error("Incorrect character for " + key);
            aigirl::SpriteCharacter sprite(aigirl::character_sprite_directory(key));
            if (!sprite.has_frames()) throw std::runtime_error("Cannot load idle sprite for " + key);
            const auto dir = aigirl::character_sprite_directory(key);
            if (!std::filesystem::is_regular_file(dir + "/card.png")) {
                throw std::runtime_error("Missing card.png sprite for " + key);
            }
            for (const auto& file : std::filesystem::directory_iterator(dir)) {
                if (file.path().extension() != ".png") continue;
                QImage image(QString::fromStdString(file.path().string()));
                const bool valid = !image.isNull() && image.width() == 1024 &&
                                   image.height() == 1024 && image.hasAlphaChannel();
                if (!valid) throw std::runtime_error("Expected 1024px RGBA sprite " + file.path().string());
            }
            constexpr int width = 760, height = 840;
            QImage surface(width, height, QImage::Format_ARGB32_Premultiplied);
            bool zoomed = false;
            const auto render = [&](auto draw) {
                surface.fill(Qt::transparent);
                QPainter painter(&surface);
                painter.setRenderHint(QPainter::Antialiasing, true);
                painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
                if (zoomed) {
                    painter.translate(190.0, 210.0);
                    painter.scale(2.0, 2.0);
                    painter.translate(-190.0, -280.0);
                }
                draw(painter);
                painter.end();
                const auto* begin = reinterpret_cast<const std::uint32_t*>(surface.constBits());
                return std::vector<std::uint32_t>(begin, begin + width * height);
            };
            const auto draw_pose = [&](aigirl::PetState state, int direction) {
                return render([&](QPainter& painter) {
                    sprite.draw(painter, 190, 280, state, 0.0f, direction);
                });
            };
            for (int i = 0; i <= static_cast<int>(aigirl::PetState::TASK_COMPLETE); ++i) {
                const auto pixels = draw_pose(static_cast<aigirl::PetState>(i), 1);
                if (std::none_of(pixels.begin(), pixels.end(), [](auto color) { return color >> 24; })) {
                    throw std::runtime_error("Invisible sprite for " + key);
                }
            }
            const auto authored_pose = [&](const std::string& pose) {
                const auto path = aigirl::character_sprite_directory(key) + "/" + pose + "_1.png";
                QImage source(QString::fromStdString(path));
                if (source.isNull()) throw std::runtime_error("Missing sprite " + path);
                source = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                return render([&](QPainter& painter) {
                    painter.drawImage(QRectF(55.0, 145.0, 270.0, 270.0), source);
                });
            };
            using aigirl::PetState;
            const auto tilted = render([&](QPainter& painter) {
                sprite.draw(painter, 190, 280, PetState::IDLE, 0.75f);
            });
            if (tilted == draw_pose(PetState::IDLE, 1)) {
                throw std::runtime_error("Idle motion missing for " + key);
            }

            if (!verified_dpr_scaling) {
                verified_dpr_scaling = true;
                const auto idle_path = aigirl::character_sprite_directory(key) + "/idle_1.png";
                QImage source(QString::fromStdString(idle_path));
                source = source.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                verify_premultiplied(aigirl::downscale_sprite_hq(source, 270, 270), key + "@270");
                verify_premultiplied(aigirl::downscale_sprite_hq(source, 71, 104), key + "@card");

                // Verify exact device-pixel targeting across standard & fractional HiDPI scales
                // (regression guard against double-multiplying devicePixelRatioF()).
                for (const double dpr : {1.0, 1.25, 1.5, 2.0}) {
                    const int surf_w = static_cast<int>(std::lround(380.0 * dpr));
                    const int surf_h = static_cast<int>(std::lround(420.0 * dpr));
                    const auto render_dpr = [&](auto draw) {
                        QImage img(surf_w, surf_h, QImage::Format_ARGB32_Premultiplied);
                        img.setDevicePixelRatio(dpr);
                        img.fill(Qt::transparent);
                        QPainter p(&img);
                        p.setRenderHint(QPainter::Antialiasing, true);
                        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
                        draw(p);
                        p.end();
                        const auto* begin = reinterpret_cast<const std::uint32_t*>(img.constBits());
                        return std::vector<std::uint32_t>(begin, begin + surf_w * surf_h);
                    };
                    const auto actual = render_dpr([&](QPainter& p) {
                        sprite.draw(p, 190, 280, PetState::IDLE, 0.0f);
                    });
                    const auto raw_bilinear = render_dpr([&](QPainter& p) {
                        p.drawImage(QRectF(55.0, 145.0, 270.0, 270.0), source);
                    });
                    const int expected_px = static_cast<int>(std::lround(270.0 * dpr));
                    const QImage expected_scaled = aigirl::downscale_sprite_hq(source, expected_px, expected_px);
                    const auto expected = render_dpr([&](QPainter& p) {
                        p.drawImage(QRectF(55.0, 145.0, 270.0, 270.0), expected_scaled);
                    });
                    if (actual == raw_bilinear) {
                        throw std::runtime_error("SpriteRenderer bypassed smooth downscaling at dpr=" + std::to_string(dpr));
                    }
                    if (actual != expected) {
                        throw std::runtime_error("SpriteRenderer target pixel size mismatch at dpr=" + std::to_string(dpr));
                    }
                }
            }

            // Zoom the pose past 1024 device pixels (270 * 2.0 * 2.0 = 1080) and verify
            // full-resolution pose & orientation fidelity after using the antialiased cache.
            surface.setDevicePixelRatio(2.0);
            zoomed = true;
            const auto has_pose = [&](const std::string& pose) {
                return std::filesystem::is_regular_file(dir + "/" + pose + "_1.png");
            };
            if ((has_pose("walk_left") && draw_pose(PetState::WALK, -1) != authored_pose("walk_left")) ||
                (has_pose("walk_right") && draw_pose(PetState::WALK, 1) != authored_pose("walk_right")) ||
                (has_pose("task_complete") && draw_pose(PetState::TASK_COMPLETE, -1) != authored_pose("task_complete")) ||
                draw_pose(PetState::IDLE, -1) != draw_pose(PetState::IDLE, 1)) {
                throw std::runtime_error("Sprite pose or orientation differs from the original for " + key);
            }
        }
        std::cout << "Loaded and rendered all states for " << keys.size() << " merged characters\n";
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

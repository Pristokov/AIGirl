#include "theme_manager.hpp"
#include "characters/catalog.hpp"

#include <QColor>
#include <QImage>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <stdexcept>
#include <thread>
#include <unistd.h>

using namespace aigirl;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

void check(bool value, const char* why) {
    if (!value) throw std::runtime_error(why);
}

void verify(const Palette& p) {
    for (auto background : {Token::Background, Token::Sidebar, Token::Surface, Token::SurfaceHover,
                            Token::GradientStart, Token::GradientEnd}) {
        for (auto text : {p[Token::TextPrimary], p[Token::TextSecondary], p[Token::AccentSecondary],
                          success_color, warning_color, error_color}) {
            const auto render = *parse_color(color_hex(text));
            const auto surface = *parse_color(color_hex(p[background]));
            check(contrast(render, surface) >= 4.5, "WCAG AA for text");
        }
        check(contrast(p[Token::Accent], p[background]) >= 3, "Interactive accent contrast");
    }
    for (auto accent : {Token::Accent, Token::AccentHover, Token::AccentSecondary}) {
        check(contrast(p[Token::TextOnAccent], p[accent]) >= 4.5, "Accent button text contrast");
    }
}

struct Temporary {
    fs::path path;
    Temporary() {
        std::string tmpl = (fs::temp_directory_path() / "aigirl-palette-test-XXXXXX").string();
        if (!mkdtemp(tmpl.data())) throw std::runtime_error("temp directory");
        path = tmpl;
    }
    ~Temporary() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

void wait_for(ThemeManager& manager, const std::string& id) {
    for (int i = 0; i < 200; ++i) {
        manager.tick(10 + i * 0.015, false);
        if (manager.analysis(id) && !manager.analysis_pending(id)) return;
        std::this_thread::sleep_for(15ms);
    }
    throw std::runtime_error("No background analysis result");
}

int main(int argc, char** argv) {
    try {
        check(argc == 3, "sprite and theme paths required");
        setenv("AIGIRL_SPRITES_DIR", argv[1], 1);
        unsetenv("AIGIRL_NO_CONFIG");
        Temporary temp;
        nlohmann::json data = nlohmann::json::array();
        std::set<std::string> accented;
        auto infos = list_character_infos();
        check(infos.size() >= 11, "all shipped sprite packs are available");
        Palette previous = neutral_palette();
        for (const auto& info : infos) {
            const auto path = sprite_frame_path(character_sprite_directory(info.key), "idle");
            QImage image(QString::fromStdString(path.string()));
            const auto analysis = analyze_sprite(image);
            check(analysis.candidates.size() >= 5 && analysis.candidates.size() <= 8,
                  "original sprite has five to eight candidates");
            const auto palette = generate_palette(analysis.draft);
            verify(palette);
            for (double phase : {0.1, 0.3, 0.5, 0.75, 0.9}) {
                verify(interpolate_palette(previous, palette, phase));
            }
            previous = palette;
            auto tokens = nlohmann::json::object();
            for (size_t i = 0; i < token_names.size(); ++i) tokens[token_names[i]] = color_hex(palette.colors[i]);
            accented.insert(color_hex(palette[Token::Accent]));
            data.push_back({{"id", info.key}, {"candidates", analysis.candidates.size()}, {"colors", std::move(tokens)}});
        }
        check(accented.size() >= 10, "distinct accent colors across original packs");
        check(color_hex(*parse_color("rgb(240, 163, 111)")) == "#F0A36F", "RGB input");
        check(color_hex(*parse_color("hsl(0, 100%, 50%)")) == "#FF0000", "HSL input");
        check(!parse_color("rgb(300,0,0)") && !parse_color("#12x778"), "Invalid editor input");
        const auto color = Color{0.55, 0.37, 0.82};
        check(contrast(color, from_oklch(to_oklch(color))) < 1.00001, "OKLCH round trip");
        PaletteDraft extreme;
        for (const auto token : {Token::Surface, Token::GradientStart, Token::Background, Token::TextOnAccent}) {
            extreme.overrides[token] = {1, 1, 1};
        }
        extreme.overrides[Token::TextSecondary] = {0.4, 0.4, 0.4};
        extreme.overrides[Token::Accent] = {0.04, 0.04, 0.04};
        verify(generate_palette(extreme));

        QImage transparent(24, 24, QImage::Format_RGBA8888);
        transparent.fill(QColor(0xff, 0x00, 0x00, 0x55));
        check(analyze_sprite(transparent).candidates.empty(), "Near-transparent saturated pixels ignored");
        transparent.fill(QColor(0x15, 0x15, 0x15, 0xff));
        check(analyze_sprite(transparent).candidates.empty(), "Black contours ignored");

        const auto save = temp.path / "export.json";
        check(export_palette(save, extreme), "export palette");
        const auto reimport = import_palette(save);
        check(reimport && draft_to_json(*reimport) == draft_to_json(extreme), "import round trip");
        {
            ThemeManager themes(temp.path, argv[2]);
            themes.select_character("6.2-sol");
            themes.tick(1, false);
            check(color_hex(themes.palette()[Token::Accent]) == "#F0A36F", "authored Sol theme");
            verify(themes.palette());
            verify(themes.character_palette("6.2-astra"));
            verify(themes.character_palette("4-hydrogen"));
            check(themes.save_custom("6.2-sol", extreme), "save character palette");
            themes.tick(2, false);
            check(themes.palette() != themes.character_palette("6.2-astra"), "manual overrides author palette");
            AppearanceConfig fixed;
            fixed.mode = ThemeMode::Fixed;
            fixed.fixed_character = "6.2-astra";
            themes.set_appearance(fixed);
            themes.tick(3, true);
            themes.tick(3.2, true);
            check(themes.palette() != themes.character_palette("6.2-astra"), "interpolated theme");
            verify(themes.palette());
            themes.tick(3.41, true);
            check(themes.palette() == themes.character_palette("6.2-astra"), "fixed theme takes priority");
            themes.preview_character("4-hydrogen");
            themes.tick(4, false);
            check(themes.theme_character() == "4-hydrogen", "explicit preview uses the character theme");
            themes.preview_character("");
            themes.tick(5, false);
            check(themes.theme_character() == "6.2-astra", "exit preview restores fixed theme");
            themes.select_character("5.6-terra");
            wait_for(themes, "5.6-terra");
            check(!themes.analysis("5.6-terra")->hash.empty(), "hash recorded for image");
            check(fs::is_regular_file(temp.path / "palette-cache.json"), "written cache");
        }
        {
            ThemeManager themes(temp.path, argv[2]);
            check(themes.has_custom("6.2-sol"), "manual palette survives restart");
            check(themes.save_custom("6.2-sol", std::nullopt), "restore original theme");
            check(color_hex(themes.character_palette("6.2-sol")[Token::Accent]) == "#F0A36F", "original restored");
            themes.select_character("missing-pack");
            wait_for(themes, "missing-pack");
            check(themes.palette() == neutral_palette(), "unreadable sprite has neutral fallback");
        }
        const auto new_sprites = temp.path / "custom-sprites";
        const auto folder = new_sprites / "new-character";
        fs::create_directories(folder);
        setenv("AIGIRL_SPRITES_DIR", new_sprites.c_str(), 1);
        QImage replacement(30, 30, QImage::Format_RGBA8888);
        const auto replacement_path = folder / "idle_1.png";
        replacement.fill(QColor(0xc8, 0x48, 0x80, 0xff));
        check(replacement.save(QString::fromStdString(replacement_path.string()), "PNG"), "Fixture image");
        std::string first_hash;
        {
            ThemeManager themes(temp.path, argv[2]);
            themes.select_character("new-character");
            wait_for(themes, "new-character");
            first_hash = themes.analysis("new-character")->hash;
            check(!first_hash.empty() && themes.palette() != neutral_palette(), "Unregistered sprite generated directly");
        }
        replacement.fill(QColor(0x3d, 0xa0, 0x69, 0xff));
        check(replacement.save(QString::fromStdString(replacement_path.string()), "PNG"), "Changed sprite fixture");
        {
            ThemeManager themes(temp.path, argv[2]);
            themes.select_character("new-character");
            wait_for(themes, "new-character");
            check(themes.analysis("new-character")->hash != first_hash, "Cache invalidated by original image hash");
        }
        std::cout << data.dump() << '\n';
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

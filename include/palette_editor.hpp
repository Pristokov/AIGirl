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
#include <functional>
#include <map>
#include <optional>
#include <string>

#include <QImage>
#include <QPointer>

#include "panel_ui.hpp"
#include "theme_manager.hpp"

class QFileDialog;
class QGridLayout;

namespace aigirl {

class PaletteEditor {
public:
    PaletteEditor(ThemeManager& themes, const std::function<void()>& applied);
    ~PaletteEditor();

    QWidget* widget() const { return root_; }
    void select_character(const std::string& id);
    void set_compact(bool value);
    bool has_selection() const { return !key_.empty(); }
    void refresh();
    void close_file_dialog();

private:
    ThemeManager& themes_;
    std::function<void()> applied_;
    QFrame* root_{};
    QFrame* workspace_{};
    QComboBox* characters_{};
    QComboBox* target_{};
    QComboBox* format_{};
    QLineEdit* entry_{};
    panel::ValueSlider* hue_{};
    panel::CanvasWidget* picker_{};
    panel::CanvasWidget* portrait_{};
    QWidget* candidates_{};
    QGridLayout* candidates_grid_{};
    QLabel* status_{};
    panel::CanvasWidget* preview_{};
    QPushButton* eye_{};
    std::array<panel::ValueSlider*, 4> adjustments_{};
    std::array<QLabel*, token_names.size()> token_labels_{};
    QFrame* path_row_{};
    QLineEdit* path_entry_{};
    QPushButton* path_action_{};
    QPointer<QFileDialog> file_dialog_;
    QImage original_;
    QImage original_rgba_;
    QImage picker_cache_;
    int picker_cache_hue_{-1};
    std::string key_, shown_hash_;
    std::filesystem::path confirm_export_;
    PaletteDraft draft_;
    std::map<std::string, std::pair<PaletteDraft, bool>> unsaved_;
    Palette palette_{neutral_palette()};
    std::optional<Token> token_;
    bool secondary_{}, updating_{}, edited_{}, restore_{}, auto_pending_{}, exporting_{};

    void load_character(const std::string& id);
    void sync();
    void update_preview();
    void set_color(Color color);
    Color color_at_target() const;
    void update_candidates();
    void show_file_controls(bool exporting);
    void run_file_action(bool allow_overwrite = false);
    void choose_file();
    void message(const std::string& text, bool error = false);
    void draw_picker(QPainter& painter, QWidget* widget);
    void draw_preview(QPainter& painter, QWidget* widget);
    void pick_from_sprite(double x, double y);
};

} // namespace aigirl

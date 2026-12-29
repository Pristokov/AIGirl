// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <QImage>
#include <QPointer>

#include "characters/catalog.hpp"
#include "hyprland.hpp"
#include "palette_editor.hpp"
#include "panel_ui.hpp"

class QFileDialog;
class QGraphicsOpacityEffect;
class QGridLayout;
class QPlainTextEdit;
class QProgressBar;
class QScrollArea;
class QStackedWidget;

namespace aigirl {

class PetWindow;

class WelcomeWindow {
public:
    explicit WelcomeWindow(PetWindow* pet);
    ~WelcomeWindow();

    void show();
    void hide(bool animated = true);
    bool is_visible() const;
    QWidget* window_widget() const { return win_; }
    void refresh();
    void advance(double now);
    bool select_page(std::string_view page);
    void open_diagnostics();
    nlohmann::json status() const;

private:
    struct GalleryCard {
        CharacterInfo info;
        QFrame* frame{};
        panel::CanvasWidget* portrait{};
        QLabel* status{};
        bool hovered{};
        bool visible{true};
    };
    struct Quota {
        QFrame* row{};
        panel::CanvasWidget* ring{};
        QLabel* name{};
        QLabel* reset{};
        QProgressBar* bar{};
        double shown{-1};
        double target{-1};
    };

    PetWindow* pet_;
    QWidget* win_{};
    QFrame* panel_{};
    QGraphicsOpacityEffect* panel_opacity_effect_{};
    QFrame* rail_{};
    QStackedWidget* stack_{};
    QLabel* heading_{};
    panel::PanelButton* update_header_btn_{};
    QLabel* monitor_label_{};
    QWidget* monitor_dot_{};
    std::array<panel::PanelButton*, 5> nav_{};
    std::array<QLabel*, 5> nav_text_{};
    panel::PanelButton* bug_report_btn_{};
    QLabel* bug_report_text_{};
    Palette last_css_{};
    std::optional<Palette> last_css_secondary_;
    AppearanceConfig last_appearance_;
    bool layer_{}, updating_{}, closing_{}, style_initialized_{};
    double visibility_{}, fade_from_{}, fade_started_{}, last_frame_{}, last_css_at_{}, last_refresh_{}, success_until_{};
    int width_{920}, height_{590}, monitor_id_{-1}, gallery_cols_{3};
    std::string page_{"home"}, preview_key_, preview_pose_{"idle"}, gallery_query_, gallery_targets_key_;
    bool preview_states_open_{false};
    std::optional<ModelFamily> gallery_family_;
    int gallery_scroll_{0};
    std::string last_task_, last_session_, last_diagnostics_snapshot_;
    panel::SpriteArt art_;
    std::unique_ptr<PaletteEditor> editor_;

    QFrame* home_columns_{};
    QFrame* usage_card_{};
    panel::CanvasWidget* hero_scene_{};
    panel::CanvasWidget* hero_art_{};
    QLabel* hero_name_{};
    QLabel* hero_second_name_{};
    panel::PanelButton* hero_second_opener_{};
    QLabel* hero_sep_{};
    QLabel* hero_third_name_{};
    panel::PanelButton* hero_third_opener_{};
    QLabel* hero_sep2_{};
    QLabel* hero_model_{};
    QLabel* hero_status_{};
    panel::ToggleSwitch* auto_character_{};
    QLabel* workspace_{};
    QLabel* bound_window_{};
    QLabel* workspace_tracking_{};
    QWidget* quota_section_{};
    QLabel* quota_empty_{};
    panel::PanelButton* claude_hook_btn_{};
    std::string claude_hook_error_;
    QLabel* provider_name_{};
    panel::CanvasWidget* provider_icon_{};
    int provider_icon_index_{0};
    QFrame* model_row_{};
    QFrame* effort_row_{};
    QFrame* status_row_{};
    QLabel* effort_{};
    struct SecondaryRow {
        QFrame* box{};
        QLabel* title{};
        QLabel* model{};
        QLabel* status{};
    };
    std::array<SecondaryRow, 2> secondary_rows_{};
    panel::PanelPopup* character_menu_{};
    panel::PanelPopup* provider_menu_{};
    panel::PanelButton* attach_{};
    std::optional<EnvKind> character_menu_target_;
    std::vector<std::pair<std::string, panel::PanelButton*>> character_items_;
    std::array<Quota, 4> quotas_{};
    std::array<QLabel*, 4> provider_state_{};
    std::array<panel::ToggleSwitch*, 4> provider_switch_{};

    QStackedWidget* gallery_stack_{};
    QScrollArea* gallery_scroller_{};
    QScrollArea* detail_scroller_{};
    QWidget* gallery_{};
    QGridLayout* gallery_grid_{};
    QLabel* gallery_empty_{};
    QFrame* gallery_toolbar_{};
    QLineEdit* gallery_search_{};
    QComboBox* gallery_target_combo_{};
    std::array<panel::PanelButton*, model_families.size() + 1> filters_{};
    std::vector<GalleryCard> gallery_cards_;

    QFrame* detail_columns_{};
    panel::CanvasWidget* detail_scene_{};
    panel::CanvasWidget* detail_art_{};
    QLabel* detail_scene_title_{};
    panel::PanelPopup* detail_character_menu_{};
    std::vector<std::pair<std::string, panel::PanelButton*>> detail_character_items_;
    panel::PanelButton* detail_back_btn_{};
    QFrame* detail_card_{};
    QStackedWidget* detail_right_stack_{};
    panel::CanvasWidget* detail_dev_logo_{};
    QString detail_dev_icon_key_;
    QLabel* detail_model_name_{};
    QLabel* detail_developer_{};
    QLabel* detail_description_{};
    QLabel* detail_release_date_{};
    QLabel* detail_class_{};
    QLabel* detail_specialization_{};
    QWidget* detail_strengths_box_{};
    panel::FlowLayout* detail_strengths_layout_{};
    panel::PanelButton* detail_states_btn_{};
    QLabel* detail_states_count_{};
    QLabel* detail_active_pose_{};
    QWidget* detail_poses_box_{};
    QGridLayout* detail_poses_grid_{};
    std::vector<std::pair<std::string, panel::PanelButton*>> detail_pose_buttons_;

    QScrollArea* connections_scroller_{};
    std::array<QLabel*, 6> connection_state_{};
    std::array<panel::ToggleSwitch*, 6> connection_switch_{};
    std::array<panel::PanelButton*, 6> connection_dir_btn_{};
    std::array<panel::PanelButton*, 6> connection_dir_reset_{};
    QLabel* claude_hook_state_{};
    panel::PanelButton* claude_hook_conn_btn_{};
    QPointer<QFileDialog> dir_dialog_;
    QComboBox* binding_combo_{};
    QComboBox* window_combo_{};
    QComboBox* window_env_{};
    QLineEdit* workspace_entry_{};
    QComboBox* session_combo_{};
    panel::ToggleSwitch* follow_monitor_{};
    QFrame* diagnostics_{};
    QPlainTextEdit* diagnostics_view_{};
    std::vector<HyprWindowInfo> windows_;
    std::vector<std::pair<std::string, std::string>> session_items_;

    QComboBox* mode_combo_{};
    QComboBox* fixed_combo_{};
    QComboBox* limits_combo_{};
    panel::ToggleSwitch* sound_{};
    panel::ToggleSwitch* wander_{};
    panel::ToggleSwitch* on_start_{};
    panel::ToggleSwitch* autostart_{};
    panel::ToggleSwitch* stay_running_{};
    panel::ToggleSwitch* layer_setting_{};
    panel::ToggleSwitch* auto_update_switch_{};
    QLabel* update_status_{};
    QProgressBar* update_progress_{};
    panel::PanelButton* update_check_btn_{};
    panel::PanelButton* update_install_btn_{};
    QComboBox* mascot_mode_combo_{};
    QComboBox* monitor_combo_{};
    std::string monitor_combo_sig_;
    std::vector<std::function<void(const AppearanceConfig&)>> appearance_widgets_;

    void build();
    QWidget* build_home();
    QWidget* build_character_menu();
    QWidget* build_detail_character_menu();
    QWidget* build_provider_menu();
    QWidget* build_gallery();
    QWidget* build_connections();
    QWidget* build_appearance();
    QWidget* build_settings();
    void update_monitor();
    void apply_panel_opacity();
    void relayout_gallery();
    void finish_hide();
    void frame(double now);
    void update_css(double now, bool force = false);
    void refresh_home();
    void refresh_connections();
    void refresh_appearance();
    void filter_gallery();
    void refresh_gallery();
    void refresh_settings();
    void refresh_update_controls();
    void refresh_window_list();
    void apply_window_binding();
    void toggle_provider(int provider_idx, bool enabled);
    void toggle_environment(EnvKind env, bool enabled);
    void choose_source_dir(EnvKind env);
    void close_dir_dialog();
    void preview_character(const std::string& id, bool keep_states_mode = false);
    void open_state_viewer();
    void close_state_viewer();
    void set_preview_pose(const std::string& pose);
    void clear_preview();
    void paint_ambient_scene(QPainter& painter, QWidget* widget, const Palette& primary,
                             const std::optional<Palette>& secondary, bool is_thinking, double success_until);
    void paint_hero_ambient(QPainter& painter, QWidget* widget);
    void paint_hero_sprite(QPainter& painter, QWidget* widget);
    void paint_detail_ambient(QPainter& painter, QWidget* widget);
    void paint_detail_sprite(QPainter& painter, QWidget* widget);
    void paint_detail_dev_logo(QPainter& painter, QWidget* widget);
    void paint_quota(QPainter& painter, QWidget* widget, const Quota& quota, size_t index);
    void paint_gallery(QPainter& painter, QWidget* widget, const std::string& id, const std::string& pose, bool preview);
    std::string tracking(EnvKind env) const;
};

} // namespace aigirl

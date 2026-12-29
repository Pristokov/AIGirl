// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "welcome_window.hpp"
#include "updater.hpp"
#include "window.hpp"
#include "platform.hpp"
#ifdef __APPLE__
#include "platform/macos/macos_overlay.hpp"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>

#include <QAbstractButton>
#include <QCloseEvent>
#include <QDesktopServices>
#include <QGraphicsOpacityEffect>
#include <QGuiApplication>
#include <QIcon>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QProgressBar>
#include <QScreen>
#include <QStackedWidget>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>

namespace aigirl {
namespace {

using namespace panel;

struct Page {
    const char* id;
    const char* title;
    const char* icon;
};
constexpr std::array pages{
    Page{"home", "Главная", "home"},
    Page{"characters", "Персонажи", "gallery"},
    Page{"connections", "Подключения", "plug"},
    Page{"appearance", "Внешний вид", "palette"},
    Page{"settings", "Настройки", "settings"},
};

double monotonic() {
    using clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}

class WelcomeRootWidget : public QWidget {
public:
    std::function<void()> on_close;
    std::function<void()> on_escape;

    explicit WelcomeRootWidget(QWidget* parent = nullptr)
        : QWidget(parent, Qt::Window | Qt::FramelessWindowHint) {
        setAttribute(Qt::WA_TranslucentBackground, true);
    }

protected:
    void closeEvent(QCloseEvent* event) override {
        if (on_close) on_close();
        event->ignore();
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Escape) {
            if (on_escape) on_escape();
            event->accept();
            return;
        }
        QWidget::keyPressEvent(event);
    }
};

class DraggableHeader : public QFrame {
public:
    explicit DraggableHeader(QWidget* parent = nullptr) : QFrame(parent) {
        setFrameShape(QFrame::NoFrame);
        setAttribute(Qt::WA_StyledBackground, true);
    }

protected:
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) {
            QWidget* hit = childAt(event->pos());
            bool on_button = false;
            for (QWidget* cur = hit; cur && cur != this; cur = cur->parentWidget()) {
                if (qobject_cast<QAbstractButton*>(cur)) {
                    on_button = true;
                    break;
                }
            }
            if (!on_button) {
                if (QWindow* handle = window() ? window()->windowHandle() : nullptr) {
                    if (handle->startSystemMove()) {
                        event->accept();
                        return;
                    }
                }
            }
        }
        QFrame::mousePressEvent(event);
    }
};

} // namespace

WelcomeWindow::WelcomeWindow(PetWindow* pet) : pet_(pet) {}

WelcomeWindow::~WelcomeWindow() {
    close_dir_dialog();
    if (editor_) editor_->close_file_dialog();
    delete win_;
    win_ = nullptr;
}

void WelcomeWindow::build() {
    if (win_) return;
    auto* root = new WelcomeRootWidget();
    root->setWindowTitle(QStringLiteral("AIGirl Companion"));
    if (const auto icon_path = resolve_app_icon_path(); !icon_path.empty()) {
        root->setWindowIcon(QIcon(QString::fromStdString(path_utf8(icon_path))));
    } else {
        root->setWindowIcon(QIcon::fromTheme(QStringLiteral("aigirl")));
    }
    layer_ = false;
    root->on_close = [this] { hide(); };
    root->on_escape = [this] {
        for (auto* popup : {character_menu_, detail_character_menu_, provider_menu_}) {
            if (popup && popup->isVisible()) {
                popup->hide();
                return;
            }
        }
        if (preview_states_open_) close_state_viewer();
        else if (!preview_key_.empty()) clear_preview();
        else hide();
    };
    win_ = root;

    auto* root_layout = new QVBoxLayout(win_);
    root_layout->setContentsMargins(0, 0, 0, 0);
    root_layout->setSpacing(0);

    panel_ = box(Qt::Vertical, 0);
    style(panel_, "aigirl-panel");
    panel_opacity_effect_ = new QGraphicsOpacityEffect(panel_);
    panel_opacity_effect_->setOpacity(1.0);
    panel_opacity_effect_->setEnabled(false);
    panel_->setGraphicsEffect(panel_opacity_effect_);
    root_layout->addWidget(panel_);

    auto* header = new DraggableHeader();
    style(header, "topbar");
    auto* header_layout = new QHBoxLayout(header);
    header_layout->setContentsMargins(20, 8, 12, 8);
    header_layout->setSpacing(10);

    auto* brand_box = box(Qt::Horizontal, 8);
    auto* brand = label("AIGirl", "brand", false);
    brand->setToolTip(QStringLiteral("AIGirl " AIGIRL_VERSION));
    auto* version = label(AIGIRL_VERSION, "version-badge", false);
    version->setToolTip(QStringLiteral("Версия приложения: " AIGIRL_VERSION));
    add(brand_box, brand, false, Qt::AlignVCenter);
    add(brand_box, version, false, Qt::AlignVCenter);
    header_layout->addWidget(brand_box, 0, Qt::AlignVCenter);
    header_layout->addSpacing(6);

    heading_ = label("", "section");
    header_layout->addWidget(heading_, 1, Qt::AlignVCenter);

    monitor_dot_ = icon("dot", 14);
    monitor_label_ = label("", "muted");
    header_layout->addWidget(monitor_dot_, 0, Qt::AlignVCenter);
    header_layout->addWidget(monitor_label_, 0, Qt::AlignVCenter);

    update_header_btn_ = button("Обновить", "download", "primary");
    update_header_btn_->setToolTip(QStringLiteral("Скачать и установить новую версию AIGirl"));
    update_header_btn_->hide();
    click(update_header_btn_, [this] {
        if (auto* upd = pet_->get_updater()) {
            upd->download_and_install();
        }
    });
    header_layout->addWidget(update_header_btn_, 0, Qt::AlignVCenter);

    auto* demo = button("Демо", "play", "quiet");
    demo->setToolTip(QStringLiteral("Воспроизвести демонстрацию маскота"));
    click(demo, [this] {
        hide(false);
        pet_->start_demo();
    });
    demo->hide();
    header_layout->addWidget(demo, 0, Qt::AlignVCenter);

    auto* sep = separator(Qt::Vertical);
    sep->setFixedHeight(22);
    header_layout->addWidget(sep, 0, Qt::AlignVCenter);

    auto* close_btn = button(nullptr, "close", "quiet");
    close_btn->setToolTip(QStringLiteral("Свернуть к маскоту · Esc"));
    close_btn->setAccessibleName(QStringLiteral("Свернуть к маскоту"));
    click(close_btn, [this] { hide(); });
    header_layout->addWidget(close_btn, 0, Qt::AlignVCenter);
    add(panel_, header);

    auto* body = box(Qt::Horizontal, 0);
    add(panel_, body, true);

    rail_ = box(Qt::Vertical, 3);
    if (auto* rl = rail_->layout()) rl->setContentsMargins(7, 10, 7, 10);
    style(rail_, "rail");
    add(body, rail_);
    for (size_t i = 0; i < pages.size(); ++i) {
        auto* nav = button(nullptr, pages[i].icon, "nav");
        nav_text_[i] = label(pages[i].title, nullptr, false);
        nav_text_[i]->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        add(nav, nav_text_[i], true, Qt::AlignVCenter);
        nav->setAccessibleName(QString::fromUtf8(pages[i].title));
        nav->setToolTip(QString::fromUtf8(pages[i].title));
        nav_[i] = nav;
        click(nav, [this, id = pages[i].id] { select_page(id); });
        add(rail_, nav);
    }
    if (auto* rl = dynamic_cast<QVBoxLayout*>(rail_->layout())) {
        rl->addStretch(1);
    }

    bug_report_btn_ = button(nullptr, "bug", "nav");
    bug_report_text_ = label("Нашел ошибку?", nullptr, false);
    bug_report_text_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    add(bug_report_btn_, bug_report_text_, true, Qt::AlignVCenter);
    bug_report_btn_->setAccessibleName(QStringLiteral("Нашел ошибку?"));
    bug_report_btn_->setToolTip(QStringLiteral("Сообщить об ошибке в Telegram (@aigrldebug_bot)"));
    click(bug_report_btn_, [] {
        QDesktopServices::openUrl(QUrl(QStringLiteral("https://t.me/aigrldebug_bot")));
    });
    add(rail_, bug_report_btn_);

    stack_ = new QStackedWidget();
    for (size_t i = 0; i < pages.size(); ++i) {
        QWidget* page = nullptr;
        switch (i) {
            case 0: page = build_home(); break;
            case 1: page = build_gallery(); break;
            case 2: page = build_connections(); break;
            case 3: page = build_appearance(); break;
            case 4: page = build_settings(); break;
        }
        if (page && page->layout() && i != 1) {
            page->layout()->setContentsMargins(14, 14, 18, 14);
        }
        if (i == 1 || i == 3) {
            stack_->addWidget(page);
        } else {
            auto* scroller = scroll(page);
            if (i == 2) connections_scroller_ = scroller;
            stack_->addWidget(scroller);
        }
    }
    add(body, stack_, true);
    apply_theme_style(win_);
    select_page("home");
}

void WelcomeWindow::update_monitor() {
    QScreen* selected = nullptr;
    const auto screens = QGuiApplication::screens();
    const auto monitors = pet_->get_hyprland().list_monitors();
    monitor_id_ = -1;
    for (const auto& monitor : monitors) {
        if (!monitor.focused) continue;
        monitor_id_ = monitor.id;
        if (!monitor.name.empty()) {
            const QString qname = QString::fromStdString(monitor.name);
            for (QScreen* candidate : screens) {
                if (candidate->name() == qname) {
                    selected = candidate;
                    break;
                }
            }
        }
        if (!selected) {
            for (QScreen* candidate : screens) {
                const QRect bounds = candidate->geometry();
                const double dpr = std::max(1.0, candidate->devicePixelRatio());
                if ((bounds.x() == monitor.x && bounds.y() == monitor.y) ||
                    (static_cast<int>(std::lround(bounds.x() * dpr)) == monitor.x &&
                     static_cast<int>(std::lround(bounds.y() * dpr)) == monitor.y)) {
                    selected = candidate;
                    break;
                }
            }
        }
        break;
    }
    if (!selected) selected = QGuiApplication::primaryScreen();
    if (!selected && !screens.isEmpty()) selected = screens.front();

    QRect bounds(0, 0, 1100, 720);
    if (selected) bounds = selected->geometry();
    width_ = std::clamp(bounds.width() - 32, 320, 920);
    height_ = std::clamp(bounds.height() - 36, 300, 590);

    const bool narrow = width_ < 810;
    rail_->setFixedWidth(narrow ? 50 : 154);
    for (auto* caption : nav_text_) {
        caption->setVisible(!narrow);
    }
    if (bug_report_text_) {
        bug_report_text_->setVisible(!narrow);
    }
    const bool stacked = width_ < 690;
    set_orientation(home_columns_, stacked ? Qt::Vertical : Qt::Horizontal);
    if (stacked) {
        usage_card_->setMinimumWidth(0);
        usage_card_->setMaximumWidth(QWIDGETSIZE_MAX);
    } else {
        usage_card_->setFixedWidth(width_ < 810 ? 290 : 318);
    }
    if (detail_columns_ && detail_card_) {
        set_orientation(detail_columns_, stacked ? Qt::Vertical : Qt::Horizontal);
        if (detail_scene_) {
            detail_scene_->setMinimumHeight(stacked ? 300 : 354);
        }
        if (stacked) {
            detail_card_->setMinimumWidth(0);
            detail_card_->setMaximumWidth(QWIDGETSIZE_MAX);
        } else {
            detail_card_->setFixedWidth(width_ < 810 ? 324 : 352);
        }
    }
    const bool compact_gallery = width_ < 530;
    set_orientation(gallery_toolbar_, compact_gallery ? Qt::Vertical : Qt::Horizontal);
    editor_->set_compact(width_ < 745);

    const int next_cols = std::clamp((width_ - (narrow ? 90 : 206)) / 225, 1, 3);
    if (next_cols != gallery_cols_) {
        gallery_cols_ = next_cols;
        relayout_gallery();
    }

    win_->setFixedSize(width_, height_);
    if (selected && win_->windowHandle()) {
        win_->windowHandle()->setScreen(selected);
    }
    win_->move(bounds.x() + std::max(0, (bounds.width() - width_) / 2),
               bounds.y() + std::max(0, (bounds.height() - height_) / 2));
}

void WelcomeWindow::apply_panel_opacity() {
    if (!win_) return;
    const double alpha = std::clamp(visibility_ * pet_->appearance().panel_opacity, 0.0, 1.0);
    static const bool use_hardware_window_opacity = []() {
#ifdef _WIN32
        return true;
#else
        return !QGuiApplication::platformName().contains(QStringLiteral("wayland"), Qt::CaseInsensitive);
#endif
    }();
    if (use_hardware_window_opacity) {
        if (panel_opacity_effect_ && panel_opacity_effect_->isEnabled()) {
            panel_opacity_effect_->setEnabled(false);
            panel_opacity_effect_->setOpacity(1.0);
        }
        if (std::abs(win_->windowOpacity() - alpha) > 1e-4) {
            win_->setWindowOpacity(alpha);
        }
        return;
    }
    if (!panel_opacity_effect_) return;
    panel_opacity_effect_->setOpacity(alpha);
    panel_opacity_effect_->setEnabled(alpha < 0.999);
}

void WelcomeWindow::show() {
    build();
    if (is_visible() && !closing_) {
#ifdef __APPLE__
        macos_raise_window_and_activate(win_);
#else
        win_->raise();
        win_->activateWindow();
#endif
        return;
    }
    if (!is_visible()) {
        update_monitor();
        visibility_ = 0;
#ifdef __APPLE__
        macos_set_activation_policy(true);
#endif
        pet_->set_panel_open(true);
    }
    closing_ = false;
    fade_from_ = visibility_;
    fade_started_ = monotonic();
    const auto& appearance = pet_->appearance();
    if (!appearance.animate || appearance.power_save) visibility_ = 1;
    apply_panel_opacity();
    win_->show();
    if (pet_->get_hyprland().supports_panel_window_rule()) {
        QTimer::singleShot(40, win_, [this] {
            if (is_visible()) pet_->get_hyprland().float_panel_window();
        });
    }
    if (page_ == "connections") refresh_window_list();
    update_css(monotonic(), true);
    refresh();
    const auto idx = static_cast<size_t>(std::distance(
        pages.begin(),
        std::find_if(pages.begin(), pages.end(), [&](const auto& item) { return page_ == item.id; })));
    if (idx < nav_.size() && nav_[idx]) nav_[idx]->setFocus();
#ifdef __APPLE__
    macos_raise_window_and_activate(win_);
#else
    win_->raise();
    win_->activateWindow();
#endif
}

void WelcomeWindow::hide(bool animated) {
    close_dir_dialog();
    if (editor_) editor_->close_file_dialog();
    if (!is_visible() || (closing_ && animated)) return;
    if (character_menu_) character_menu_->hide();
    if (detail_character_menu_) detail_character_menu_->hide();
    if (provider_menu_) provider_menu_->hide();
    const auto& appearance = pet_->appearance();
    if (!animated || !appearance.animate || appearance.power_save) {
        finish_hide();
        return;
    }
    closing_ = true;
    fade_from_ = visibility_;
    fade_started_ = monotonic();
}

void WelcomeWindow::finish_hide() {
    visibility_ = 0;
    closing_ = false;
    if (win_) win_->hide();
    clear_preview();
#ifdef __APPLE__
    macos_set_activation_policy(false);
#endif
    pet_->set_panel_open(false);
}

bool WelcomeWindow::is_visible() const { return win_ && win_->isVisible(); }

void WelcomeWindow::advance(double now) {
    if (is_visible()) frame(now);
}

void WelcomeWindow::frame(double now) {
    const auto& a = pet_->appearance();
    const bool animated = a.animate && !a.power_save;
    const double progress = std::clamp((now - fade_started_) / 0.215, 0.0, 1.0);
    const double ease = progress * progress * (3.0 - 2.0 * progress);
    const double amount = animated ? std::lerp(fade_from_, closing_ ? 0.0 : 1.0, ease) : (closing_ ? 0.0 : 1.0);
    if (visibility_ != amount) {
        visibility_ = amount;
        apply_panel_opacity();
    }
    if (closing_ && amount <= 0.0) {
        finish_hide();
        return;
    }
    if (now - last_refresh_ >= 0.5) {
        last_refresh_ = now;
        refresh();
    }
    const double dt = std::clamp(now - last_frame_, 0.0, 0.16);
    if (now - last_frame_ < (a.power_save ? 0.10 : 0.015)) return;
    last_frame_ = now;
    update_css(now);
    if (page_ == "home") {
        if (animated) {
            hero_scene_->update();
        }
        for (auto& quota : quotas_) {
            if (quota.target == quota.shown) continue;
            if (quota.target < 0 || quota.shown < 0 || !animated) quota.shown = quota.target;
            else if (std::abs(quota.shown - quota.target) > 0.08)
                quota.shown = std::lerp(quota.shown, quota.target, 1.0 - std::exp(-11.0 * dt));
            else quota.shown = quota.target;
            quota.bar->setValue(static_cast<int>(std::lround(std::clamp(quota.shown, 0.0, 100.0) * 10.0)));
            quota.ring->update();
        }
    } else if (page_ == "characters" && !preview_key_.empty()) {
        if (animated && detail_scene_) {
            detail_scene_->update();
        }
    }
    if (page_ == "appearance" && editor_) editor_->refresh();
}

void WelcomeWindow::update_css(double now, bool force) {
    const auto& a = pet_->appearance();
    const bool dual = preview_key_.empty() && pet_->has_companion() && !pet_->get_companion_char_key().empty() &&
                      a.mode == ThemeMode::Automatic;
    const auto p = dual ? pet_->themes().character_palette(pet_->get_current_char_key()) : pet_->themes().palette();
    const std::optional<Palette> p2 = dual
        ? std::make_optional(pet_->themes().character_palette(pet_->get_companion_char_key()))
        : std::nullopt;
    if (!force && style_initialized_ && p == last_css_ && p2 == last_css_secondary_) {
        return;
    }

    // Zero-repolish 60 FPS smooth color transition: update the shared theme snapshot
    // and repaint only visible widgets via PanelThemeStyle (no QSS re-parsing on win_).
    panel::set_current_theme(p, p2);
    const bool update_tooltip = force || (p == pet_->themes().target_palette());
    panel::sync_theme_inputs(win_, update_tooltip);
    if (character_menu_ && character_menu_->isVisible()) {
        character_menu_->setStyleSheet(panel::stylesheet(p, p2));
    }
    if (detail_character_menu_ && detail_character_menu_->isVisible()) {
        detail_character_menu_->setStyleSheet(panel::stylesheet(p, p2));
    }
    if (provider_menu_ && provider_menu_->isVisible()) {
        provider_menu_->setStyleSheet(panel::stylesheet(p, p2));
    }
    last_css_ = p;
    last_css_secondary_ = p2;
    last_css_at_ = now;
    style_initialized_ = true;
    apply_panel_opacity();
    if (panel_) panel_->update();
}

bool WelcomeWindow::select_page(std::string_view id) {
    const auto found = std::find_if(pages.begin(), pages.end(), [&](const auto& item) { return id == item.id; });
    if (found == pages.end()) return false;
    if (!win_) build();
    if (page_ == "characters" && (id != "characters" || !preview_key_.empty())) clear_preview();
    if (page_ == "home" && id != "home") {
        if (character_menu_) character_menu_->hide();
        if (provider_menu_) provider_menu_->hide();
    }
    page_ = std::string(id);
    const int idx = static_cast<int>(std::distance(pages.begin(), found));
    stack_->setCurrentIndex(idx);
    set(heading_, id == "home" ? "" : found->title);
    for (size_t i = 0; i < nav_.size(); ++i) {
        style(nav_[i], "current", id == pages[i].id);
    }
    if (id == "characters") {
        for (const auto& item : gallery_cards_) pet_->themes().request_analysis(item.info.key);
    }
    if (id == "connections") refresh_window_list();
    if (id == "appearance" && editor_ && !editor_->has_selection()) {
        editor_->select_character(pet_->get_current_char_key());
    }
    if (is_visible()) refresh();
    return true;
}

void WelcomeWindow::refresh() {
    if (!is_visible()) return;
    const auto watcher = pet_->get_watcher();
    const auto& a = pet_->appearance();
    if (last_appearance_ != a) {
        last_appearance_ = a;
        apply_panel_opacity();
    }
    const auto& current = watcher->current_session();
    const auto state = std::string(task_state_name(current.state));
    if (state == "COMPLETED" && state != last_task_ && current.id == last_session_ && !last_task_.empty()) {
        success_until_ = monotonic() + 1.0;
    }
    last_task_ = state;
    last_session_ = current.id;
    const bool failed = watcher->connection_error(watcher->get_active_env());
    const bool confirmed = current.has_rollout || (!current.id.empty() && current.state != TaskState::UNKNOWN);
    set(monitor_label_,
        !watcher->get_config().any_codex_enabled() &&
            !watcher->get_config().any_antigravity_enabled() &&
            !watcher->get_config().any_claude_enabled() &&
            !watcher->get_config().any_deepseek_enabled()
            ? "Отслеживание выключено"
            : failed      ? "Ошибка подключения"
            : confirmed   ? "Отслеживание активно"
                          : "Ожидание сессии");
    const bool show_monitor = page_ != "home" && width_ >= 740;
    monitor_label_->setVisible(show_monitor);
    monitor_dot_->setVisible(show_monitor);
    style(monitor_dot_, "positive", confirmed && !failed);
    style(monitor_dot_, "negative", failed);
    refresh_update_controls();
    updating_ = true;
    if (page_ == "home") refresh_home();
    else if (page_ == "connections") refresh_connections();
    else if (page_ == "characters") refresh_gallery();
    else if (page_ == "appearance") refresh_appearance();
    else if (page_ == "settings") refresh_settings();
    updating_ = false;
}

nlohmann::json WelcomeWindow::status() const {
    int x = 0, y = 0, w = 0, h = 0;
    if (panel_) {
        const QRect r = panel_->geometry();
        w = r.width();
        h = r.height();
        if (is_visible() && win_) {
            const QPoint p = panel_->mapTo(win_, QPoint(0, 0));
            x = p.x();
            y = p.y();
        }
    }
    return {
        {"visible", is_visible()},
        {"page", page_},
        {"floating_layer", layer_},
        {"floating_window", !layer_},
        {"monitor_id", monitor_id_},
        {"geometry", {{"x", x}, {"y", y}, {"width", w}, {"height", h}}},
        {"preview", preview_key_},
        {"preview_pose", preview_pose_},
        {"preview_states_open", preview_states_open_},
        {"theme_character", pet_->themes().theme_character()},
        {"accent", color_hex(pet_->themes().palette()[Token::Accent])},
    };
}

} // namespace aigirl

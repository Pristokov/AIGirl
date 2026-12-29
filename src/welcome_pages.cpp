// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "welcome_window.hpp"
#include "updater.hpp"
#include "characters/metadata.hpp"
#include "window.hpp"
#include "platform.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <filesystem>
#include <map>
#include <numbers>

#include <QButtonGroup>
#include <QDir>
#include <QFileDialog>
#include <QFont>
#include <QFontDatabase>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QRadialGradient>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QVBoxLayout>

namespace aigirl {
namespace {

using namespace panel;
constexpr double pi = std::numbers::pi_v<double>;
constexpr std::array environments{EnvKind::CODEX_APP, EnvKind::CODEX_CLI, EnvKind::ANTIGRAVITY_APP, EnvKind::ANTIGRAVITY_CLI, EnvKind::CLAUDE_CLI, EnvKind::DEEPSEEK_HARNESS};
constexpr std::array env_titles{"ChatGPT desktop (режим codex)", "Codex CLI", "Antigravity App", "Antigravity CLI", "Claude Code CLI", "DeepSeek Harness"};

double monotonic() {
    using clock = std::chrono::steady_clock;
    return std::chrono::duration<double>(clock::now().time_since_epoch()).count();
}

void switches(ToggleSwitch* widget, bool state) {
    if (!widget || widget->isChecked() == state) return;
    QSignalBlocker blocker(widget);
    widget->setChecked(state);
    widget->update();
}

void active(QComboBox* widget, const std::string& id) {
    if (!widget || combo_id(widget) == id) return;
    QSignalBlocker blocker(widget);
    combo_set_id(widget, id);
}

std::string task_text(TaskState state) {
    switch (state) {
        case TaskState::OFFLINE: return "Сессия недоступна";
        case TaskState::IDLE: return "Ожидает задачу";
        case TaskState::THINKING: return "Рассуждает";
        case TaskState::WORKING: return "Работает";
        case TaskState::TOOL_CALL: return "Вызывает инструмент";
        case TaskState::WAITING_APPROVAL: return "Ожидает разрешения";
        case TaskState::COMPLETED: return "Задача завершена";
        case TaskState::ERROR: return "Ошибка выполнения";
        case TaskState::INTERRUPTED: return "Задача прервана";
        case TaskState::UNKNOWN: return "Нет данных";
    }
    return {};
}

const char* pose_text(std::string_view pose) {
    if (pose == "idle") return "Ожидание";
    if (pose == "thinking") return "Размышление";
    if (pose == "reading") return "Чтение";
    if (pose == "working") return "Работа";
    if (pose == "task_complete") return "Задача завершена";
    if (pose == "notify") return "Уведомление";
    if (pose == "petted") return "Реакция на ласку";
    if (pose == "walk") return "Ходьба";
    if (pose == "walk_left") return "Ходьба влево";
    if (pose == "walk_right") return "Ходьба вправо";
    if (pose == "drag") return "Перетаскивание";
    if (pose == "fall") return "Падение";
    if (pose == "bounce") return "Отскок";
    return "";
}

void status_color(QWidget* widget, const std::string& status) {
    style(widget, "positive", status == "Отслеживание активно");
    style(widget, "caution", status == "Модель не определена" || status == "Приложение обнаружено");
    style(widget, "negative", status == "Ошибка подключения");
    style(widget, "muted", status == "Отслеживание отключено" || status == "Приложение не запущено");
}

std::string format_tokens_compact(std::uint64_t tokens) {
    char buf[64];
    if (tokens >= 1000000ULL) {
        std::snprintf(buf, sizeof(buf), "%.1fM", static_cast<double>(tokens) / 1000000.0);
        return buf;
    }
    if (tokens >= 1000ULL) {
        std::snprintf(buf, sizeof(buf), "%.1fK", static_cast<double>(tokens) / 1000.0);
        return buf;
    }
    return std::to_string(tokens);
}

std::string quota_placeholder(LimitsVisibility visibility, const nlohmann::json& limits) {
    if (visibility == LimitsVisibility::HIDDEN) return "Лимиты скрыты";
    if (limits.value("source", "") == "deepseek") {
        return "Лимиты DeepSeek Harness недоступны локально";
    }
    if (limits.value("source", "") == "claude") {
        const auto status = limits.value("usage_status", "");
        std::string text;
        if (status == "awaiting_response") {
            text = "Хук statusLine подключён — 5ч/недельные квоты появятся после первого ответа Claude Code";
        } else if (status == "hook_not_configured") {
            text = "Подключите хук statusLine для 5ч/недельных квот Claude Code (API-ключ не нужен)";
        } else {
            text = "Нет данных о квотах Claude Code";
        }
        const auto m5 = limits.value("five_hour_messages", std::uint64_t{0});
        const auto t5 = limits.value("five_hour_tokens", std::uint64_t{0});
        const auto m7 = limits.value("seven_day_messages", std::uint64_t{0});
        const auto t7 = limits.value("seven_day_tokens", std::uint64_t{0});
        if (m5 > 0 || t5 > 0) {
            text += "\nЗа 5 ч: " + std::to_string(m5) + " сообщ. · " + format_tokens_compact(t5) + " ток.";
        } else if (m7 > 0 || t7 > 0) {
            text += "\nЗа 7 д: " + std::to_string(m7) + " сообщ. · " + format_tokens_compact(t7) + " ток.";
        }
        if (limits.contains("session_cost_usd") && limits["session_cost_usd"].is_number()) {
            const double usd = limits["session_cost_usd"].get<double>();
            if (usd > 0.0) {
                char buf[48];
                std::snprintf(buf, sizeof(buf), "\nСессия: $%.2f", usd);
                text += buf;
            }
        }
        return text;
    }
    const auto status = limits.value("usage_status", "");
    if (status == "cli_missing") return "Установите Antigravity CLI (agy) для отображения лимитов";
    if (status == "region_unavailable") return "Antigravity CLI не выдаёт квоты в текущем регионе";
    if (status == "account_ineligible") return "Квоты аккаунта недоступны через Antigravity CLI";
    if (status == "sign_in_required") return "Для квот требуется вход в Antigravity CLI";
    if (status == "no_account_quota") return "Antigravity CLI не предоставил квоты аккаунта";
    if (status == "unavailable") return "Не удалось получить лимиты через Antigravity CLI";
    return "Нет данных о лимитах";
}

void centered_text(QPainter& painter, const std::string& text, Color fill, double x, double y, double size) {
    QFont font;
#ifdef _WIN32
    font.setFamily(QStringLiteral("Segoe UI"));
#elif defined(__APPLE__)
    font.setFamily(QStringLiteral(".AppleSystemUIFont"));
#else
    font.setFamily(QStringLiteral("Adwaita Sans"));
#endif
    font.setWeight(QFont::Medium);
    font.setPixelSize(std::max(8, static_cast<int>(std::lround(size))));
    painter.save();
    painter.setFont(font);
    painter.setPen(qcolor(fill));
    const QString qtext = QString::fromUtf8(text.c_str(), static_cast<int>(text.size()));
    const QRectF rect(x - 40.0, y - 20.0, 80.0, 40.0);
    painter.drawText(rect, Qt::AlignCenter, qtext);
    painter.restore();
}

void gradient_glow(QPainter& painter, double x, double y, double radius, Color shade, double strength) {
    QRadialGradient grad(x, y, radius);
    grad.setColorAt(0.0, qcolor(shade, std::clamp(strength, 0.0, 1.0)));
    grad.setColorAt(0.58, qcolor(shade, std::clamp(strength * 0.36, 0.0, 1.0)));
    grad.setColorAt(1.0, qcolor(shade, 0.0));
    painter.setPen(Qt::NoPen);
    painter.setBrush(grad);
    painter.drawRect(QRectF(x - radius, y - radius, radius * 2.0, radius * 2.0));
}

} // namespace

QWidget* WelcomeWindow::build_character_menu() {
    auto* header = new QWidget();
    header->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto* header_flow = new FlowLayout(header, 0, 4, 2);

    auto* opener = new PanelButton();
    opener->setProperty("cls_panel_btn", true);
    auto* title_row = new QHBoxLayout(opener);
    title_row->setSpacing(6);
    opener->set_row_layout(title_row);
    style(opener, "scene-title");
    hero_name_ = label("", "hero-name", false);
    hero_name_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto* chev1 = icon("chevron", 20);
    chev1->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    title_row->addWidget(hero_name_, 1, Qt::AlignVCenter);
    title_row->addWidget(chev1, 0, Qt::AlignVCenter);
    opener->setToolTip(QStringLiteral("Выбрать персонажа"));
    opener->setAccessibleName(QStringLiteral("Выбрать персонажа"));
    header_flow->addWidget(opener);

    hero_sep_ = label("·", "hero-name", false);
    style(hero_sep_, "dual");
    hero_sep_->hide();
    header_flow->addWidget(hero_sep_);

    hero_second_opener_ = new PanelButton();
    hero_second_opener_->setProperty("cls_panel_btn", true);
    auto* title_row2 = new QHBoxLayout(hero_second_opener_);
    title_row2->setSpacing(6);
    hero_second_opener_->set_row_layout(title_row2);
    style(hero_second_opener_, "scene-title");
    hero_second_name_ = label("", "hero-name", false);
    style(hero_second_name_, "dual");
    hero_second_name_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto* chev2 = icon("chevron", 20);
    chev2->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    title_row2->addWidget(hero_second_name_, 1, Qt::AlignVCenter);
    title_row2->addWidget(chev2, 0, Qt::AlignVCenter);
    hero_second_opener_->setToolTip(QStringLiteral("Выбрать второго персонажа"));
    hero_second_opener_->setAccessibleName(QStringLiteral("Выбрать второго персонажа"));
    hero_second_opener_->hide();
    header_flow->addWidget(hero_second_opener_);

    hero_sep2_ = label("·", "hero-name", false);
    style(hero_sep2_, "dual");
    hero_sep2_->hide();
    header_flow->addWidget(hero_sep2_);

    hero_third_opener_ = new PanelButton();
    hero_third_opener_->setProperty("cls_panel_btn", true);
    auto* title_row3 = new QHBoxLayout(hero_third_opener_);
    title_row3->setSpacing(6);
    hero_third_opener_->set_row_layout(title_row3);
    style(hero_third_opener_, "scene-title");
    hero_third_name_ = label("", "hero-name", false);
    style(hero_third_name_, "dual");
    hero_third_name_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto* chev3 = icon("chevron", 20);
    chev3->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    title_row3->addWidget(hero_third_name_, 1, Qt::AlignVCenter);
    title_row3->addWidget(chev3, 0, Qt::AlignVCenter);
    hero_third_opener_->setToolTip(QStringLiteral("Выбрать третьего персонажа"));
    hero_third_opener_->setAccessibleName(QStringLiteral("Выбрать третьего персонажа"));
    hero_third_opener_->hide();
    header_flow->addWidget(hero_third_opener_);

    character_menu_ = new PanelPopup(win_);
    auto* menu_layout = new QVBoxLayout(character_menu_->body());
    menu_layout->setContentsMargins(10, 10, 10, 10);
    menu_layout->setSpacing(6);

    auto* automatic = button("По активной модели", "activity", "quiet");
    menu_layout->addWidget(automatic);
    character_items_.emplace_back("", automatic);
    click(automatic, [this] {
        character_menu_->hide();
        if (character_menu_target_) pet_->select_character_for(*character_menu_target_, std::nullopt);
        else pet_->select_character(std::nullopt);
    });

    auto* tab_row = box(Qt::Horizontal, 5);
    auto* tab_group = new QButtonGroup(character_menu_);
    tab_group->setExclusive(true);
    auto* families = new QStackedWidget();
    std::vector<QPushButton*> family_tabs;
    std::vector<QScrollArea*> family_scrollers;

    const auto characters = list_character_infos();
    for (size_t fi = 0; fi < model_families.size(); ++fi) {
        const auto family = model_families[fi];
        const auto* fname = model_family_label(family);
        auto* tab = new QPushButton(QString::fromUtf8(fname));
        tab->setCheckable(true);
        tab->setCursor(Qt::PointingHandCursor);
        style(tab, "tab-btn");
        tab_group->addButton(tab, static_cast<int>(fi));
        family_tabs.push_back(tab);
        add(tab_row, tab);

        auto* list = box(Qt::Vertical, 3);
        bool populated = false;
        for (const auto& info : characters) {
            if (info.family != family) continue;
            populated = true;
            auto* item = button(info.title.c_str(), nullptr, "quiet");
            click(item, [this, id = info.key] {
                character_menu_->hide();
                if (character_menu_target_) pet_->select_character_for(*character_menu_target_, id);
                else pet_->select_character(id);
            });
            character_items_.emplace_back(info.key, item);
            add(list, item);
        }
        if (!populated) add(list, label("Нет персонажей", "muted"));
        auto* scroller = scroll(list);
        scroller->setMinimumWidth(292);
        scroller->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        families->addWidget(scroller);
        family_scrollers.push_back(scroller);
    }

    auto fit_family = [this, families, family_scrollers](int idx) {
        if (idx < 0 || static_cast<size_t>(idx) >= family_scrollers.size()) return;
        families->setCurrentIndex(idx);
        QScrollArea* sc = family_scrollers[static_cast<size_t>(idx)];
        QWidget* content = sc ? sc->widget() : nullptr;
        int content_h = 36;
        if (content) {
            if (QLayout* cl = content->layout()) {
                cl->invalidate();
                cl->activate();
            }
            content_h = content->sizeHint().height() + 4;
        }
        const int max_list_h = std::clamp(height_ - 220, 180, 340);
        const int target_h = std::clamp(content_h, 36, max_list_h);
        sc->setVerticalScrollBarPolicy(content_h > max_list_h ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
        sc->setFixedHeight(target_h);
        families->setFixedHeight(target_h);
        if (character_menu_->body() && character_menu_->body()->layout()) {
            character_menu_->body()->layout()->invalidate();
            character_menu_->body()->layout()->activate();
        }
        if (character_menu_->layout()) {
            character_menu_->layout()->invalidate();
            character_menu_->layout()->activate();
        }
        character_menu_->adjustSize();
        character_menu_->resize(character_menu_->sizeHint());
    };

    QObject::connect(tab_group, &QButtonGroup::idClicked, families, [fit_family](int idx) {
        fit_family(idx);
    });
    menu_layout->addWidget(tab_row);
    menu_layout->addWidget(families);

    auto open_for = [this, family_tabs, fit_family](QWidget* anchor, std::optional<EnvKind> target_env, const std::string& fallback_key) {
        character_menu_target_ = target_env;
        const auto watcher = pet_->get_watcher();
        const auto selected = target_env
            ? watcher->get_forced_character_for(*target_env).value_or("")
            : watcher->get_forced_character().value_or("");
        const auto character = selected.empty() ? fallback_key : selected;
        const auto family = get_character_info(character).family;
        const auto fit = std::find(model_families.begin(), model_families.end(), family);
        const int fidx = fit != model_families.end() ? static_cast<int>(std::distance(model_families.begin(), fit)) : 0;
        if (fidx >= 0 && static_cast<size_t>(fidx) < family_tabs.size()) {
            family_tabs[static_cast<size_t>(fidx)]->setChecked(true);
        }
        for (const auto& [key, widget] : character_items_) {
            style(widget, "search-hit", key == selected);
        }
        fit_family(fidx);
        character_menu_->popup_below(anchor);
        fit_family(fidx);
        for (const auto& [key, widget] : character_items_) {
            if (key == selected) {
                widget->setFocus();
                break;
            }
        }
    };
    click(opener, [this, opener, open_for] {
        const auto active_list = pet_->active_slots();
        const auto target = active_list.size() >= 2 ? std::optional<EnvKind>(active_list[0].env) : std::nullopt;
        open_for(opener, target, pet_->get_current_char_key());
    });
    click(hero_second_opener_, [this, open_for] {
        const auto active_list = pet_->active_slots();
        if (active_list.size() < 2) return;
        open_for(hero_second_opener_, active_list[1].env, active_list[1].char_key);
    });
    click(hero_third_opener_, [this, open_for] {
        const auto active_list = pet_->active_slots();
        if (active_list.size() < 3) return;
        open_for(hero_third_opener_, active_list[2].env, active_list[2].char_key);
    });
    return header;
}

namespace {

const QImage& cached_agent_icon(int idx) {
    static std::array<QImage, 4> cache;
    static std::array<bool, 4> loaded{};
    const int clamped = std::clamp(idx, 0, 3);
    if (!loaded[clamped]) {
        loaded[clamped] = true;
        static constexpr std::array<const char*, 4> rels{
            "model-icon/codex.png",
            "model-icon/antigravity.png",
            "model-icon/claudecode.png",
            "model-icon/deepseekharness.png",
        };
        const auto path = aigirl_asset(rels[clamped]);
        if (!path.empty()) {
            QImage img(QString::fromStdString(path_utf8(path)));
            if (!img.isNull()) {
                cache[clamped] = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            }
        }
    }
    return cache[clamped];
}

void paint_agent_icon(QPainter& painter, QWidget* w, int idx) {
    if (!w) return;
    const QImage& img = cached_agent_icon(idx);
    if (!img.isNull()) {
        panel::sprite(painter, &img, 0.0, 0.0, w->width(), w->height());
        return;
    }
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(qcolor(current_theme().primary[Token::Accent]));
    const double r = std::min(w->width(), w->height()) * 0.35;
    painter.drawEllipse(QPointF(w->width() / 2.0, w->height() / 2.0), r, r);
}

panel::CanvasWidget* make_agent_icon_widget(int idx, int size) {
    auto* cw = new panel::CanvasWidget();
    cw->setFixedSize(size, size);
    cw->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    cw->on_paint = [idx](QPainter& painter, QWidget* w) { paint_agent_icon(painter, w, idx); };
    return cw;
}

} // namespace

QWidget* WelcomeWindow::build_provider_menu() {
    auto* opener = new PanelButton();
    opener->setProperty("cls_panel_btn", true);
    opener->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    auto* title_row = new QHBoxLayout(opener);
    title_row->setSpacing(11);
    opener->set_row_layout(title_row);
    style(opener, "scene-title");

    auto* mark = box(Qt::Horizontal, 0);
    mark->setFixedSize(36, 36);
    if (auto* ml = mark->layout()) ml->setContentsMargins(5, 5, 5, 5);
    style(mark, "provider-mark");
    mark->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    provider_icon_ = new CanvasWidget();
    provider_icon_->setFixedSize(26, 26);
    provider_icon_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    provider_icon_->on_paint = [this](QPainter& painter, QWidget* w) {
        paint_agent_icon(painter, w, provider_icon_index_);
    };
    add(mark, provider_icon_, true, Qt::AlignCenter);

    provider_name_ = label("", "title", false);
    provider_name_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto* chev = icon("chevron", 18);
    chev->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    title_row->addWidget(mark, 0, Qt::AlignVCenter);
    title_row->addWidget(provider_name_, 0, Qt::AlignVCenter);
    title_row->addWidget(chev, 0, Qt::AlignVCenter);
    opener->setToolTip(QStringLiteral("Рабочая среда и отслеживание"));
    opener->setAccessibleName(QStringLiteral("Рабочая среда и отслеживание"));

    provider_menu_ = new PanelPopup(win_);
    auto* menu_layout = new QVBoxLayout(provider_menu_->body());
    menu_layout->setContentsMargins(12, 12, 12, 12);
    menu_layout->setSpacing(7);
    provider_menu_->body()->setMinimumWidth(270);

    workspace_ = label("", "section");
    bound_window_ = label("", "muted");
    workspace_tracking_ = label("", "muted");
    menu_layout->addWidget(workspace_);
    menu_layout->addWidget(bound_window_);
    menu_layout->addWidget(workspace_tracking_);

    for (int i = 0; i < 4; ++i) {
        const auto* name = i == 0 ? "Codex" : i == 1 ? "Antigravity" : i == 2 ? "ClaudeCode" : "DeepSeekHarness";
        provider_switch_[i] = new ToggleSwitch();
        setting(provider_menu_->body(), name, provider_switch_[i]);
        provider_state_[i] = label("", "tiny");
        menu_layout->addWidget(provider_state_[i]);
        toggle(provider_switch_[i], [this, i](bool value) {
            if (!updating_) toggle_provider(i, value);
        });
    }
    auto* edit = button("Подключения", "plug", "primary");
    click(edit, [this] {
        provider_menu_->hide();
        select_page("connections");
    });
    menu_layout->addWidget(edit);

    click(opener, [this, opener] { provider_menu_->popup_below(opener); });
    return opener;
}

QWidget* WelcomeWindow::build_home() {
    home_columns_ = box(Qt::Horizontal, 24);
    hero_scene_ = new CanvasWidget();
    hero_scene_->setMinimumSize(240, 354);
    hero_scene_->on_paint = [this](QPainter& painter, QWidget* w) { paint_hero_ambient(painter, w); };
    auto* scene_layout = new QVBoxLayout(hero_scene_);
    scene_layout->setContentsMargins(16, 12, 12, 13);
    scene_layout->setSpacing(0);

    scene_layout->addWidget(build_character_menu());

    hero_art_ = new CanvasWidget();
    hero_art_->on_paint = [this](QPainter& painter, QWidget* w) { paint_hero_sprite(painter, w); };
    scene_layout->addWidget(hero_art_, 1);

    auto* automatic = box(Qt::Horizontal, 12);
    auto_character_ = new ToggleSwitch();
    add(automatic, label("Автовыбор", "metric-row", false), false, Qt::AlignVCenter);
    add(automatic, auto_character_, false, Qt::AlignVCenter);
    auto_character_->setToolTip(QStringLiteral("Автоматически выбирать персонажа по модели агента"));
    auto_character_->setAccessibleName(QStringLiteral("Автовыбор персонажа"));
    toggle(auto_character_, [this](bool on) {
        if (updating_) return;
        const auto active_list = pet_->active_slots();
        if (active_list.size() >= 2) {
            for (const auto& slot : active_list) {
                pet_->select_character_for(slot.env, on ? std::nullopt : std::make_optional(slot.char_key));
            }
        } else {
            pet_->select_character(on ? std::nullopt : std::make_optional(pet_->get_current_char_key()));
        }
    });
    scene_layout->addWidget(automatic, 0, Qt::AlignLeft);
    add(home_columns_, hero_scene_, true);

    usage_card_ = box(Qt::Vertical, 8);
    if (auto* ul = usage_card_->layout()) ul->setContentsMargins(0, 12, 6, 12);
    add(usage_card_, build_provider_menu());

    auto metric = [this](const char* glyph, const char* title, QLabel*& value) {
        auto* row = box(Qt::Horizontal, 9);
        row->setMinimumHeight(31);
        add(row, icon(glyph, 19), false, Qt::AlignVCenter);
        auto* caption = label(title, "metric-row", false);
        caption->setFixedWidth(100);
        add(row, caption, false, Qt::AlignVCenter);
        value = label("", "metric-value", true);
        add(row, value, true, Qt::AlignVCenter);
        add(usage_card_, row);
        return row;
    };
    model_row_ = metric("model", "Модель", hero_model_);
    effort_row_ = metric("settings", "Усилие", effort_);
    status_row_ = metric("activity", "Состояние", hero_status_);

    for (auto& sec : secondary_rows_) {
        sec.box = box(Qt::Vertical, 4);
        add(sec.box, separator(Qt::Horizontal));
        sec.title = label("", "section");
        add(sec.box, sec.title);
        auto* sec_meta = box(Qt::Horizontal, 8);
        sec.model = label("", "muted");
        sec.status = label("", "metric-value", false);
        add(sec_meta, sec.model, true);
        add(sec_meta, sec.status);
        add(sec.box, sec_meta);
        sec.box->hide();
        add(usage_card_, sec.box);
    }

    quota_section_ = box(Qt::Vertical, 8);
    auto* rule = separator(Qt::Horizontal);
    add(quota_section_, rule);
    add(quota_section_, label("Остаток квоты", "section"));

    for (size_t i = 0; i < quotas_.size(); ++i) {
        auto& quota = quotas_[i];
        quota.row = box(Qt::Horizontal, 14);
        quota.ring = new CanvasWidget();
        quota.ring->setFixedSize(76, 78);
        quota.ring->on_paint = [this, i](QPainter& painter, QWidget* w) {
            paint_quota(painter, w, quotas_[i], i);
        };
        quota.name = label("", "quota-title");
        quota.reset = label("", "muted");
        quota.bar = new QProgressBar();
        quota.bar->setRange(0, 1000);
        quota.bar->setTextVisible(false);
        style(quota.bar, "quota-bar");
        style(quota.bar, "secondary", (i % 2) != 0);
        auto* lines = box(Qt::Vertical, 5);
        add(lines, quota.name);
        add(lines, quota.reset);
        add(lines, quota.bar);
        add(quota.row, quota.ring, false, Qt::AlignVCenter);
        add(quota.row, lines, true, Qt::AlignVCenter);
        quota.row->hide();
        add(quota_section_, quota.row);
    }

    quota_empty_ = label("", "muted", false);
    quota_empty_->setWordWrap(true);
    quota_empty_->hide();
    add(quota_section_, quota_empty_);

    claude_hook_btn_ = button("Подключить квоты Claude", "activity", "quiet");
    claude_hook_btn_->setToolTip(QStringLiteral("Настроить официальный хук statusLine в settings.json (API-ключ не нужен; существующий statusLine сохраняется)"));
    claude_hook_btn_->hide();
    click(claude_hook_btn_, [this] {
        auto watcher = pet_->get_watcher();
        std::string err;
        if (ClaudeMonitor::install_limits_hook(watcher->get_source_dir(EnvKind::CLAUDE_CLI), err)) {
            claude_hook_error_.clear();
            watcher->refresh_claude_limits();
        } else {
            claude_hook_error_ = err;
        }
        refresh();
    });
    add(quota_section_, claude_hook_btn_);
    add(usage_card_, quota_section_);

    if (auto* ul = dynamic_cast<QVBoxLayout*>(usage_card_->layout())) ul->addStretch(1);

    auto* minimize = new PanelButton();
    minimize->setProperty("cls_panel_btn", true);
    auto* action_row = new QHBoxLayout(minimize);
    minimize->set_row_layout(action_row);
    style(minimize, "primary");
    style(minimize, "return");
    auto* min_lbl = label("К маскоту", nullptr, false);
    min_lbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto* min_ic = icon("chevron", 22);
    min_ic->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    action_row->addWidget(min_lbl, 1, Qt::AlignVCenter);
    action_row->addWidget(min_ic, 0, Qt::AlignVCenter);
    minimize->setAccessibleName(QStringLiteral("Свернуть к маскоту"));
    click(minimize, [this] { hide(); });
    add(usage_card_, minimize);
    add(home_columns_, usage_card_);
    return home_columns_;
}

void WelcomeWindow::refresh_home() {
    const auto watcher = pet_->get_watcher();
    const auto& config = watcher->get_config();
    const auto active_list = pet_->active_slots();
    const bool dual = active_list.size() == 2;
    const bool triple = active_list.size() >= 3;
    const bool multi = active_list.size() >= 2;
    const auto name = get_character_info(active_list.front().char_key).title;
    set(hero_name_, name.empty() ? "AIGirl" : name);
    style(hero_name_, "dual", dual);
    style(hero_name_, "triple", triple);
    style(hero_sep_, "dual", dual);
    style(hero_sep_, "triple", triple);
    style(hero_second_name_, "dual", dual);
    style(hero_second_name_, "triple", triple);
    style(hero_sep2_, "dual", dual);
    style(hero_sep2_, "triple", triple);
    style(hero_third_name_, "dual", dual);
    style(hero_third_name_, "triple", triple);
    if (multi) {
        const auto sec_name = get_character_info(active_list[1].char_key).title;
        set(hero_second_name_, sec_name.empty() ? "AIGirl" : sec_name);
        hero_sep_->show();
        hero_second_opener_->show();
    } else {
        hero_sep_->hide();
        hero_second_opener_->hide();
    }
    if (triple) {
        const auto third_name = get_character_info(active_list[2].char_key).title;
        set(hero_third_name_, third_name.empty() ? "AIGirl" : third_name);
        hero_sep2_->show();
        hero_third_opener_->show();
    } else {
        hero_sep2_->hide();
        hero_third_opener_->hide();
    }

    const auto primary_env = multi ? active_list.front().env : watcher->get_active_env();
    const auto primary_session = watcher->environment_session(primary_env);
    const auto model = primary_session.model;
    set(hero_model_, model.empty() ? "Модель не определена" : model);
    hero_model_->setToolTip(hero_model_->text());
    set(effort_, primary_session.effort);
    set(hero_status_, task_text(primary_session.state));
    hero_status_->setToolTip(hero_status_->text());
    model_row_->setVisible(config.appearance.show_model);
    effort_row_->setVisible(config.appearance.show_model && !primary_session.effort.empty());
    status_row_->setVisible(config.appearance.show_state);
    style(hero_status_, "status-active", task_is_active(primary_session.state) && primary_session.state != TaskState::WAITING_APPROVAL);
    style(hero_status_, "positive", primary_session.state == TaskState::COMPLETED);
    style(hero_status_, "caution", primary_session.state == TaskState::WAITING_APPROVAL);
    style(hero_status_, "negative", primary_session.state == TaskState::ERROR);

    for (size_t i = 0; i < secondary_rows_.size(); ++i) {
        auto& sec = secondary_rows_[i];
        if (i + 1 < active_list.size()) {
            const auto& slot = active_list[i + 1];
            const auto sec_env = slot.env;
            const auto sec_session = watcher->environment_session(sec_env);
            const auto sec_char = get_character_info(slot.char_key).title;
            const auto* sec_prov = env_provider_label(sec_env);
            set(sec.title, std::string(sec_prov) + " · " + (sec_char.empty() ? env_kind_label(sec_env) : sec_char));
            set(sec.model, sec_session.model.empty() ? "Модель не определена" : sec_session.model);
            sec.model->setToolTip(sec.model->text());
            set(sec.status, task_text(sec_session.state));
            style(sec.status, "status-active", task_is_active(sec_session.state) && sec_session.state != TaskState::WAITING_APPROVAL);
            style(sec.status, "positive", sec_session.state == TaskState::COMPLETED);
            style(sec.status, "caution", sec_session.state == TaskState::WAITING_APPROVAL);
            style(sec.status, "negative", sec_session.state == TaskState::ERROR);
            sec.box->show();
        } else {
            sec.box->hide();
        }
    }

    if (multi) {
        const bool all_auto = std::all_of(active_list.begin(), active_list.end(), [&](const auto& slot) {
            return !watcher->get_forced_character_for(slot.env).has_value();
        });
        switches(auto_character_, all_auto);
    } else {
        switches(auto_character_, !watcher->get_forced_character_for(primary_env));
    }

    const auto env = primary_env;
    const bool is_ag = is_antigravity_env(env);
    const bool is_cl = is_claude_env(env);
    const bool is_ds = is_deepseek_env(env);
    set(provider_name_, env_provider_label(env));
    const int next_icon_idx = is_ds ? 3 : is_cl ? 2 : is_ag ? 1 : 0;
    if (provider_icon_index_ != next_icon_idx) {
        provider_icon_index_ = next_icon_idx;
        if (provider_icon_) provider_icon_->update();
    }
    const std::string app_name = primary_session.source == SessionSource::CODEX_DESKTOP ? "ChatGPT Desktop"
        : primary_session.source == SessionSource::CODEX_IDE                            ? "Codex IDE"
                                                                                        : env_kind_label(env);
    set(workspace_, app_name);
    auto window_name = config.window.title_hint.empty() ? config.window.wm_class : config.window.title_hint;
    if (config.target == BindingTarget::BOUND_WINDOW && !window_name.empty()) {
        set(bound_window_, window_name + (watcher->get_environment_context().bound_window_alive ? "" : " · окно закрыто"));
    } else {
        set(bound_window_, config.target == BindingTarget::AUTO ? "Автоматическая привязка" : "Ручная привязка");
    }
    bound_window_->setToolTip(bound_window_->text());
    const auto source_status = tracking(env);
    set(workspace_tracking_, source_status);
    status_color(workspace_tracking_, source_status);

    // DeepSeek limits tracking is temporarily disabled until a future update.
    if (quota_section_) {
        quota_section_->setVisible(!is_ds);
    }
    const auto limits = is_ds ? nlohmann::json::object() : watcher->get_rate_limits_for(env);
    std::vector<std::pair<std::string, nlohmann::json>> entries;
    if (!is_ds && config.limits_visibility != LimitsVisibility::HIDDEN) {
        for (const auto* key : {"primary", "secondary"}) {
            if (limits.contains(key) && limits[key].is_object()) {
                entries.emplace_back(key, limits[key]);
            }
        }
        if (limits.is_object()) {
            for (auto it = limits.begin(); it != limits.end(); ++it) {
                if (it.key() != "primary" && it.key() != "secondary" && it->is_object() &&
                    it->contains("remaining_percent")) {
                    entries.emplace_back(it.key(), *it);
                }
            }
        }
    }
    quota_empty_->setVisible(entries.empty());
    std::string qtext = quota_placeholder(config.limits_visibility, limits);
    if (is_claude_env(env) && !claude_hook_error_.empty() && entries.empty()) {
        qtext += "\n" + claude_hook_error_;
    }
    set(quota_empty_, qtext);
    if (claude_hook_btn_) {
        const bool show_claude_btn = is_claude_env(env) &&
                                     config.limits_visibility != LimitsVisibility::HIDDEN &&
                                     entries.empty() &&
                                     !limits.value("hook_installed", false);
        claude_hook_btn_->setVisible(show_claude_btn);
    }
    for (size_t i = 0; i < quotas_.size(); ++i) {
        auto& quota = quotas_[i];
        quota.row->setVisible(i < entries.size());
        if (i >= entries.size()) {
            quota.shown = quota.target = -1;
            continue;
        }
        const auto& [key, window] = entries[i];
        const auto percent = window.value("remaining_percent", nlohmann::json{});
        quota.target = percent.is_number() ? std::clamp(percent.get<double>(), 0.0, 100.0) : -1.0;
        if (quota.shown < 0 || quota.target < 0) quota.shown = quota.target;
        const auto period = window.value("window_minutes", nlohmann::json{});
        const int duration = period.is_number_integer() ? period.get<int>() : 0;
        std::string interval = key == "primary" ? "5 часов" : key == "secondary" ? "Неделя" : key;
        if (duration > 0 && duration != 300 && duration != 10080) {
            interval = duration % 60 == 0 ? std::to_string(duration / 60) + " ч" : std::to_string(duration) + " мин";
        }
        if (duration == 300) interval = "5 часов";
        if (duration == 10080) interval = "Неделя";
        set(quota.name, interval);
        const auto value_str = quota.target < 0 ? "Нет данных" : std::to_string(static_cast<int>(std::lround(quota.target))) + "%";
        quota.bar->setAccessibleName(QString::fromStdString(interval + " · " + value_str));
        quota.bar->setValue(static_cast<int>(std::lround(std::clamp(quota.shown, 0.0, 100.0) * 10.0)));
        const auto reset_time = window.value("resets_at", nlohmann::json{});
        const auto reset = reset_time.is_number_integer() ? reset_time.get<long long>() : 0LL;
        const auto minutes = std::max(0LL, (reset - static_cast<long long>(std::time(nullptr)) + 59) / 60);
        std::string when = "Сброс неизвестен";
        if (reset) {
            if (minutes > 1440) when = "Сброс через " + std::to_string(minutes / 1440) + " д";
            else if (minutes > 60) when = "Сброс через " + std::to_string(minutes / 60) + " ч " + std::to_string(minutes % 60) + " мин";
            else if (minutes > 0) when = "Сброс через " + std::to_string(minutes) + " мин";
            else when = "Ожидание обновления";
        }
        set(quota.reset, when);
        quota.bar->setVisible(quota.target >= 0);
        quota.ring->update();
    }

    for (int i = 0; i < 4; ++i) {
        const bool is_codex = i == 0;
        const bool is_agy = i == 1;
        const bool is_claude = i == 2;
        const auto preferred = is_codex ? EnvKind::CODEX_APP : is_agy ? EnvKind::ANTIGRAVITY_APP : is_claude ? EnvKind::CLAUDE_CLI : EnvKind::DEEPSEEK_HARNESS;
        const auto alt = is_codex ? EnvKind::CODEX_CLI : is_agy ? EnvKind::ANTIGRAVITY_CLI : is_claude ? EnvKind::CLAUDE_CLI : EnvKind::DEEPSEEK_HARNESS;
        const bool active_provider = is_codex ? is_codex_env(env) : is_agy ? is_antigravity_env(env) : is_claude ? is_claude_env(env) : is_deepseek_env(env);
        const auto env_status = tracking(active_provider ? env
            : (watcher->get_environment_context().processes.has_env(alt) &&
               !watcher->get_environment_context().processes.has_env(preferred))
                ? alt
                : preferred);
        const bool enabled = is_codex ? config.any_codex_enabled()
                           : is_agy ? config.any_antigravity_enabled()
                           : is_claude ? config.any_claude_enabled()
                           : config.any_deepseek_enabled();
        set(provider_state_[i], active_provider ? env_kind_label(env) + " · " + env_status : env_status);
        status_color(provider_state_[i], env_status);
        switches(provider_switch_[i], enabled);
    }
    hero_scene_->update();
    hero_art_->update();
}

void WelcomeWindow::paint_ambient_scene(QPainter& painter, QWidget* w, const Palette& p,
                                        const std::optional<Palette>& p2_opt, bool is_thinking, double success_until) {
    const double width = w->width();
    const double height = w->height();
    if (width < 1 || height < 1) return;
    const auto& a = pet_->appearance();
    const bool dual = p2_opt.has_value();
    const auto p2 = dual ? *p2_opt : p;
    const bool animated = a.animate && !a.power_save;
    const double now = monotonic();
    const double t = animated ? now * a.speed : 0.0;

    const auto derive_tones = [](const Palette& pal) {
        const auto accent = pal[Token::Accent];
        const auto tone = to_oklch(accent);
        const auto shade = mix(pal[Token::AccentGlow], from_oklch({0.42, std::min(0.12, tone.c), tone.h - 32.0}), 0.72);
        const auto horizon = from_oklch({0.74, std::min(0.15, tone.c * 1.25), tone.h - 13.0});
        return std::tuple{accent, shade, horizon, pal[Token::Background], pal[Token::AccentSecondary]};
    };
    const auto [accent, shade, horizon, base, light] = derive_tones(p);
    const auto [accent2, shade2, horizon2, base2, light2] = derive_tones(p2);

    painter.save();
    painter.scale(width / 420.0, height / 510.0);

    QPainterPath blob;
    blob.moveTo(6, 42);
    blob.cubicTo(28, -32, 122, 19, 202, 10);
    blob.cubicTo(317, -5, 410, 28, 409, 113);
    blob.cubicTo(406, 185, 365, 202, 399, 287);
    blob.cubicTo(430, 364, 420, 438, 355, 481);
    blob.cubicTo(293, 522, 249, 503, 191, 473);
    blob.cubicTo(121, 435, 29, 464, 8, 388);
    blob.cubicTo(-13, 310, 55, 254, 32, 175);
    blob.cubicTo(19, 130, -9, 84, 6, 42);
    blob.closeSubpath();
    painter.setClipPath(blob);

    const QRectF canvas(0, 0, 420, 510);
    if (dual) {
        QLinearGradient sky(0, 0, 420, 0);
        const auto left_sky = mix(base, shade, 0.58);
        const auto right_sky = mix(base2, shade2, 0.58);
        sky.setColorAt(0.0, qcolor(left_sky));
        sky.setColorAt(0.5, qcolor(mix(left_sky, right_sky, 0.5)));
        sky.setColorAt(1.0, qcolor(right_sky));
        painter.fillRect(canvas, sky);

        QLinearGradient depth(0, 0, 0, 460);
        depth.setColorAt(0.0, qcolor(mix(base, base2, 0.5), 0.28));
        depth.setColorAt(0.55, qcolor(mix(horizon, horizon2, 0.5), 0.18));
        depth.setColorAt(1.0, qcolor(mix(base, base2, 0.5), 0.38));
        painter.fillRect(canvas, depth);
    } else {
        QLinearGradient sky(0, 0, 50, 450);
        sky.setColorAt(0.0, qcolor(mix(base, shade, 0.60)));
        sky.setColorAt(0.60, qcolor(mix(shade, horizon, 0.27)));
        sky.setColorAt(1.0, qcolor(mix(base, shade, 0.30)));
        painter.fillRect(canvas, sky);
    }

    if (!a.power_save && a.glow > 0) {
        double strength = 0.77;
        if (animated && is_thinking) strength += 0.12 * std::sin(t * 2.15);
        if (animated && now < success_until) strength += (success_until - now) * 0.32;
        if (dual) {
            gradient_glow(painter, 130, 215, 195, accent, strength * a.glow * p.glow * 0.92);
            gradient_glow(painter, 290, 215, 195, accent2, strength * a.glow * p2.glow * 0.92);
        } else {
            gradient_glow(painter, 210, 212, 204, accent, strength * a.glow * p.glow);
        }
    }

    painter.save();
    painter.translate(210, 212);
    painter.scale(1.0, 510.0 * width / (420.0 * height));
    painter.setPen(Qt::NoPen);
    if (dual) {
        QLinearGradient halo(-157, 0, 157, 0);
        halo.setColorAt(0.0, qcolor(horizon, 0.56));
        halo.setColorAt(0.5, qcolor(mix(horizon, horizon2, 0.5), 0.56));
        halo.setColorAt(1.0, qcolor(horizon2, 0.56));
        painter.setBrush(halo);
        painter.drawEllipse(QPointF(0, 0), 157, 157);

        QLinearGradient sun(-122, -40, 122, 40);
        sun.setColorAt(0.0, qcolor(accent));
        sun.setColorAt(0.5, qcolor(mix(accent, accent2, 0.5)));
        sun.setColorAt(1.0, qcolor(accent2));
        painter.setBrush(sun);
        painter.drawEllipse(QPointF(0, 0), 122, 122);
    } else {
        painter.setBrush(qcolor(horizon, 0.56));
        painter.drawEllipse(QPointF(0, 0), 157, 157);

        QLinearGradient sun(0, -120, 0, 125);
        sun.setColorAt(0.0, qcolor(accent));
        sun.setColorAt(0.62, qcolor(mix(accent, light, 0.57)));
        sun.setColorAt(1.0, qcolor(mix(accent, shade, 0.62)));
        painter.setBrush(sun);
        painter.drawEllipse(QPointF(0, 0), 122, 122);
    }
    painter.restore();

    const auto ridge = [&](Color fill1, Color fill2, double y, double peak, double slope, double end) {
        QPainterPath path;
        path.moveTo(0, y);
        path.cubicTo(104, peak, 190, slope, 296, end);
        path.cubicTo(353, end - 37, 389, end - 32, 420, end - 62);
        path.lineTo(420, 510);
        path.lineTo(0, 510);
        path.closeSubpath();
        painter.setPen(Qt::NoPen);
        if (dual) {
            QLinearGradient grad(0, y, 420, y);
            grad.setColorAt(0.0, qcolor(fill1));
            grad.setColorAt(0.5, qcolor(mix(fill1, fill2, 0.5)));
            grad.setColorAt(1.0, qcolor(fill2));
            painter.setBrush(grad);
        } else {
            painter.setBrush(qcolor(fill1));
        }
        painter.drawPath(path);
    };
    ridge(mix(accent, horizon, 0.62), mix(accent2, horizon2, 0.62), 340, 248, 405, 330);
    ridge(mix(shade, horizon, 0.18), mix(shade2, horizon2, 0.18), 372, 307, 431, 382);
    ridge(mix(shade, base, 0.22), mix(shade2, base2, 0.22), 408, 326, 461, 421);
    ridge(mix(horizon, accent, 0.23), mix(horizon2, accent2, 0.23), 452, 364, 501, 455);
    ridge(mix(shade, horizon, 0.57), mix(shade2, horizon2, 0.57), 466, 380, 519, 477);

    const int count = std::clamp(static_cast<int>(14 * a.particles), 0, 14);
    for (int i = 0; i < count && !a.power_save; ++i) {
        const double x = (i % 2) ? 327.0 + (i * 29 % 66) : 48.0 + (i * 17 % 44);
        const double y = 78.0 + (i * 79 % 225) + std::sin(t * 0.72 + i) * 3.0;
        const double size = (i % 3 ? 3.0 : 6.0) * (1.0 + 0.14 * std::sin(t * 1.4 + i));
        QPainterPath star;
        star.moveTo(x, y - size);
        star.lineTo(x + size * 0.7, y);
        star.lineTo(x, y + size);
        star.lineTo(x - size * 0.7, y);
        star.closeSubpath();
        painter.setPen(Qt::NoPen);
        painter.setBrush(qcolor((dual && x >= 210.0) ? p2[Token::ParticleColor] : p[Token::ParticleColor], 0.86));
        painter.drawPath(star);
    }

    if ((p.particles == ParticleStyle::Orbit || (dual && p2.particles == ParticleStyle::Orbit)) && !a.power_save) {
        painter.save();
        painter.translate(210, 250);
        painter.rotate(-0.37 * 180.0 / pi);
        painter.scale(1.0, 0.42);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(qcolor(dual ? mix(light, light2, 0.5) : light, 0.54), 2.0));
        painter.drawEllipse(QPointF(0, 0), 197, 197);
        painter.restore();
    }
    painter.restore();
}

void WelcomeWindow::paint_hero_ambient(QPainter& painter, QWidget* w) {
    const auto& a = pet_->appearance();
    const bool dual = pet_->has_companion() && !pet_->get_companion_char_key().empty() &&
                      a.mode == ThemeMode::Automatic;
    const auto p = dual ? pet_->themes().character_palette(pet_->get_current_char_key()) : pet_->themes().palette();
    const std::optional<Palette> p2 = dual
        ? std::make_optional(pet_->themes().character_palette(pet_->get_companion_char_key()))
        : std::nullopt;
    const bool is_thinking = pet_->get_watcher()->current_session().state == TaskState::THINKING;
    paint_ambient_scene(painter, w, p, p2, is_thinking, success_until_);
}

void WelcomeWindow::paint_detail_ambient(QPainter& painter, QWidget* w) {
    if (preview_key_.empty()) return;
    paint_ambient_scene(painter, w, pet_->themes().palette(), std::nullopt, false, 0.0);
}

QWidget* WelcomeWindow::build_detail_character_menu() {
    auto* opener = new PanelButton();
    opener->setProperty("cls_panel_btn", true);
    opener->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
    auto* title_row = new QHBoxLayout(opener);
    title_row->setSpacing(6);
    opener->set_row_layout(title_row);
    style(opener, "scene-title");

    detail_scene_title_ = label("", "hero-name", false);
    detail_scene_title_->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto* chev = icon("chevron", 20);
    chev->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    title_row->addWidget(detail_scene_title_, 1, Qt::AlignVCenter);
    title_row->addWidget(chev, 0, Qt::AlignVCenter);
    opener->setToolTip(QStringLiteral("Переключить персонажа"));
    opener->setAccessibleName(QStringLiteral("Переключить персонажа"));

    detail_character_menu_ = new PanelPopup(win_);
    auto* menu_layout = new QVBoxLayout(detail_character_menu_->body());
    menu_layout->setContentsMargins(10, 10, 10, 10);
    menu_layout->setSpacing(6);

    auto* tab_row = box(Qt::Horizontal, 5);
    auto* tab_group = new QButtonGroup(detail_character_menu_);
    tab_group->setExclusive(true);
    auto* families = new QStackedWidget();
    std::vector<QPushButton*> family_tabs;
    std::vector<QScrollArea*> family_scrollers;

    const auto characters = list_character_infos();
    for (size_t fi = 0; fi < model_families.size(); ++fi) {
        const auto family = model_families[fi];
        const auto* fname = model_family_label(family);
        auto* tab = new QPushButton(QString::fromUtf8(fname));
        tab->setCheckable(true);
        tab->setCursor(Qt::PointingHandCursor);
        style(tab, "tab-btn");
        tab_group->addButton(tab, static_cast<int>(fi));
        family_tabs.push_back(tab);
        add(tab_row, tab);

        auto* list = box(Qt::Vertical, 3);
        bool populated = false;
        for (const auto& info : characters) {
            if (info.family != family) continue;
            populated = true;
            auto* item = button(info.title.c_str(), nullptr, "quiet");
            click(item, [this, id = info.key] {
                detail_character_menu_->hide();
                preview_character(id, true);
            });
            detail_character_items_.emplace_back(info.key, item);
            add(list, item);
        }
        if (!populated) add(list, label("Нет персонажей", "muted"));
        auto* scroller = scroll(list);
        scroller->setMinimumWidth(292);
        scroller->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        families->addWidget(scroller);
        family_scrollers.push_back(scroller);
    }

    auto fit_family = [this, families, family_scrollers](int idx) {
        if (idx < 0 || static_cast<size_t>(idx) >= family_scrollers.size()) return;
        families->setCurrentIndex(idx);
        QScrollArea* sc = family_scrollers[static_cast<size_t>(idx)];
        QWidget* content = sc ? sc->widget() : nullptr;
        int content_h = 36;
        if (content) {
            if (QLayout* cl = content->layout()) {
                cl->invalidate();
                cl->activate();
            }
            content_h = content->sizeHint().height() + 4;
        }
        const int max_list_h = std::clamp(height_ - 220, 180, 340);
        const int target_h = std::clamp(content_h, 36, max_list_h);
        sc->setVerticalScrollBarPolicy(content_h > max_list_h ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
        sc->setFixedHeight(target_h);
        families->setFixedHeight(target_h);
        if (detail_character_menu_->body() && detail_character_menu_->body()->layout()) {
            detail_character_menu_->body()->layout()->invalidate();
            detail_character_menu_->body()->layout()->activate();
        }
        if (detail_character_menu_->layout()) {
            detail_character_menu_->layout()->invalidate();
            detail_character_menu_->layout()->activate();
        }
        detail_character_menu_->adjustSize();
        detail_character_menu_->resize(detail_character_menu_->sizeHint());
    };

    QObject::connect(tab_group, &QButtonGroup::idClicked, families, [fit_family](int idx) {
        fit_family(idx);
    });
    menu_layout->addWidget(tab_row);
    menu_layout->addWidget(families);

    click(opener, [this, opener, family_tabs, fit_family] {
        if (preview_key_.empty()) return;
        const auto family = get_character_info(preview_key_).family;
        const auto fit = std::find(model_families.begin(), model_families.end(), family);
        const int fidx = fit != model_families.end() ? static_cast<int>(std::distance(model_families.begin(), fit)) : 0;
        if (fidx >= 0 && static_cast<size_t>(fidx) < family_tabs.size()) {
            family_tabs[static_cast<size_t>(fidx)]->setChecked(true);
        }
        for (const auto& [key, widget] : detail_character_items_) {
            style(widget, "search-hit", key == preview_key_);
        }
        fit_family(fidx);
        detail_character_menu_->popup_below(opener);
        fit_family(fidx);
        for (const auto& [key, widget] : detail_character_items_) {
            if (key == preview_key_) {
                widget->setFocus();
                break;
            }
        }
    });
    return opener;
}

void WelcomeWindow::paint_detail_dev_logo(QPainter& painter, QWidget* w) {
    static std::map<std::string, QImage> icon_cache;
    const std::string key = detail_dev_icon_key_.toStdString();
    if (key.empty() || !w) return;

    auto it = icon_cache.find(key);
    if (it == icon_cache.end()) {
        const char* rel = key == "openai" ? "model-icon/chatgpt.png"
                        : key == "google" ? "model-icon/gemini.png"
                        : key == "anthropic" ? "model-icon/claude.png"
                        : key == "deepseek" ? "model-icon/deepseek.png"
                        : nullptr;
        QImage img;
        if (rel) {
            const auto path = aigirl_asset(rel);
            if (!path.empty()) {
                QImage loaded(QString::fromStdString(path_utf8(path)));
                if (!loaded.isNull()) {
                    img = loaded.convertToFormat(QImage::Format_ARGB32_Premultiplied);
                    // chatgpt.png is pure black alpha mask; render crisp light mark on the dark badge.
                    if (key == "openai") {
                        QPainter tint(&img);
                        tint.setCompositionMode(QPainter::CompositionMode_SourceIn);
                        tint.fillRect(img.rect(), QColor(244, 245, 247));
                    }
                }
            }
        }
        it = icon_cache.emplace(key, std::move(img)).first;
    }

    if (!it->second.isNull()) {
        panel::sprite(painter, &it->second, 0.0, 0.0, w->width(), w->height());
        return;
    }

    // Fallback geometric mark if an external asset file is missing.
    painter.setRenderHint(QPainter::Antialiasing, true);
    const auto& pal = pet_->themes().palette();
    painter.setPen(Qt::NoPen);
    painter.setBrush(qcolor(pal[Token::Accent]));
    const double r = std::min(w->width(), w->height()) * 0.35;
    painter.drawEllipse(QPointF(w->width() / 2.0, w->height() / 2.0), r, r);
}

void WelcomeWindow::paint_detail_sprite(QPainter& painter, QWidget* w) {
    if (preview_key_.empty()) return;
    const double width = w->width();
    const double height = w->height();
    const QImage* image = nullptr;
    if (!preview_states_open_) {
        image = art_.get(preview_key_, "card");
        if (!image) image = art_.get(preview_key_, "idle");
    } else {
        image = art_.get(preview_key_, preview_pose_);
        if (!image) image = art_.get(preview_key_, "idle");
    }
    sprite(painter, image, width * 0.08, std::round(height * 0.028), width * 0.84, height * 0.94);
}

void WelcomeWindow::paint_hero_sprite(QPainter& painter, QWidget* w) {
    const double width = w->width();
    const double height = w->height();
    const auto primary_key = pet_->get_current_char_key();
    auto load_card_or_idle = [&](const std::string& key) -> const QImage* {
        const QImage* img = art_.get(key, "card");
        return img ? img : art_.get(key, "idle");
    };
    const auto sprite_aspect = [](const QImage* img) -> double {
        if (!img || img->isNull() || img->height() <= 0) return 0.52;
        return static_cast<double>(img->width()) / static_cast<double>(img->height());
    };
    const auto draw_on_baseline = [&](const QImage* img, double center_x, double baseline_y, double target_h) {
        if (!img || img->isNull() || target_h <= 0.0) return;
        const double draw_h = target_h;
        const double draw_w = draw_h * sprite_aspect(img);
        sprite(painter, img, center_x - draw_w * 0.5, std::round(baseline_y - draw_h), draw_w, draw_h);
    };

    const QImage* image = load_card_or_idle(primary_key);
    const auto comp_keys = pet_->get_companion_char_keys();
    if (comp_keys.size() >= 2) {
        const QImage* left_img = load_card_or_idle(comp_keys[0]);
        const QImage* right_img = load_card_or_idle(comp_keys[1]);
        const double baseline_y = std::round(height * 0.945);
        const double max_aspect = std::max({sprite_aspect(left_img), sprite_aspect(right_img), sprite_aspect(image)});
        const double target_h = std::min(height * 0.76, width * 0.64 / std::max(0.25, max_aspect));
        const double left_half = target_h * sprite_aspect(left_img) * 0.5;
        const double right_half = target_h * sprite_aspect(right_img) * 0.5;
        const double margin = width * 0.01;
        const double left_cx = std::max(left_half + margin, width * 0.22);
        const double right_cx = std::min(width - right_half - margin, width * 0.78);
        draw_on_baseline(left_img, left_cx, baseline_y, target_h);
        draw_on_baseline(right_img, right_cx, baseline_y, target_h);
        draw_on_baseline(image, width * 0.50, baseline_y, target_h);
        return;
    }
    if (!comp_keys.empty() && !comp_keys.front().empty()) {
        const QImage* sec_image = load_card_or_idle(comp_keys.front());
        const double baseline_y = std::round(height * 0.945);
        const double max_aspect = std::max(sprite_aspect(image), sprite_aspect(sec_image));
        const double target_h = std::min(height * 0.82, width * 0.64 / std::max(0.25, max_aspect));
        const double left_half = target_h * sprite_aspect(image) * 0.5;
        const double right_half = target_h * sprite_aspect(sec_image) * 0.5;
        const double margin = width * 0.01;
        const double left_cx = std::max(left_half + margin, width * 0.29);
        const double right_cx = std::min(width - right_half - margin, width * 0.71);
        draw_on_baseline(image, left_cx, baseline_y, target_h);
        draw_on_baseline(sec_image, right_cx, baseline_y, target_h);
        return;
    }
    sprite(painter, image, width * 0.08, std::round(height * 0.028), width * 0.84, height * 0.94);
}

void WelcomeWindow::paint_quota(QPainter& painter, QWidget* w, const Quota& q, size_t index) {
    const double cx = w->width() / 2.0;
    const double cy = w->height() / 2.0;
    const bool dual = pet_->has_companion() && !pet_->get_companion_char_key().empty() &&
                      pet_->appearance().mode == ThemeMode::Automatic;
    const auto p = dual ? pet_->themes().character_palette(pet_->get_current_char_key()) : pet_->themes().palette();
    const auto fill = (index % 2) ? p[Token::AccentSecondary] : p[Token::Accent];
    const QRectF ring_rect(cx - 32.0, cy - 32.0, 64.0, 64.0);

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(qcolor(fill, 0.21), 9.0));
    painter.drawEllipse(ring_rect);

    if (q.shown > 0.0) {
        QPen arc_pen(qcolor(fill), 9.0, Qt::SolidLine, Qt::RoundCap);
        painter.setPen(arc_pen);
        const int start_angle = 90 * 16;
        const int span_angle = static_cast<int>(std::lround(-360.0 * std::clamp(q.shown, 0.0, 100.0) / 100.0 * 16.0));
        painter.drawArc(ring_rect, start_angle, span_angle);
    }
    centered_text(painter,
                  q.shown >= 0.0 ? std::to_string(static_cast<int>(std::lround(q.shown))) + "%" : "—",
                  p[Token::TextPrimary], cx, cy, 16.0);
}

QWidget* WelcomeWindow::build_gallery() {
    gallery_stack_ = new QStackedWidget();

    // --- Page 0: Characters gallery grid ---
    auto* list_page = box(Qt::Vertical, 14);
    if (auto* ll = list_page->layout()) ll->setContentsMargins(14, 14, 18, 14);

    gallery_toolbar_ = box(Qt::Horizontal, 7);
    auto* filters = box(Qt::Horizontal, 5);
    filters_[0] = button("Все", nullptr, "family-filter");
    click(filters_[0], [this] {
        gallery_family_.reset();
        filter_gallery();
    });
    add(filters, filters_[0]);
    for (size_t i = 0; i < model_families.size(); ++i) {
        const auto family = model_families[i];
        filters_[i + 1] = button(model_family_label(family), nullptr, "family-filter");
        click(filters_[i + 1], [this, family] {
            gallery_family_ = family;
            filter_gallery();
        });
        add(filters, filters_[i + 1]);
    }
    add(gallery_toolbar_, filters);

    gallery_target_combo_ = combo({{"slot:0", "1-й агент"}, {"slot:1", "2-й агент"}});
    gallery_target_combo_->setMinimumWidth(135);
    gallery_target_combo_->setToolTip(QStringLiteral("Для какого агента выбирать персонажа"));
    gallery_target_combo_->hide();
    add(gallery_toolbar_, gallery_target_combo_);

    gallery_search_ = new QLineEdit();
    gallery_search_->setPlaceholderText(QStringLiteral("Имя или модель"));
    gallery_search_->setClearButtonEnabled(true);
    gallery_search_->setAccessibleName(QStringLiteral("Поиск персонажа"));
    QObject::connect(gallery_search_, &QLineEdit::textChanged, gallery_search_, [this](const QString& text) {
        gallery_query_ = text.toStdString();
        filter_gallery();
    });
    add(gallery_toolbar_, gallery_search_, true);
    add(list_page, gallery_toolbar_);

    gallery_ = new QWidget();
    gallery_grid_ = new QGridLayout(gallery_);
    gallery_grid_->setContentsMargins(0, 0, 0, 0);
    gallery_grid_->setHorizontalSpacing(12);
    gallery_grid_->setVerticalSpacing(12);

    const auto infos = list_character_infos();
    gallery_cards_.reserve(infos.size());
    for (size_t i = 0; i < infos.size(); ++i) {
        const auto& info = infos[i];
        auto* frame = card(4);
        frame->setParent(gallery_);
        if (auto* fl = frame->layout()) fl->setContentsMargins(10, 10, 10, 10);
        frame->setMinimumWidth(195);

        auto* drawing = new CanvasWidget();
        drawing->setMinimumSize(150, 118);
        drawing->setCursor(Qt::PointingHandCursor);
        drawing->on_paint = [this, idx = i](QPainter& painter, QWidget* w) {
            const auto& card_item = gallery_cards_[idx];
            paint_gallery(painter, w, card_item.info.key, card_item.hovered ? "thinking" : "idle", false);
        };
        drawing->on_hover = [this, idx = i](bool hovered) {
            if (idx < gallery_cards_.size()) {
                gallery_cards_[idx].hovered = hovered;
                gallery_cards_[idx].portrait->update();
            }
        };
        drawing->on_press = [this, key = info.key](QMouseEvent* event, QWidget*) {
            if (event && event->button() == Qt::LeftButton) {
                event->accept();
                preview_character(key);
            }
        };
        add(frame, drawing);

        auto* badge = label("", "tiny", false);
        style(badge, "accent-label");
        auto* title = box(Qt::Horizontal, 5);
        add(title, label(info.title.c_str(), "card-name"), true);
        add(title, badge);
        add(frame, title);

        auto* controls = box(Qt::Horizontal, 6);
        auto* preview = button("Просмотр", nullptr, "quiet");
        auto* select = button("Выбрать", nullptr, "primary");
        click(preview, [this, key = info.key] { preview_character(key); });
        click(select, [this, key = info.key] {
            clear_preview();
            const auto active_list = pet_->active_slots();
            if (active_list.size() >= 2) {
                const auto cid = combo_id(gallery_target_combo_);
                size_t idx = 0;
                if (cid.rfind("slot:", 0) == 0) {
                    const int parsed = std::atoi(cid.c_str() + 5);
                    if (parsed >= 0 && static_cast<size_t>(parsed) < active_list.size()) {
                        idx = static_cast<size_t>(parsed);
                    }
                }
                pet_->select_character_for(active_list[idx].env, key);
            } else {
                pet_->select_character(key);
            }
            refresh();
        });
        add(controls, preview, true);
        add(controls, select);
        add(frame, controls);
        gallery_cards_.push_back({info, frame, drawing, badge, false, true});
    }

    gallery_empty_ = label("Нет совпадений. Измените запрос или выберите «Все».", "muted");
    gallery_empty_->hide();
    add(list_page, gallery_empty_);
    add(list_page, gallery_);
    if (auto* pl = dynamic_cast<QVBoxLayout*>(list_page->layout())) pl->addStretch(1);
    relayout_gallery();

    gallery_scroller_ = scroll(list_page);
    gallery_stack_->addWidget(gallery_scroller_);

    // --- Page 1: Individual character info card + state viewer ---
    detail_columns_ = box(Qt::Horizontal, 20);
    if (auto* dl = detail_columns_->layout()) dl->setContentsMargins(14, 14, 18, 14);

    // Left central scene matching the Home page
    detail_scene_ = new CanvasWidget();
    detail_scene_->setMinimumSize(240, 354);
    detail_scene_->on_paint = [this](QPainter& painter, QWidget* w) { paint_detail_ambient(painter, w); };
    auto* scene_layout = new QVBoxLayout(detail_scene_);
    scene_layout->setContentsMargins(16, 12, 12, 13);
    scene_layout->setSpacing(0);

    scene_layout->addWidget(build_detail_character_menu(), 0, Qt::AlignLeft);

    detail_art_ = new CanvasWidget();
    detail_art_->on_paint = [this](QPainter& painter, QWidget* w) { paint_detail_sprite(painter, w); };
    scene_layout->addWidget(detail_art_, 1);

    detail_back_btn_ = button("Вернуться", "chevron-left", "back-pill");
    detail_back_btn_->setToolTip(QStringLiteral("Вернуться в галерею персонажей · Esc"));
    click(detail_back_btn_, [this] { clear_preview(); });
    scene_layout->addWidget(detail_back_btn_, 0, Qt::AlignLeft);
    add(detail_columns_, detail_scene_, true);

    // Right information / state viewer card
    detail_card_ = card(0);
    if (auto* cl = detail_card_->layout()) cl->setContentsMargins(16, 16, 16, 16);
    detail_right_stack_ = new QStackedWidget();

    // Right Sub-page 0: Model Information Card
    auto* info_page = box(Qt::Vertical, 10);

    auto* header_row = box(Qt::Horizontal, 11);
    auto* dev_mark = box(Qt::Horizontal, 0);
    dev_mark->setFixedSize(42, 42);
    if (auto* ml = dev_mark->layout()) ml->setContentsMargins(7, 7, 7, 7);
    style(dev_mark, "dev-badge");
    detail_dev_logo_ = new CanvasWidget();
    detail_dev_logo_->on_paint = [this](QPainter& painter, QWidget* w) { paint_detail_dev_logo(painter, w); };
    add(dev_mark, detail_dev_logo_, true);
    add(header_row, dev_mark, false, Qt::AlignVCenter);

    auto* title_col = box(Qt::Vertical, 2);
    detail_model_name_ = label("", "detail-title", true);
    detail_model_name_->setWordWrap(true);
    detail_model_name_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    detail_developer_ = label("", "muted", true);
    add(title_col, detail_model_name_);
    add(title_col, detail_developer_);
    add(header_row, title_col, true, Qt::AlignVCenter);
    add(info_page, header_row);

    add(info_page, separator(Qt::Horizontal));

    auto* about_block = box(Qt::Vertical, 4);
    add(about_block, label("О модели", "detail-heading", false));
    detail_description_ = label("", "detail-body", true);
    detail_description_->setWordWrap(true);
    detail_description_->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    add(about_block, detail_description_);
    add(info_page, about_block);

    auto* meta_block = box(Qt::Vertical, 7);
    const auto make_meta_row = [&](const char* glyph, const char* key_text, QLabel*& val_out, bool wrap) {
        auto* row = box(Qt::Horizontal, 7);
        auto* ic = icon(glyph, 15);
        style(ic, "accent-icon");
        auto* key_lbl = label(key_text, "meta-key", false);
        val_out = label("", "meta-val", true);
        if (wrap) {
            val_out->setWordWrap(true);
            val_out->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        }
        const Qt::Alignment align = wrap ? Qt::AlignTop : Qt::AlignVCenter;
        add(row, ic, false, align);
        add(row, key_lbl, false, align);
        add(row, val_out, true, align);
        add(meta_block, row);
    };
    make_meta_row("calendar", "Дата выпуска:", detail_release_date_, false);
    make_meta_row("bolt", "Класс:", detail_class_, false);
    make_meta_row("layers", "Специализация:", detail_specialization_, true);

    auto* strengths_block = box(Qt::Vertical, 5);
    auto* strengths_hdr = box(Qt::Horizontal, 7);
    auto* strengths_ic = icon("grid", 15);
    style(strengths_ic, "accent-icon");
    add(strengths_hdr, strengths_ic, false, Qt::AlignVCenter);
    add(strengths_hdr, label("Сильные стороны:", "meta-key", false), false, Qt::AlignVCenter);
    add(strengths_block, strengths_hdr);

    detail_strengths_box_ = new QWidget();
    detail_strengths_box_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    detail_strengths_layout_ = new FlowLayout(detail_strengths_box_, 0, 6, 6);
    add(strengths_block, detail_strengths_box_);
    add(meta_block, strengths_block);
    add(info_page, meta_block);

    if (auto* ipl = dynamic_cast<QVBoxLayout*>(info_page->layout())) {
        ipl->addStretch(1);
    }

    add(info_page, separator(Qt::Horizontal));

    detail_states_btn_ = new PanelButton();
    detail_states_btn_->setProperty("cls_panel_btn", true);
    auto* states_btn_row = new QHBoxLayout(detail_states_btn_);
    states_btn_row->setSpacing(9);
    detail_states_btn_->set_row_layout(states_btn_row);
    style(detail_states_btn_, "primary");
    style(detail_states_btn_, "action-btn");
    detail_states_btn_->setMinimumHeight(44);
    detail_states_btn_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* states_ic = icon("activity", 19);
    states_ic->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto* states_txt = label("Просмотр состояний", nullptr, false);
    states_txt->setAlignment(Qt::AlignCenter);
    states_txt->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    auto* states_chev = icon("chevron-right", 17);
    states_chev->setAttribute(Qt::WA_TransparentForMouseEvents, true);
    states_btn_row->addWidget(states_ic, 0, Qt::AlignVCenter);
    states_btn_row->addWidget(states_txt, 1, Qt::AlignVCenter);
    states_btn_row->addWidget(states_chev, 0, Qt::AlignVCenter);
    detail_states_btn_->setAccessibleName(QStringLiteral("Просмотр состояний"));
    click(detail_states_btn_, [this] { open_state_viewer(); });
    add(info_page, detail_states_btn_);

    detail_right_stack_->addWidget(info_page);

    // Right Sub-page 1: Interactive Character State Viewer
    auto* states_page = box(Qt::Vertical, 10);

    auto* states_top = box(Qt::Horizontal, 8);
    auto* back_to_card = button("К описанию", "chevron-left", "quiet");
    back_to_card->setToolTip(QStringLiteral("Вернуться к карточке модели · Esc"));
    click(back_to_card, [this] { close_state_viewer(); });
    detail_states_count_ = label("", "muted", false);
    add(states_top, back_to_card, false, Qt::AlignVCenter);
    if (auto* stl = dynamic_cast<QHBoxLayout*>(states_top->layout())) stl->addStretch(1);
    add(states_top, detail_states_count_, false, Qt::AlignVCenter);
    add(states_page, states_top);

    auto* states_hdr = box(Qt::Vertical, 2);
    add(states_hdr, label("Просмотр состояний", "detail-heading", false));
    detail_active_pose_ = label("", "accent-label", true);
    add(states_hdr, detail_active_pose_);
    add(states_page, states_hdr);

    add(states_page, separator(Qt::Horizontal));

    detail_poses_box_ = new QWidget();
    detail_poses_grid_ = new QGridLayout(detail_poses_box_);
    detail_poses_grid_->setContentsMargins(0, 0, 2, 0);
    detail_poses_grid_->setHorizontalSpacing(7);
    detail_poses_grid_->setVerticalSpacing(7);
    auto* poses_wrap = box(Qt::Vertical, 0);
    add(poses_wrap, detail_poses_box_);
    if (auto* pwl = dynamic_cast<QVBoxLayout*>(poses_wrap->layout())) pwl->addStretch(1);
    auto* poses_scroller = scroll(poses_wrap);
    poses_scroller->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    add(states_page, poses_scroller, true);

    add(states_page, separator(Qt::Horizontal));

    auto* states_done = button("Вернуться к описанию", "chevron-left");
    states_done->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    click(states_done, [this] { close_state_viewer(); });
    add(states_page, states_done);

    detail_right_stack_->addWidget(states_page);
    add(detail_card_, detail_right_stack_, true);
    add(detail_columns_, detail_card_);

    detail_scroller_ = scroll(detail_columns_);
    gallery_stack_->addWidget(detail_scroller_);
    gallery_stack_->setCurrentIndex(0);
    return gallery_stack_;
}

void WelcomeWindow::relayout_gallery() {
    if (!gallery_grid_) return;
    while (QLayoutItem* item = gallery_grid_->takeAt(0)) {
        delete item;
    }
    const int cols = std::max(1, gallery_cols_);
    int slot = 0;
    for (auto& item : gallery_cards_) {
        if (item.visible) {
            gallery_grid_->addWidget(item.frame, slot / cols, slot % cols);
            ++slot;
        }
        if (item.frame->parentWidget()) {
            item.frame->setVisible(item.visible);
        }
    }
    for (int c = 0; c < 3; ++c) {
        gallery_grid_->setColumnStretch(c, c < cols ? 1 : 0);
    }
}

void WelcomeWindow::filter_gallery() {
    clear_preview();
    bool found = false;
    const QString q = QString::fromStdString(gallery_query_).trimmed();
    for (auto& item : gallery_cards_) {
        const auto& info = item.info;
        const bool family = !gallery_family_ || info.family == *gallery_family_;
        const QString text = QString::fromStdString(info.title + " " + model_family_label(info.family) + " " + info.key);
        const bool match = family && (q.isEmpty() || text.contains(q, Qt::CaseInsensitive));
        item.visible = match;
        found |= match;
    }
    gallery_empty_->setVisible(!found);
    relayout_gallery();
    refresh_gallery();
}

void WelcomeWindow::paint_gallery(QPainter& painter, QWidget* w, const std::string& key, const std::string& pose, bool preview) {
    const double width = w->width();
    const double height = w->height();
    if (width <= 0 || height <= 0) return;
    const auto palette = pet_->themes().character_palette(key);

    painter.save();
    QPainterPath clip;
    clip.addRoundedRect(QRectF(0, 0, width, height), 11, 11);
    painter.setClipPath(clip);

    painter.setPen(Qt::NoPen);
    painter.setBrush(qcolor(palette[Token::Background]));
    painter.drawRect(QRectF(0, 0, width, height));

    gradient_glow(painter, width * 0.5, height * 0.49, std::min(width * 0.68, height * 0.7),
                  palette[Token::AccentGlow], std::min(palette.glow, 0.8) * (preview ? 0.92 : 0.78));

    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(qcolor(palette[Token::ParticleColor], 0.23), 1.0));
    painter.drawEllipse(QPointF(width * 0.5, height * 0.52), height * 0.36, height * 0.36);

    const QImage* image = art_.get(key, pose);
    if (!image) image = art_.get(key, "idle");
    sprite(painter, image, 8, 7, width - 16, height - 14);
    painter.restore();
}

void WelcomeWindow::refresh_gallery() {
    style(filters_[0], "primary", !gallery_family_);
    for (size_t i = 0; i < model_families.size(); ++i) {
        style(filters_[i + 1], "primary", gallery_family_ == model_families[i]);
    }
    const auto active_list = pet_->active_slots();
    const bool multi = active_list.size() >= 2;
    auto prov_label = [](EnvKind e) { return std::string(env_provider_label(e)); };
    if (gallery_target_combo_) {
        if (multi) {
            std::string targets_key;
            for (const auto& slot : active_list) {
                if (!targets_key.empty()) targets_key += "|";
                targets_key += prov_label(slot.env);
            }
            if (gallery_targets_key_ != targets_key) {
                const std::string keep = combo_id(gallery_target_combo_).empty() ? "slot:0" : combo_id(gallery_target_combo_);
                gallery_targets_key_ = targets_key;
                updating_ = true;
                combo_clear(gallery_target_combo_);
                for (size_t i = 0; i < active_list.size(); ++i) {
                    combo_append(gallery_target_combo_, "slot:" + std::to_string(i), "Для: " + prov_label(active_list[i].env));
                }
                active(gallery_target_combo_, keep);
                updating_ = false;
            }
            gallery_target_combo_->show();
        } else {
            gallery_target_combo_->hide();
        }
    }
    for (auto& item : gallery_cards_) {
        size_t matches = 0;
        std::string badge_text;
        for (const auto& slot : active_list) {
            if (slot.char_key != item.info.key) continue;
            ++matches;
            if (!multi) {
                badge_text = "Активен";
            } else {
                if (!badge_text.empty()) badge_text += " · ";
                badge_text += prov_label(slot.env);
            }
        }
        if (multi && matches == active_list.size()) {
            badge_text = active_list.size() >= 3 ? "Все" : "Обе";
        }
        style(item.frame, "active-card", matches > 0);
        set(item.status, badge_text);
        if (item.portrait->isVisible()) item.portrait->update();
    }
}

void WelcomeWindow::preview_character(const std::string& id, bool keep_states_mode) {
    if (id.empty()) return;
    const std::string prev_pose = keep_states_mode ? preview_pose_ : "idle";
    const bool stay_in_states = keep_states_mode && preview_states_open_;
    if (gallery_scroller_ && preview_key_.empty()) {
        gallery_scroll_ = gallery_scroller_->verticalScrollBar()->value();
    }
    const auto comp_keys = pet_->get_companion_char_keys();
    const bool prev_is_companion = std::find(comp_keys.begin(), comp_keys.end(), preview_key_) != comp_keys.end();
    if (!preview_key_.empty() && preview_key_ != id &&
        preview_key_ != pet_->get_current_char_key() &&
        !prev_is_companion) {
        art_.release_poses(preview_key_, true);
    }

    preview_key_ = id;
    preview_states_open_ = stay_in_states;
    pet_->themes().preview_character(id);

    const auto info = get_character_info(id);
    const auto meta = get_model_metadata(id);

    set(detail_scene_title_, info.title);
    detail_scene_title_->setToolTip(QString::fromStdString(meta.display_name));
    if (detail_scene_title_) {
        detail_scene_title_->adjustSize();
        detail_scene_title_->updateGeometry();
        if (auto* opener = detail_scene_title_->parentWidget()) {
            if (auto* ol = opener->layout()) {
                ol->invalidate();
                ol->activate();
            }
            opener->updateGeometry();
            opener->adjustSize();
            if (auto* sp = opener->parentWidget(); sp && sp->layout()) {
                sp->layout()->invalidate();
                sp->layout()->activate();
            }
        }
    }

    const std::string full_name = meta.display_name.empty() ? info.title : meta.display_name;
    set(detail_model_name_, full_name);
    detail_model_name_->setToolTip(QString::fromStdString(full_name));

    set(detail_developer_, meta.developer);
    set(detail_description_, meta.description);
    set(detail_release_date_, format_release_date(meta.release_date));
    set(detail_class_, meta.model_class.empty() ? "Не указан" : meta.model_class);
    set(detail_specialization_, meta.specialization.empty() ? "Не указана" : meta.specialization);

    const std::string_view dev_ic = developer_logo_icon(meta.developer, meta.family);
    detail_dev_icon_key_ = QString::fromLatin1(dev_ic.data(), static_cast<qsizetype>(dev_ic.size()));
    if (detail_dev_logo_) detail_dev_logo_->update();

    // Rebuild dynamic strength tag pills cleanly.
    if (detail_strengths_layout_) {
        while (QLayoutItem* item = detail_strengths_layout_->takeAt(0)) {
            if (QWidget* w = item->widget()) delete w;
            delete item;
        }
        if (meta.strengths.empty()) {
            auto* tag = label("Не указаны", "tag-pill", false);
            tag->setContentsMargins(8, 3, 8, 3);
            detail_strengths_layout_->addWidget(tag);
        } else {
            for (const auto& s : meta.strengths) {
                auto* tag = label(s.c_str(), "tag-pill", false);
                tag->setContentsMargins(8, 3, 8, 3);
                detail_strengths_layout_->addWidget(tag);
            }
        }
        apply_theme_style(detail_strengths_box_);
        detail_strengths_box_->updateGeometry();
    }

    // Rebuild dynamic pose list from actually available sprite files for this character.
    detail_pose_buttons_.clear();
    if (detail_poses_grid_) {
        while (QLayoutItem* item = detail_poses_grid_->takeAt(0)) {
            if (QWidget* w = item->widget()) delete w;
            delete item;
        }
        const auto poses = art_.poses(id);
        set(detail_states_count_, std::to_string(poses.size()) + " поз");
        for (size_t i = 0; i < poses.size(); ++i) {
            const auto& pose = poses[i];
            const char* pretty = pose_text(pose);
            const std::string caption = (pretty && *pretty) ? pretty : pose;
            auto* btn = new PanelButton();
            btn->setProperty("cls_panel_btn", true);
            auto* brow = new QHBoxLayout(btn);
            brow->setSpacing(6);
            btn->set_row_layout(brow);
            style(btn, "pose-btn");
            auto* blbl = label(caption.c_str(), nullptr, true);
            blbl->setAlignment(Qt::AlignCenter);
            blbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
            brow->addWidget(blbl, 1, Qt::AlignVCenter);
            btn->setAccessibleName(QString::fromStdString(caption));
            btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            btn->setToolTip(QString::fromStdString(caption));
            click(btn, [this, pose] { set_preview_pose(pose); });
            detail_poses_grid_->addWidget(btn, static_cast<int>(i / 2), static_cast<int>(i % 2));
            detail_pose_buttons_.emplace_back(pose, btn);
        }
        detail_poses_grid_->setColumnStretch(0, 1);
        detail_poses_grid_->setColumnStretch(1, 1);
        apply_theme_style(detail_poses_box_);
        if (detail_states_btn_) detail_states_btn_->setEnabled(!poses.empty());
    }

    std::string initial_pose = "idle";
    if (stay_in_states) {
        const auto poses = art_.poses(id);
        if (std::find(poses.begin(), poses.end(), prev_pose) != poses.end()) {
            initial_pose = prev_pose;
        }
    }
    set_preview_pose(initial_pose);
    if (detail_right_stack_) detail_right_stack_->setCurrentIndex(stay_in_states ? 1 : 0);
    if (detail_scroller_ && !stay_in_states) detail_scroller_->verticalScrollBar()->setValue(0);
    if (gallery_stack_) gallery_stack_->setCurrentIndex(1);
    if (detail_scene_) detail_scene_->update();
    if (detail_art_) detail_art_->update();
}

void WelcomeWindow::open_state_viewer() {
    if (preview_key_.empty() || !detail_right_stack_) return;
    preview_states_open_ = true;
    set_preview_pose(preview_pose_.empty() ? "idle" : preview_pose_);
    detail_right_stack_->setCurrentIndex(1);
}

void WelcomeWindow::close_state_viewer() {
    if (!preview_states_open_) return;
    preview_states_open_ = false;
    set_preview_pose("idle");
    if (detail_right_stack_) detail_right_stack_->setCurrentIndex(0);
}

void WelcomeWindow::set_preview_pose(const std::string& pose) {
    preview_pose_ = pose.empty() ? "idle" : pose;
    const char* pretty = pose_text(preview_pose_);
    const std::string caption = (pretty && *pretty) ? pretty : preview_pose_;
    set(detail_active_pose_, "Текущее состояние: " + caption);
    for (const auto& [p, btn] : detail_pose_buttons_) {
        style(btn, "primary", p == preview_pose_);
    }
    if (detail_art_) detail_art_->update();
}

void WelcomeWindow::clear_preview() {
    if (detail_character_menu_) detail_character_menu_->hide();
    if (preview_key_.empty()) return;
    const std::string prev_key = preview_key_;
    preview_key_.clear();
    preview_pose_ = "idle";
    preview_states_open_ = false;
    pet_->themes().preview_character("");

    // Release non-idle preview pose images when leaving preview (unless actively used by any mascot).
    const auto comp_keys = pet_->get_companion_char_keys();
    const bool used_by_companion = std::find(comp_keys.begin(), comp_keys.end(), prev_key) != comp_keys.end();
    if (prev_key != pet_->get_current_char_key() && !used_by_companion) {
        art_.release_poses(prev_key, true);
    }

    detail_pose_buttons_.clear();
    if (detail_poses_grid_) {
        while (QLayoutItem* item = detail_poses_grid_->takeAt(0)) {
            if (QWidget* w = item->widget()) delete w;
            delete item;
        }
    }
    if (detail_strengths_layout_) {
        while (QLayoutItem* item = detail_strengths_layout_->takeAt(0)) {
            if (QWidget* w = item->widget()) delete w;
            delete item;
        }
    }
    if (detail_right_stack_) detail_right_stack_->setCurrentIndex(0);
    if (gallery_stack_) gallery_stack_->setCurrentIndex(0);
    if (gallery_scroller_) {
        gallery_scroller_->verticalScrollBar()->setValue(gallery_scroll_);
    }
}

QWidget* WelcomeWindow::build_connections() {
    auto* page = box(Qt::Vertical, 13);
    auto* monitors = card(5);
    add(monitors, label("Источники", "section"));
    for (size_t i = 0; i < environments.size(); ++i) {
        auto* row = box(Qt::Horizontal, 10);
        style(row, "setting");
        add(row, make_agent_icon_widget(i < 2 ? 0 : i < 4 ? 1 : i == 4 ? 2 : 3, 22), false, Qt::AlignVCenter);
        add(row, label(env_titles[i]), true, Qt::AlignVCenter);
        connection_state_[i] = label("", "muted", false);
        add(row, connection_state_[i], false, Qt::AlignVCenter);

        connection_dir_btn_[i] = button(nullptr, "folder", "quiet");
        style(connection_dir_btn_[i], "icon-compact");
        connection_dir_btn_[i]->setAccessibleName(QString::fromStdString(std::string("Выбрать директорию · ") + env_titles[i]));
        click(connection_dir_btn_[i], [this, env = environments[i]] { choose_source_dir(env); });
        add(row, connection_dir_btn_[i], false, Qt::AlignVCenter);

        connection_dir_reset_[i] = button(nullptr, "close", "quiet");
        style(connection_dir_reset_[i], "icon-compact");
        connection_dir_reset_[i]->setToolTip(QStringLiteral("Сбросить директорию на автовыбор"));
        connection_dir_reset_[i]->setAccessibleName(QString::fromStdString(std::string("Сбросить директорию · ") + env_titles[i]));
        connection_dir_reset_[i]->hide();
        click(connection_dir_reset_[i], [this, env = environments[i]] {
            auto config = pet_->get_watcher()->get_config();
            config.set_source_dir(env, {});
            pet_->apply_binding(config);
        });
        add(row, connection_dir_reset_[i], false, Qt::AlignVCenter);

        connection_switch_[i] = new ToggleSwitch();
        connection_switch_[i]->setAccessibleName(QString::fromUtf8(env_titles[i]));
        add(row, connection_switch_[i], false, Qt::AlignVCenter);
        add(monitors, row);
        toggle(connection_switch_[i], [this, env = environments[i]](bool on) {
            if (!updating_) toggle_environment(env, on);
        });
    }
    auto* claude_lim_row = box(Qt::Horizontal, 10);
    style(claude_lim_row, "setting");
    add(claude_lim_row, icon("activity", 20), false, Qt::AlignVCenter);
    add(claude_lim_row, label("Квоты Claude Code (statusLine)"), true, Qt::AlignVCenter);
    claude_hook_state_ = label("", "muted", false);
    add(claude_lim_row, claude_hook_state_, false, Qt::AlignVCenter);
    claude_hook_conn_btn_ = button("Подключить", nullptr, "quiet");
    claude_hook_conn_btn_->setToolTip(QStringLiteral("Перехватывает официальный JSON statusLine от Claude Code для отображения 5ч и недельных квот (API-ключ не нужен)"));
    click(claude_hook_conn_btn_, [this] {
        auto watcher = pet_->get_watcher();
        const auto home = watcher->get_source_dir(EnvKind::CLAUDE_CLI);
        std::string err;
        const bool installed = ClaudeMonitor::is_limits_hook_installed(home);
        const bool ok = installed
            ? ClaudeMonitor::remove_limits_hook(home, err)
            : ClaudeMonitor::install_limits_hook(home, err);
        if (ok) {
            claude_hook_error_.clear();
            watcher->refresh_claude_limits();
        } else {
            claude_hook_error_ = err;
        }
        refresh();
    });
    add(claude_lim_row, claude_hook_conn_btn_, false, Qt::AlignVCenter);
    claude_lim_row->hide();
    add(monitors, claude_lim_row);
    add(page, monitors);

    auto* routing = card(8);
    add(routing, label("Привязка", "section"));
    binding_combo_ = combo();
    binding_combo_->setMinimumWidth(220);
    combo_append(binding_combo_, "auto", "Автоматически");
    for (size_t i = 0; i < environments.size(); ++i) {
        combo_append(binding_combo_, env_kind_to_string(environments[i]), env_titles[i]);
    }
    const std::string comp_name = pet_->get_hyprland().compositor_name();
    combo_append(binding_combo_, "window", "К окну (" + comp_name + ")");
    setting(routing, "Рабочая среда", binding_combo_);
    change(binding_combo_, [this](std::string id) {
        if (updating_) return;
        auto config = pet_->get_watcher()->get_config();
        const auto target = string_to_binding_target(id);
        if (!target) return;
        if (*target == BindingTarget::BOUND_WINDOW && config.window.empty()) {
            apply_window_binding();
            return;
        }
        config.target = *target;
        pet_->apply_binding(config);
    });

    auto* row = box(Qt::Horizontal, 7);
    window_combo_ = combo();
    window_combo_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    window_combo_->setToolTip(QString::fromStdString("Открытое окно (" + comp_name + ")"));
    window_combo_->setAccessibleName(QStringLiteral("Окно для привязки"));

    window_env_ = combo();
    window_env_->setMinimumWidth(165);
    window_env_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    window_env_->setAccessibleName(QStringLiteral("Среда выбранного окна"));
    combo_append(window_env_, "auto", "Определять автоматически");
    for (size_t i = 0; i < environments.size(); ++i) {
        combo_append(window_env_, env_kind_to_string(environments[i]), env_titles[i]);
    }
    active(window_env_, "auto");

    auto* reload = button(nullptr, "reload");
    reload->setToolTip(QStringLiteral("Обновить список окон"));
    reload->setAccessibleName(QStringLiteral("Обновить список окон"));
    click(reload, [this] { refresh_window_list(); });

    attach_ = button("Привязать", nullptr, "primary");
    attach_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    click(attach_, [this] { apply_window_binding(); });

    add(row, window_combo_, true);
    add(row, window_env_);
    add(row, reload);
    add(row, attach_);
    add(routing, row);

    workspace_entry_ = new QLineEdit();
    workspace_entry_->setPlaceholderText(QStringLiteral("Путь к проекту (необязательно)"));
    workspace_entry_->setMinimumWidth(260);
    setting(routing, "Каталог проекта", workspace_entry_);
    if (QWidget* workspace_row = workspace_entry_->parentWidget()) {
        workspace_row->hide();
    }

    follow_monitor_ = new ToggleSwitch();
    setting(routing, "Следовать за монитором IDE", follow_monitor_);
    if (QWidget* follow_row = follow_monitor_->parentWidget()) {
        follow_row->hide();
    }
    toggle(follow_monitor_, [this](bool on) {
        if (!updating_) pet_->set_follow_bound_monitor(on);
    });

    session_combo_ = combo();
    setting(routing, "Сессия Codex", session_combo_);
    change(session_combo_, [this](std::string id) {
        if (!updating_) pet_->select_codex_session(id);
    });
    if (QWidget* session_row = session_combo_->parentWidget()) {
        session_row->hide();
    }

    auto* controls = box(Qt::Horizontal, 7);
    auto* reset = button("Включить все источники и автовыбор");
    click(reset, [this] {
        auto config = pet_->get_watcher()->get_config();
        config.target = BindingTarget::AUTO;
        config.window = {};
        config.codex_session_id.clear();
        config.track_codex_app = config.track_codex_cli = config.track_antigravity_app =
            config.track_antigravity_cli = config.track_claude_cli = true;
        pet_->apply_binding(config);
    });
    auto* diagnostic = button("Диагностика", "settings");
    click(diagnostic, [this] {
        if (diagnostics_->isVisible()) diagnostics_->hide();
        else open_diagnostics();
    });
    add(controls, reset);
    add(controls, diagnostic);
    if (auto* cl = dynamic_cast<QHBoxLayout*>(controls->layout())) cl->addStretch(1);
    controls->hide();
    add(routing, controls);
    add(page, routing);

    diagnostics_ = card(8);
    add(diagnostics_, label("Диагностика", "section"));
    diagnostics_view_ = new QPlainTextEdit();
    diagnostics_view_->setReadOnly(true);
    diagnostics_view_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    diagnostics_view_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    diagnostics_view_->setFixedHeight(230);
    add(diagnostics_, diagnostics_view_);
    diagnostics_->hide();
    add(page, diagnostics_);
    if (auto* pl = dynamic_cast<QVBoxLayout*>(page->layout())) pl->addStretch(1);
    return page;
}

void WelcomeWindow::open_diagnostics() {
    if (page_ != "connections") select_page("connections");
    diagnostics_->show();
    const bool was_updating = updating_;
    updating_ = true;
    refresh_connections();
    updating_ = was_updating;
    if (connections_scroller_) {
        auto* sb = connections_scroller_->verticalScrollBar();
        sb->setValue(sb->maximum());
    }
}

std::string WelcomeWindow::tracking(EnvKind env) const {
    const auto watcher = pet_->get_watcher();
    if (!watcher->get_config().is_env_enabled(env)) return "Отслеживание отключено";
    const auto session = watcher->environment_session(env);
    if (watcher->connection_error(env)) return "Ошибка подключения";
    const bool discovered = watcher->get_environment_context().processes.has_env(env);
    const bool confirmed = session.has_rollout || (!session.id.empty() && session.state != TaskState::UNKNOWN);
    if (!discovered && !(confirmed && task_is_active(session.state))) return "Приложение не запущено";
    if (!confirmed) return "Приложение обнаружено";
    if (session.model.empty()) return "Модель не определена";
    return "Отслеживание активно";
}

void WelcomeWindow::close_dir_dialog() {
    if (dir_dialog_) {
        QFileDialog* dialog = dir_dialog_;
        dir_dialog_ = nullptr;
        dialog->close();
        dialog->deleteLater();
    }
}

void WelcomeWindow::choose_source_dir(EnvKind env) {
    close_dir_dialog();
    const auto idx = static_cast<size_t>(std::distance(
        environments.begin(), std::find(environments.begin(), environments.end(), env)));
    const std::string title = std::string("Директория данных · ") + env_titles[idx];

    auto* dialog = new QFileDialog(win_);
    dialog->setAttribute(Qt::WA_DeleteOnClose, true);
    dialog->setWindowTitle(QString::fromStdString(title));
    dialog->setFileMode(QFileDialog::Directory);
    dialog->setOption(QFileDialog::ShowDirsOnly, true);
    dialog->setOption(QFileDialog::DontUseNativeDialog, true);
    dialog->setFilter(QDir::AllDirs | QDir::NoDotAndDotDot | QDir::Hidden);
    dialog->setLabelText(QFileDialog::Accept, QStringLiteral("Выбрать"));
    dialog->setLabelText(QFileDialog::Reject, QStringLiteral("Отмена"));

    const auto watcher = pet_->get_watcher();
    const auto manual = watcher->get_config().source_dir(env);
    std::string initial = !manual.empty() ? manual : watcher->get_source_dir(env);
    std::error_code ec;
    if (initial.empty() || !std::filesystem::is_directory(utf8_to_path(initial), ec)) {
        initial = user_home_dir();
    }
    if (!initial.empty()) {
        dialog->setDirectory(QString::fromStdString(initial));
    }
    dir_dialog_ = dialog;
    QObject::connect(dialog, &QFileDialog::fileSelected, dialog, [this, env](const QString& folder) {
        if (!folder.isEmpty()) {
            auto config = pet_->get_watcher()->get_config();
            config.set_source_dir(env, folder.toStdString());
            pet_->apply_binding(config);
        }
    });
    QObject::connect(dialog, &QObject::destroyed, [this, dialog] {
        if (dir_dialog_ == dialog) dir_dialog_ = nullptr;
    });
    dialog->open();
}

void WelcomeWindow::refresh_connections() {
    const auto watcher = pet_->get_watcher();
    const auto& c = watcher->get_config();
    for (size_t i = 0; i < environments.size(); ++i) {
        const auto env = environments[i];
        const auto status = tracking(env);
        set(connection_state_[i], status);
        status_color(connection_state_[i], status);
        const auto& manual = c.source_dir(env);
        const bool has_custom = !manual.empty();
        const auto active_dir = watcher->get_source_dir(env);
        style(connection_dir_btn_[i], "active-dir", has_custom);
        style(connection_dir_btn_[i], "quiet", !has_custom);
        const std::string tip = has_custom
            ? ("Директория задана вручную:\n" + manual + "\nНажмите, чтобы изменить")
            : ("Выбрать директорию вручную\nСейчас (авто): " + active_dir);
        connection_dir_btn_[i]->setToolTip(QString::fromStdString(tip));
        connection_dir_reset_[i]->setVisible(has_custom);
        switches(connection_switch_[i], c.is_env_enabled(env));
    }
    if (claude_hook_state_ && claude_hook_conn_btn_) {
        const auto claude_home = watcher->get_source_dir(EnvKind::CLAUDE_CLI);
        const bool installed = ClaudeMonitor::is_limits_hook_installed(claude_home);
        const auto claude_rl = watcher->get_rate_limits_for(EnvKind::CLAUDE_CLI);
        const bool has_quota = claude_rl.contains("primary") || claude_rl.contains("secondary");
        if (!claude_hook_error_.empty()) {
            set(claude_hook_state_, claude_hook_error_);
            style(claude_hook_state_, "positive", false);
            style(claude_hook_state_, "caution", false);
            style(claude_hook_state_, "negative", true);
            style(claude_hook_state_, "muted", false);
        } else if (installed && has_quota) {
            set(claude_hook_state_, "Активно (квоты получены)");
            style(claude_hook_state_, "positive", true);
            style(claude_hook_state_, "caution", false);
            style(claude_hook_state_, "negative", false);
            style(claude_hook_state_, "muted", false);
        } else if (installed) {
            set(claude_hook_state_, "Хук подключён (ожидание ответа)");
            style(claude_hook_state_, "positive", false);
            style(claude_hook_state_, "caution", true);
            style(claude_hook_state_, "negative", false);
            style(claude_hook_state_, "muted", false);
        } else {
            set(claude_hook_state_, "Не подключено (без API-ключа)");
            style(claude_hook_state_, "positive", false);
            style(claude_hook_state_, "caution", false);
            style(claude_hook_state_, "negative", false);
            style(claude_hook_state_, "muted", true);
        }
        const std::string btn_label = installed ? "Отключить" : "Подключить";
        if (auto* lbl = claude_hook_conn_btn_->findChild<QLabel*>()) {
            set(lbl, btn_label);
        }
        claude_hook_conn_btn_->setAccessibleName(QString::fromStdString(btn_label + " квоты Claude Code"));
    }
    active(binding_combo_, binding_target_to_string(c.target));
    switches(follow_monitor_, c.follow_bound_monitor);

    std::vector<std::pair<std::string, std::string>> next{{"auto", "Автоматически"}};
    const auto snapshot = watcher->diagnostics();
    for (const auto& session : snapshot["sessions"]) {
        if (!session.value("selectable", false)) continue;
        const auto id = session.value("id", "");
        auto name = session.value("display_name", "");
        if (name.empty()) name = session.value("model", "");
        next.emplace_back(id, session.value("source", "") + " · " + name + " · " + id.substr(0, 8));
    }
    if (next != session_items_) {
        combo_clear(session_combo_);
        for (const auto& [id, title] : next) combo_append(session_combo_, id, title);
        session_items_ = std::move(next);
    }
    active(session_combo_, c.codex_session_id.empty() ? "auto" : c.codex_session_id);
    if (diagnostics_->isVisible()) {
        const auto contents = snapshot.dump(2, ' ', false, nlohmann::json::error_handler_t::replace);
        if (last_diagnostics_snapshot_ != contents) {
            last_diagnostics_snapshot_ = contents;
            diagnostics_view_->setPlainText(QString::fromStdString(contents));
        }
    }
}

void WelcomeWindow::refresh_window_list() {
    const std::string picked = combo_id(window_combo_);
    const auto& current = pet_->get_watcher()->get_config().window;
    const std::string active_id = !picked.empty() ? picked : current.address;
    windows_ = pet_->get_hyprland().list_windows();
    combo_clear(window_combo_);
    attach_->setEnabled(!windows_.empty());
    window_combo_->setEnabled(!windows_.empty());
    if (windows_.empty()) {
        const auto& comp = pet_->get_hyprland();
        if (!comp.available()) {
            if (comp.kind() == CompositorKind::KWin) {
                combo_append(window_combo_, "none", "Недоступно в KDE Plasma (Wayland)");
                window_combo_->setToolTip(QStringLiteral(
                    "KWin Wayland ограничивает чтение списка окон. Используйте автовыбор или выбор среды — отслеживание работает полностью."));
            } else if (comp.kind() == CompositorKind::Gnome) {
                combo_append(window_combo_, "none", "Нужно расширение Window Calls (GNOME)");
                window_combo_->setToolTip(QStringLiteral(
                    "В GNOME Wayland установите расширение Window Calls для списка окон или используйте автовыбор."));
            } else {
                combo_append(window_combo_, "none", "Список окон недоступен (" + comp.compositor_name() + ")");
            }
        } else {
            combo_append(window_combo_, "none", "Нет доступных окон");
        }
        active(window_combo_, "none");
    }
    for (const auto& window : windows_) {
        const QString qtitle = QString::fromUtf8(window.title.c_str(), static_cast<int>(window.title.size()));
        const QString clipped = qtitle.size() > 44 ? qtitle.left(44) : qtitle;
        const std::string label_text = window.wm_class + " · " + clipped.toStdString();
        combo_append(window_combo_, window.address, label_text);
    }
    if (!combo_set_id(window_combo_, active_id) && !windows_.empty()) {
        window_combo_->setCurrentIndex(0);
    }
    if (current.target_env) active(window_env_, env_kind_to_string(*current.target_env));
    if (!current.workspace_path.empty() && workspace_entry_->text().isEmpty()) {
        workspace_entry_->setText(QString::fromStdString(current.workspace_path));
    }
}

void WelcomeWindow::apply_window_binding() {
    const std::string id = combo_id(window_combo_);
    if (id.empty()) {
        refresh();
        return;
    }
    const auto found = std::find_if(windows_.begin(), windows_.end(), [&](const auto& window) {
        return window.address == id;
    });
    if (found == windows_.end()) return;
    auto c = pet_->get_watcher()->get_config();
    const std::string env = combo_id(window_env_);
    const std::string workspace = workspace_entry_->text().toStdString();
    c.target = BindingTarget::BOUND_WINDOW;
    c.window = {found->address, found->wm_class, found->initial_class, found->title,
                !env.empty() ? string_to_env_kind(env) : std::nullopt, workspace};
    if (c.window.workspace_path.empty() &&
        (is_terminal_class(found->wm_class) || is_terminal_class(found->initial_class))) {
        if (auto path = get_process_cwd(found->pid)) c.window.workspace_path = *path;
    }
    pet_->apply_binding(c);
}

void WelcomeWindow::toggle_provider(int provider_idx, bool enabled) {
    auto c = pet_->get_watcher()->get_config();
    if (c.target != BindingTarget::AUTO) {
        c.track_codex_app = c.is_env_enabled(EnvKind::CODEX_APP);
        c.track_codex_cli = c.is_env_enabled(EnvKind::CODEX_CLI);
        c.track_antigravity_app = c.is_env_enabled(EnvKind::ANTIGRAVITY_APP);
        c.track_antigravity_cli = c.is_env_enabled(EnvKind::ANTIGRAVITY_CLI);
        c.track_claude_cli = c.is_env_enabled(EnvKind::CLAUDE_CLI);
        c.track_deepseek_harness = c.is_env_enabled(EnvKind::DEEPSEEK_HARNESS);
    }
    c.target = BindingTarget::AUTO;
    if (provider_idx == 0) c.track_codex_app = c.track_codex_cli = enabled;
    else if (provider_idx == 1) c.track_antigravity_app = c.track_antigravity_cli = enabled;
    else if (provider_idx == 2) c.track_claude_cli = enabled;
    else c.track_deepseek_harness = enabled;
    pet_->apply_binding(c);
}

void WelcomeWindow::toggle_environment(EnvKind env, bool enabled) {
    auto c = pet_->get_watcher()->get_config();
    if (c.target != BindingTarget::AUTO) {
        c.track_codex_app = c.is_env_enabled(EnvKind::CODEX_APP);
        c.track_codex_cli = c.is_env_enabled(EnvKind::CODEX_CLI);
        c.track_antigravity_app = c.is_env_enabled(EnvKind::ANTIGRAVITY_APP);
        c.track_antigravity_cli = c.is_env_enabled(EnvKind::ANTIGRAVITY_CLI);
        c.track_claude_cli = c.is_env_enabled(EnvKind::CLAUDE_CLI);
        c.track_deepseek_harness = c.is_env_enabled(EnvKind::DEEPSEEK_HARNESS);
    }
    c.target = BindingTarget::AUTO;
    switch (env) {
        case EnvKind::CODEX_APP: c.track_codex_app = enabled; break;
        case EnvKind::CODEX_CLI: c.track_codex_cli = enabled; break;
        case EnvKind::ANTIGRAVITY_APP: c.track_antigravity_app = enabled; break;
        case EnvKind::ANTIGRAVITY_CLI: c.track_antigravity_cli = enabled; break;
        case EnvKind::CLAUDE_CLI: c.track_claude_cli = enabled; break;
        case EnvKind::DEEPSEEK_HARNESS: c.track_deepseek_harness = enabled; break;
    }
    pet_->apply_binding(c);
}

QWidget* WelcomeWindow::build_appearance() {
    auto* page = box(Qt::Vertical, 13);
    auto* themes = card(5);
    mode_combo_ = combo({
        {"auto", "По активному персонажу"},
        {"fixed", "Фиксированная тема"},
        {"neutral", "Нейтральная тёмная"},
    });
    mode_combo_->setMinimumWidth(200);
    setting(themes, "Цветовая тема", mode_combo_);
    change(mode_combo_, [this](std::string mode) {
        if (updating_) return;
        auto a = pet_->appearance();
        a.mode = mode == "fixed" ? ThemeMode::Fixed : mode == "neutral" ? ThemeMode::Neutral : ThemeMode::Automatic;
        pet_->set_appearance(a);
    });

    fixed_combo_ = combo();
    fixed_combo_->setMinimumWidth(200);
    for (const auto& info : list_character_infos()) {
        combo_append(fixed_combo_, info.key, info.title);
    }
    setting(themes, "Персонаж фиксированной темы", fixed_combo_);
    change(fixed_combo_, [this](std::string id) {
        if (updating_) return;
        auto a = pet_->appearance();
        a.fixed_character = std::move(id);
        pet_->set_appearance(a);
    });

    const auto adjust = [&](ValueSlider* widget, const char* title, double AppearanceConfig::*member) {
        setting(themes, title, widget);
        appearance_widgets_.push_back([widget, member](const AppearanceConfig& a) {
            if (std::abs(widget->value() - a.*member) > 1e-6) widget->setValue(a.*member);
        });
        slide(widget, [this, member](double value) {
            if (updating_) return;
            auto a = pet_->appearance();
            a.*member = value;
            pet_->set_appearance(a);
        });
    };
    adjust(slider(0.55, 1.65, 0.05, 2), "Размер маскота", &AppearanceConfig::mascot_scale);
    adjust(slider(0.25, 1.0, 0.05, 2), "Непрозрачность маскота", &AppearanceConfig::mascot_opacity);
    adjust(slider(0.94, 1.0, 0.01, 2), "Непрозрачность панели", &AppearanceConfig::panel_opacity);
    adjust(slider(0.0, 1.8, 0.05, 2), "Свечение", &AppearanceConfig::glow);
    adjust(slider(0.0, 1.0, 0.05, 2), "Декоративные частицы", &AppearanceConfig::particles);
    adjust(slider(0.5, 2.0, 0.1, 1), "Скорость анимаций", &AppearanceConfig::speed);

    const auto opt = [&](const char* name, bool AppearanceConfig::*member, const char* description = nullptr) {
        auto* widget = new ToggleSwitch();
        setting(themes, name, widget, description);
        appearance_widgets_.push_back([widget, member](const AppearanceConfig& a) { switches(widget, a.*member); });
        toggle(widget, [this, member](bool value) {
            if (updating_) return;
            auto a = pet_->appearance();
            a.*member = value;
            pet_->set_appearance(a);
        });
        return widget;
    };
    opt("Имя модели", &AppearanceConfig::show_model);
    opt("Состояние агента", &AppearanceConfig::show_state);
    opt("Анимации", &AppearanceConfig::animate);
    auto* dim = opt("Затемнение вокруг панели", &AppearanceConfig::dim);
    dim->setEnabled(pet_->get_hyprland().supports_panel_dim());
    auto* blur = opt("Размытие под панелью", &AppearanceConfig::blur);
    blur->setEnabled(pet_->get_hyprland().supports_panel_blur());
    opt("Энергосберегающий режим", &AppearanceConfig::power_save, "Отключает движение частиц, свечение и размытие.");

    limits_combo_ = combo({
        {"auto", "Автоматически"},
        {"always", "Всегда"},
        {"hidden", "Не показывать"},
    });
    limits_combo_->setMinimumWidth(180);
    setting(themes, "Лимиты", limits_combo_);
    change(limits_combo_, [this](std::string mode) {
        if (!updating_) pet_->set_limits_visibility(string_to_limits_visibility(mode));
    });

    auto* themes_wrap = box(Qt::Vertical, 0);
    add(themes_wrap, themes);
    if (auto* twl = dynamic_cast<QVBoxLayout*>(themes_wrap->layout())) twl->addStretch(1);

    editor_ = std::make_unique<PaletteEditor>(pet_->themes(), [this] { refresh(); });
    auto* editor_wrap = box(Qt::Vertical, 0);
    add(editor_wrap, editor_->widget());
    if (auto* ewl = dynamic_cast<QVBoxLayout*>(editor_wrap->layout())) ewl->addStretch(1);

    auto* sub_stack = new QStackedWidget();
    sub_stack->addWidget(scroll(themes_wrap));
    sub_stack->addWidget(scroll(editor_wrap));

    auto* tabs = box(Qt::Horizontal, 6);
    auto* tab_group = new QButtonGroup(page);
    tab_group->setExclusive(true);
    auto* tab_effects = new QPushButton(QStringLiteral("Тема и эффекты"));
    auto* tab_palettes = new QPushButton(QStringLiteral("Палитры персонажей"));
    for (auto* t : {tab_effects, tab_palettes}) {
        t->setCheckable(true);
        t->setCursor(Qt::PointingHandCursor);
        style(t, "tab-btn");
    }
    tab_effects->setChecked(true);
    tab_group->addButton(tab_effects, 0);
    tab_group->addButton(tab_palettes, 1);
    QObject::connect(tab_group, &QButtonGroup::idClicked, sub_stack, [sub_stack](int idx) {
        sub_stack->setCurrentIndex(idx);
    });
    add(tabs, tab_effects);
    add(tabs, tab_palettes);
    if (auto* tl = dynamic_cast<QHBoxLayout*>(tabs->layout())) tl->addStretch(1);

    add(page, tabs);
    add(page, sub_stack, true);
    return page;
}

void WelcomeWindow::refresh_appearance() {
    const auto& a = pet_->appearance();
    active(mode_combo_, a.mode == ThemeMode::Fixed ? "fixed" : a.mode == ThemeMode::Neutral ? "neutral" : "auto");
    active(fixed_combo_, a.fixed_character);
    fixed_combo_->setEnabled(a.mode == ThemeMode::Fixed);
    active(limits_combo_, limits_visibility_to_string(pet_->get_watcher()->get_config().limits_visibility));
    for (const auto& apply : appearance_widgets_) apply(a);
}

QWidget* WelcomeWindow::build_settings() {
    auto* page = box(Qt::Vertical, 13);
    auto* preferences = card(6);
    add(preferences, label("Поведение", "section"));

    sound_ = new ToggleSwitch();
    setting(preferences, "Звуки маскота", sound_);
    wander_ = new ToggleSwitch();
    setting(preferences, "Свободное перемещение маскота", wander_);
    if (QWidget* wander_row = wander_->parentWidget()) {
        wander_row->hide();
    }

    mascot_mode_combo_ = combo({
        {"multi", "Несколько девочек"},
        {"single", "Одна девочка (по окну)"},
    });
    mascot_mode_combo_->setMinimumWidth(230);
    setting(preferences, "Режим работы", mascot_mode_combo_,
            "Отдельная девочка для каждого открытого агента или одна с переключением по активному окну.");

    monitor_combo_ = combo({
        {"all", "Все мониторы"},
        {"auto", "Авто (основной / за окном)"},
    });
    monitor_combo_->setMinimumWidth(230);
    setting(preferences, "Монитор", monitor_combo_,
            "На каких экранах может ходить и перетаскиваться маскот.");

    on_start_ = new ToggleSwitch();
    setting(preferences, "Открывать панель при запуске", on_start_);
    autostart_ = new ToggleSwitch();
    setting(preferences, "Автозапуск", autostart_,
            "Запускать AIGirl автоматически при появлении открытого Antigravity или Codex.");
    stay_running_ = new ToggleSwitch();
    setting(preferences, "Автозакрытие", stay_running_,
            "Закрывать программу, когда все активные агенты закрыты; если остаётся другой агент, переключиться на него.");
    layer_setting_ = new ToggleSwitch();
    setting(preferences, "Маскот поверх окон", layer_setting_);

    toggle(sound_, [this](bool on) {
        if (!updating_) pet_->set_sound_enabled(on);
    });
    toggle(wander_, [this](bool on) {
        if (!updating_) pet_->set_wander_enabled(on);
    });
    change(mascot_mode_combo_, [this](std::string mode) {
        if (!updating_) pet_->set_multi_agent_enabled(mode == "multi");
    });
    change(monitor_combo_, [this](std::string mon) {
        if (!updating_) pet_->set_display_monitor(mon);
    });
    toggle(autostart_, [this](bool on) {
        if (updating_) return;
        if (!pet_->set_autostart_enabled(on)) {
            const bool prev = updating_;
            updating_ = true;
            switches(autostart_, pet_->is_autostart_enabled());
            updating_ = prev;
        }
    });
    toggle(stay_running_, [this](bool on) {
        if (!updating_) pet_->set_watch_preference(on);
    });
    toggle(layer_setting_, [this](bool on) {
        if (!updating_) pet_->set_mascot_layer(on);
    });
    toggle(on_start_, [this](bool on) {
        if (updating_) return;
        auto c = pet_->get_watcher()->get_config();
        c.show_welcome_on_start = on;
        pet_->apply_binding(c);
    });
    add(page, preferences);

    auto* updates = card(7);
    add(updates, label("Обновления", "section"));
    auto_update_switch_ = new ToggleSwitch();
    setting(updates, "Проверять обновления при запуске", auto_update_switch_,
            "Автоматически проверяет новые релизы в репозитории Pristokov/AIGirl на GitHub.");
    toggle(auto_update_switch_, [this](bool on) {
        if (updating_) return;
        auto c = pet_->get_watcher()->get_config();
        c.auto_check_updates = on;
        pet_->apply_binding(c);
    });

    update_status_ = label("", "muted", false);
    update_status_->setWordWrap(true);
    add(updates, update_status_);

    update_progress_ = new QProgressBar();
    update_progress_->setRange(0, 100);
    update_progress_->setTextVisible(false);
    update_progress_->setFixedHeight(8);
    style(update_progress_, "quota-bar");
    update_progress_->hide();
    add(updates, update_progress_);

    auto* upd_actions = box(Qt::Horizontal, 8);
    update_check_btn_ = button("Проверить обновления", "reload", "quiet");
    click(update_check_btn_, [this] {
        if (auto* upd = pet_->get_updater()) upd->check_for_updates(false);
    });
    add(upd_actions, update_check_btn_);

    update_install_btn_ = button("Обновить программу", "download", "primary");
    update_install_btn_->hide();
    click(update_install_btn_, [this] {
        if (auto* upd = pet_->get_updater()) upd->download_and_install();
    });
    add(upd_actions, update_install_btn_);
    if (auto* ual = dynamic_cast<QHBoxLayout*>(upd_actions->layout())) ual->addStretch(1);
    add(updates, upd_actions);

    add(page, updates);
    if (auto* pl = dynamic_cast<QVBoxLayout*>(page->layout())) pl->addStretch(1);
    return page;
}

void WelcomeWindow::refresh_update_controls() {
    auto* upd = pet_->get_updater();
    if (!upd) return;
    const auto& st = upd->state();
    const bool show_update = st.has_update();
    if (update_header_btn_) {
        update_header_btn_->setVisible(show_update);
        if (show_update) {
            std::string label_text;
            if (st.phase == UpdateState::Phase::Downloading) {
                label_text = "Загрузка " + std::to_string(static_cast<int>(st.download_progress * 100.0)) + "%";
            } else if (st.phase == UpdateState::Phase::Installing) {
                label_text = "Установка...";
            } else {
                label_text = "Обновить до " + st.latest_version;
            }
            if (auto* lbl = update_header_btn_->findChild<QLabel*>()) set(lbl, label_text);
            update_header_btn_->setEnabled(st.phase == UpdateState::Phase::Available);
        }
    }
    if (update_status_) {
        set(update_status_, st.status_message);
        style(update_status_, "positive", st.phase == UpdateState::Phase::Available || st.phase == UpdateState::Phase::UpToDate);
        style(update_status_, "negative", st.phase == UpdateState::Phase::Error);
        style(update_status_, "muted", st.phase == UpdateState::Phase::Idle || st.phase == UpdateState::Phase::Checking);
    }
    if (update_progress_) {
        update_progress_->setVisible(st.phase == UpdateState::Phase::Downloading);
        update_progress_->setValue(static_cast<int>(st.download_progress * 100.0));
    }
    if (update_check_btn_) {
        update_check_btn_->setEnabled(!st.is_busy());
    }
    if (update_install_btn_) {
        update_install_btn_->setVisible(show_update);
        update_install_btn_->setEnabled(st.phase == UpdateState::Phase::Available);
        if (auto* lbl = update_install_btn_->findChild<QLabel*>()) {
            set(lbl, st.phase == UpdateState::Phase::Downloading ? "Загрузка..."
                   : st.phase == UpdateState::Phase::Installing ? "Установка..."
                   : "Обновить программу");
        }
    }
}

void WelcomeWindow::refresh_settings() {
    const auto& c = pet_->get_watcher()->get_config();
    switches(sound_, c.sound_enabled);
    switches(wander_, c.wander_enabled);
    active(mascot_mode_combo_, c.multi_agent_mascots ? "multi" : "single");
    if (monitor_combo_) {
        const auto screens = QGuiApplication::screens();
        QScreen* primary = QGuiApplication::primaryScreen();
        std::string want_mon = c.display_monitor.empty() ? "all" : c.display_monitor;
        std::string sig = std::to_string(screens.size()) + "|" + want_mon;
        for (QScreen* s : screens) {
            if (!s) continue;
            const QRect g = s->geometry();
            sig += "|" + s->name().toStdString() + ":" + std::to_string(g.width()) + "x" +
                   std::to_string(g.height()) + (s == primary ? "*" : "");
        }
        if (sig != monitor_combo_sig_) {
            monitor_combo_sig_ = sig;
            QSignalBlocker blocker(monitor_combo_);
            monitor_combo_->clear();
            const std::string all_label = screens.size() > 1
                ? ("Все мониторы (" + std::to_string(screens.size()) + ")")
                : "Все мониторы";
            monitor_combo_->addItem(QString::fromUtf8(all_label), QStringLiteral("all"));
            monitor_combo_->addItem(QStringLiteral("Авто (основной / за окном)"), QStringLiteral("auto"));
            bool found_saved = (want_mon == "all" || want_mon == "auto");
            int idx = 1;
            for (QScreen* s : screens) {
                if (!s) continue;
                const std::string raw_name = s->name().toStdString();
                if (raw_name == want_mon) found_saved = true;
                std::string short_name = raw_name;
                if (short_name.rfind("\\\\.\\", 0) == 0) short_name = short_name.substr(4);
                const QRect g = s->geometry();
                std::string label = "Монитор " + std::to_string(idx++);
                if (!short_name.empty()) label += " — " + short_name;
                label += " (" + std::to_string(g.width()) + "×" + std::to_string(g.height());
                if (s == primary && screens.size() > 1) label += ", основной";
                label += ")";
                monitor_combo_->addItem(QString::fromUtf8(label), QString::fromStdString(raw_name));
            }
            if (!found_saved) {
                std::string short_missing = want_mon;
                if (short_missing.rfind("\\\\.\\", 0) == 0) short_missing = short_missing.substr(4);
                monitor_combo_->addItem(QString::fromUtf8(short_missing + " (отключён)"),
                                        QString::fromStdString(want_mon));
            }
        }
        active(monitor_combo_, want_mon);
    }
    switches(on_start_, c.show_welcome_on_start);
    switches(autostart_, pet_->is_autostart_enabled());
    switches(stay_running_, pet_->is_watch_enabled());
    switches(layer_setting_, c.layer_overlay);
    switches(auto_update_switch_, c.auto_check_updates);
    refresh_update_controls();
}

} // namespace aigirl

// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "palette_editor.hpp"
#include "characters/catalog.hpp"
#include "panel_ui.hpp"
#include "platform.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>

#include <QFileDialog>
#include <QFont>
#include <QGridLayout>
#include <QLinearGradient>
#include <QMouseEvent>
#include <QPainterPath>
#include <QRadialGradient>
#include <QSignalBlocker>

namespace aigirl {
namespace {

using namespace panel;

void paint_text(QPainter& painter, std::string_view text, Color fill, double x, double y, double size, bool bold = false) {
    QFont font;
#ifdef _WIN32
    font.setFamily(QStringLiteral("Segoe UI"));
#elif defined(__APPLE__)
    font.setFamily(QStringLiteral(".AppleSystemUIFont"));
#else
    font.setFamily(QStringLiteral("Adwaita Sans"));
#endif
    font.setPixelSize(std::max(8, static_cast<int>(std::lround(size))));
    font.setWeight(bold ? QFont::DemiBold : QFont::Normal);
    painter.save();
    painter.setFont(font);
    painter.setPen(qcolor(fill));
    const QFontMetricsF fm(font);
    painter.drawText(QPointF(x, y + fm.ascent()), QString::fromUtf8(text.data(), static_cast<int>(text.size())));
    painter.restore();
}

} // namespace

PaletteEditor::PaletteEditor(ThemeManager& themes, const std::function<void()>& applied)
    : themes_(themes), applied_(applied) {
    root_ = card(13);

    auto* title = box(Qt::Horizontal, 12);
    add(title, label("Палитры персонажей", "section"), true);
    characters_ = combo();
    for (const auto& item : list_character_infos()) {
        combo_append(characters_, item.key, item.title);
    }
    add(title, characters_);
    add(root_, title);
    change(characters_, [this](std::string id) {
        if (!updating_ && !id.empty()) load_character(id);
    });

    workspace_ = box(Qt::Horizontal, 18);
    auto* left = box(Qt::Vertical, 7);
    left->setMinimumWidth(190);
    add(left, label("Оригинальный спрайт", "card-name"));
    portrait_ = new CanvasWidget();
    portrait_->setMinimumSize(175, 145);
    portrait_->on_paint = [this](QPainter& painter, QWidget* w) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(qcolor(palette_[Token::Background]));
        painter.drawRoundedRect(QRectF(0, 0, w->width(), w->height()), 11, 11);
        if (!original_.isNull()) {
            sprite(painter, &original_, 8, 8, w->width() - 16, w->height() - 16);
        }
    };
    portrait_->on_press = [this](QMouseEvent* ev, QWidget*) {
        if (ev->button() == Qt::LeftButton && eye_->isChecked()) {
            pick_from_sprite(ev->position().x(), ev->position().y());
            ev->accept();
        }
    };
    add(left, portrait_);

    eye_ = new QPushButton(QStringLiteral("Пипетка"));
    eye_->setCheckable(true);
    eye_->setCursor(Qt::PointingHandCursor);
    style(eye_, "toggle-btn");
    eye_->setToolTip(QStringLiteral("Нажмите на непрозрачный пиксель оригинального спрайта"));
    toggle(eye_, [this](bool on) { message(on ? "Выберите пиксель на спрайте." : ""); });
    add(left, eye_);

    add(left, label("Цвета спрайта", "muted"));
    candidates_ = new QWidget();
    candidates_grid_ = new QGridLayout(candidates_);
    candidates_grid_->setContentsMargins(0, 0, 0, 0);
    candidates_grid_->setHorizontalSpacing(4);
    candidates_grid_->setVerticalSpacing(5);
    add(left, candidates_);
    add(workspace_, left);

    auto* right = box(Qt::Vertical, 7);
    auto* row = box(Qt::Horizontal, 8);
    target_ = combo({{"main", "Основной акцент"}, {"secondary", "Дополнительный акцент"}});
    add(row, target_, true);
    format_ = combo({{"0", "HEX"}, {"1", "RGB"}, {"2", "HSL"}});
    format_->setMinimumWidth(84);
    add(row, format_);
    add(right, row);

    picker_ = new CanvasWidget();
    picker_->setMinimumSize(220, 112);
    picker_->setCursor(Qt::CrossCursor);
    picker_->on_paint = [this](QPainter& painter, QWidget* w) { draw_picker(painter, w); };
    auto pick_at = [this](QMouseEvent* ev, QWidget* w) {
        if (w->width() <= 0 || w->height() <= 0) return;
        const double s = std::clamp(ev->position().x() / w->width(), 0.0, 1.0);
        const double l = std::clamp(1.0 - ev->position().y() / w->height(), 0.0, 1.0);
        set_color(from_hsl({hue_->value(), s, l}));
        ev->accept();
    };
    picker_->on_press = [pick_at](QMouseEvent* ev, QWidget* w) {
        if (ev->button() == Qt::LeftButton) pick_at(ev, w);
    };
    picker_->on_move = [pick_at](QMouseEvent* ev, QWidget* w) {
        if (ev->buttons() & Qt::LeftButton) pick_at(ev, w);
    };
    add(right, picker_);

    hue_ = slider(0, 359, 1);
    hue_->setToolTip(QStringLiteral("Оттенок выбранного цвета"));
    slide(hue_, [this](double h) {
        if (updating_) return;
        auto hsl = to_hsl(color_at_target());
        hsl.h = h;
        set_color(from_hsl(hsl));
    });
    add(right, hue_);

    entry_ = new QLineEdit();
    entry_->setPlaceholderText(QStringLiteral("#F0A36F, rgb(240, 163, 111), hsl(24, 81%, 69%)"));
    entry_->setMaxLength(100);
    auto* value_row = box(Qt::Horizontal, 8);
    add(value_row, entry_, true);
    auto* apply = button("Применить");
    add(value_row, apply);
    const auto apply_text = [this](const std::string& input) {
        if (auto parsed = parse_color(input)) set_color(*parsed);
        else message("Введите корректный HEX, RGB или HSL.", true);
    };
    enter(entry_, apply_text);
    click(apply, [this, apply_text] { apply_text(entry_->text().toStdString()); });
    add(right, value_row);

    change(target_, [this](std::string id) {
        secondary_ = id == "secondary";
        token_.reset();
        if (id.starts_with("token-")) {
            try {
                token_ = static_cast<Token>(std::stoi(id.substr(6)));
            } catch (...) {
            }
        }
        sync();
    });
    change(format_, [this](std::string) { sync(); });
    add(workspace_, right, true);
    add(root_, workspace_);

    auto* actions = box(Qt::Horizontal, 7);
    auto* generate = button("Сгенерировать автоматически", "reload");
    auto* save = button("Сохранить палитру", nullptr, "primary");
    auto* reset = button("Сбросить изменения");
    add(actions, generate);
    add(actions, save);
    add(actions, reset);
    add(root_, actions);

    preview_ = new CanvasWidget();
    preview_->setToolTip(QStringLiteral("Предпросмотр навигации, карточек, подписей и кнопок"));
    preview_->setMinimumSize(280, 132);
    preview_->on_paint = [this](QPainter& painter, QWidget* w) { draw_preview(painter, w); };
    add(root_, preview_);

    auto* settings_wrap = new QWidget();
    auto* settings = new QGridLayout(settings_wrap);
    settings->setContentsMargins(0, 0, 0, 0);
    settings->setHorizontalSpacing(16);
    settings->setVerticalSpacing(6);
    const std::array names{"Оттенок темы", "Насыщенность", "Яркость", "Интенсивность свечения"};
    constexpr std::array<double PaletteDraft::*, 4> members{
        &PaletteDraft::hue, &PaletteDraft::saturation, &PaletteDraft::brightness, &PaletteDraft::glow};
    adjustments_ = {slider(-180, 180, 1), slider(0, 2, 0.05, 2), slider(-0.22, 0.22, 0.01, 2), slider(0, 2, 0.05, 2)};
    for (size_t i = 0; i < adjustments_.size(); ++i) {
        auto* field = box(Qt::Vertical, 1);
        add(field, label(names[i], "muted"));
        add(field, adjustments_[i]);
        settings->addWidget(field, static_cast<int>(i / 2), static_cast<int>(i % 2));
        settings->setColumnStretch(static_cast<int>(i % 2), 1);
        slide(adjustments_[i], [this, member = members[i]](double value) {
            if (updating_) return;
            draft_.*member = value;
            edited_ = true;
            restore_ = false;
            update_preview();
        });
    }
    add(root_, settings_wrap);

    auto* advanced_toggle = button("Цветовые токены", "chevron", "quiet");
    advanced_toggle->setCheckable(true);
    auto* advanced_box = box(Qt::Vertical, 6);
    advanced_box->hide();
    toggle(advanced_toggle, [advanced_box](bool on) { advanced_box->setVisible(on); });
    add(root_, advanced_toggle);

    auto* token_grid_wrap = new QWidget();
    auto* token_grid = new QGridLayout(token_grid_wrap);
    token_grid->setContentsMargins(0, 0, 0, 0);
    token_grid->setHorizontalSpacing(9);
    token_grid->setVerticalSpacing(5);
    for (size_t i = 0; i < token_names.size(); ++i) {
        const auto id = "token-" + std::to_string(i);
        const auto name = std::string(token_names[i]);
        combo_append(target_, id, name);
        auto* btn = new PanelButton();
        btn->setProperty("cls_panel_btn", true);
        auto* btn_row = new QHBoxLayout(btn);
        btn_row->setContentsMargins(8, 4, 8, 4);
        btn->set_row_layout(btn_row);
        token_labels_[i] = label("", "tiny", true);
        token_labels_[i]->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        btn_row->addWidget(token_labels_[i], 1);
        token_grid->addWidget(btn, static_cast<int>(i / 3), static_cast<int>(i % 3));
        token_grid->setColumnStretch(static_cast<int>(i % 3), 1);
        click(btn, [this, id] {
            combo_set_id(target_, id);
            entry_->setFocus();
        });
    }
    add(advanced_box, token_grid_wrap);
    auto* remove = button("Сбросить выбранный токен");
    click(remove, [this] {
        if (token_) {
            draft_.overrides.erase(*token_);
            edited_ = true;
            restore_ = false;
            sync();
            update_preview();
        } else {
            message("Сначала выберите токен.");
        }
    });
    add(advanced_box, remove);
    add(root_, advanced_box);

    auto* more = box(Qt::Horizontal, 7);
    auto* original = button("Восстановить исходную тему");
    auto* import_btn = button("Импортировать палитру");
    auto* export_btn = button("Экспортировать палитру");
    add(more, original);
    add(more, import_btn);
    add(more, export_btn);
    add(root_, more);

    path_row_ = box(Qt::Horizontal, 7);
    path_entry_ = new QLineEdit();
    path_entry_->setPlaceholderText(QStringLiteral("/путь/к/палитре.json"));
    path_action_ = new QPushButton(QStringLiteral("Импортировать"));
    path_action_->setCursor(Qt::PointingHandCursor);
    auto* browse = button("Обзор…");
    auto* dismiss = button(nullptr, "close", "quiet");
    add(path_row_, path_entry_, true);
    add(path_row_, browse);
    add(path_row_, path_action_);
    add(path_row_, dismiss);
    path_row_->hide();
    add(root_, path_row_);

    status_ = label("", "muted");
    status_->setWordWrap(true);
    add(root_, status_);

    click(generate, [this] {
        auto_pending_ = true;
        themes_.request_analysis(key_, true);
        message("Анализ idle-спрайта…");
    });
    click(save, [this] {
        if (!themes_.save_custom(key_, restore_ ? std::nullopt : std::make_optional(draft_))) {
            message("Не удалось записать палитру.", true);
            return;
        }
        unsaved_.erase(key_);
        draft_ = themes_.editable(key_);
        edited_ = restore_ = false;
        sync();
        update_preview();
        message("Палитра сохранена.");
        applied_();
    });
    click(reset, [this] {
        unsaved_.erase(key_);
        draft_ = themes_.editable(key_);
        edited_ = restore_ = auto_pending_ = false;
        sync();
        update_preview();
        message("Черновик сброшен.");
    });
    click(original, [this] {
        draft_ = themes_.original(key_);
        edited_ = restore_ = true;
        auto_pending_ = false;
        sync();
        update_preview();
        message("Нажмите «Сохранить палитру», чтобы восстановить исходную тему.");
    });
    click(import_btn, [this] { show_file_controls(false); });
    click(export_btn, [this] { show_file_controls(true); });
    click(path_action_, [this] { run_file_action(); });
    enter(path_entry_, [this](std::string) { run_file_action(); });
    click(browse, [this] { choose_file(); });
    click(dismiss, [this] { path_row_->hide(); });
}

PaletteEditor::~PaletteEditor() {
    close_file_dialog();
}

void PaletteEditor::close_file_dialog() {
    if (file_dialog_) {
        QFileDialog* dialog = file_dialog_;
        file_dialog_ = nullptr;
        dialog->close();
        dialog->deleteLater();
    }
}

void PaletteEditor::set_compact(bool value) {
    set_orientation(workspace_, value ? Qt::Vertical : Qt::Horizontal);
}

void PaletteEditor::select_character(const std::string& id) {
    if (id.empty() || id == key_) return;
    if (!combo_set_id(characters_, id)) {
        if (key_.empty() && characters_->count() > 0) {
            characters_->setCurrentIndex(0);
            load_character(combo_id(characters_));
        }
        return;
    }
    if (key_ != id) load_character(id);
}

void PaletteEditor::load_character(const std::string& id) {
    if (edited_ && !key_.empty()) unsaved_[key_] = {draft_, restore_};
    else unsaved_.erase(key_);
    key_ = id;
    shown_hash_ = "pending";
    edited_ = restore_ = auto_pending_ = false;
    themes_.request_analysis(key_);
    if (auto old = unsaved_.find(key_); old != unsaved_.end()) {
        draft_ = old->second.first;
        restore_ = old->second.second;
        edited_ = true;
    } else {
        draft_ = themes_.editable(key_);
    }
    const auto path = sprite_frame_path(character_sprite_directory(id), "idle");
    original_ = QImage();
    original_rgba_ = QImage();
    if (!path.empty()) {
        original_.load(QString::fromStdString(path_utf8(path)));
    }
    message("");
    sync();
    update_candidates();
    update_preview();
}

void PaletteEditor::refresh() {
    if (key_.empty()) return;
    const auto* result = themes_.analysis(key_);
    if (themes_.analysis_pending(key_)) return;
    if (auto_pending_) {
        auto_pending_ = false;
        if (result && !result->candidates.empty()) {
            draft_ = result->draft;
            edited_ = true;
            restore_ = false;
            sync();
            update_preview();
            message("Палитра извлечена из idle-спрайта.");
        } else {
            message("Цвета idle-спрайта недоступны.", true);
        }
    }
    const auto hash = result ? result->hash : std::string{};
    if (shown_hash_ == hash) return;
    if (shown_hash_ != "pending" && !hash.empty()) {
        const auto path = sprite_frame_path(character_sprite_directory(key_), "idle");
        QImage next;
        if (!path.empty() && next.load(QString::fromStdString(path_utf8(path)))) {
            original_ = std::move(next);
            original_rgba_ = QImage();
        }
    }
    shown_hash_ = hash;
    update_candidates();
    if (!edited_) {
        draft_ = themes_.editable(key_);
        sync();
    }
    update_preview();
}

Color PaletteEditor::color_at_target() const {
    if (token_) return palette_[*token_];
    return secondary_ ? draft_.secondary : draft_.accent;
}

void PaletteEditor::sync() {
    updating_ = true;
    palette_ = generate_palette(draft_);
    const auto selected = color_at_target();
    const auto format = combo_id(format_);
    const unsigned fmt = (!format.empty() && format[0] >= '0' && format[0] <= '2')
        ? static_cast<unsigned>(format[0] - '0')
        : 0u;
    {
        QSignalBlocker blocker(entry_);
        entry_->setText(QString::fromStdString(color_text(selected, fmt)));
    }
    hue_->setValue(to_hsl(selected).h);
    adjustments_[0]->setValue(draft_.hue);
    adjustments_[1]->setValue(draft_.saturation);
    adjustments_[2]->setValue(draft_.brightness);
    adjustments_[3]->setValue(draft_.glow);
    picker_->update();
    updating_ = false;
}

void PaletteEditor::set_color(Color value) {
    if (token_) {
        draft_.overrides[*token_] = value;
    } else if (secondary_) {
        draft_.secondary = value;
        draft_.overrides.erase(Token::AccentSecondary);
    } else {
        draft_.accent = value;
        draft_.overrides.erase(Token::Accent);
        const auto authored = themes_.original(key_);
        if (!themes_.has_custom(key_)) {
            for (auto token : {Token::AccentHover, Token::AccentGlow, Token::Background, Token::Sidebar,
                               Token::Surface, Token::SurfaceHover, Token::Border, Token::ParticleColor,
                               Token::GradientStart, Token::GradientEnd}) {
                const auto existing = draft_.overrides.find(token);
                const auto source = authored.overrides.find(token);
                if (existing != draft_.overrides.end() && source != authored.overrides.end() &&
                    existing->second == source->second) {
                    draft_.overrides.erase(existing);
                }
            }
        }
    }
    edited_ = true;
    restore_ = false;
    sync();
    update_preview();
    message("");
}

void PaletteEditor::update_preview() {
    palette_ = generate_palette(draft_);
    for (size_t i = 0; i < token_labels_.size(); ++i) {
        set(token_labels_[i], std::string(token_names[i]) + "  " + color_hex(palette_.colors[i]));
    }
    preview_->update();
    portrait_->update();
}

void PaletteEditor::update_candidates() {
    while (QLayoutItem* item = candidates_grid_->takeAt(0)) {
        if (QWidget* w = item->widget()) delete w;
        delete item;
    }
    const auto* result = themes_.analysis(key_);
    if (!result || result->candidates.empty()) {
        auto* text = label(themes_.analysis_pending(key_) ? "Анализ…" : "Нет данных", "muted");
        candidates_grid_->addWidget(text, 0, 0, 1, 4);
        return;
    }
    int idx = 0;
    for (auto shade : result->candidates) {
        auto* item = button(nullptr, nullptr, "sample");
        auto* swatch = new CanvasWidget();
        swatch->setFixedSize(24, 17);
        swatch->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        swatch->on_paint = [shade](QPainter& painter, QWidget* w) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(qcolor(shade));
            painter.drawRoundedRect(QRectF(0, 0, w->width(), w->height()), 4, 4);
        };
        add(item, swatch);
        item->setToolTip(QString::fromStdString(color_hex(shade)));
        click(item, [this, shade] { set_color(shade); });
        candidates_grid_->addWidget(item, idx / 4, idx % 4);
        ++idx;
    }
    apply_theme_style(candidates_);
}

void PaletteEditor::message(const std::string& text, bool error) {
    set(status_, text);
    style(status_, "muted", !error);
    style(status_, "negative", error);
}

void PaletteEditor::show_file_controls(bool exporting) {
    exporting_ = exporting;
    confirm_export_.clear();
    path_action_->setText(exporting ? QStringLiteral("Экспортировать") : QStringLiteral("Импортировать"));
    if (exporting && path_entry_->text().isEmpty()) {
        const auto path = utf8_to_path(user_home_dir()) / ("aigirl-" + key_ + ".json");
        path_entry_->setText(QString::fromStdString(path_utf8(path)));
    }
    path_row_->show();
    path_entry_->setFocus();
}

void PaletteEditor::run_file_action(bool allow_overwrite) {
    std::string text = path_entry_->text().toStdString();
    if (text.starts_with("~/")) text = user_home_dir() + text.substr(1);
    if (text.empty()) {
        message("Укажите файл палитры.", true);
        return;
    }
    if (exporting_) {
        std::error_code ec;
        const std::filesystem::path path = utf8_to_path(text);
        if (!allow_overwrite && std::filesystem::exists(path, ec) && confirm_export_ != path) {
            confirm_export_ = path;
            message("Файл существует. Нажмите «Экспортировать» ещё раз, чтобы заменить.", true);
            return;
        }
        confirm_export_.clear();
        const bool ok = export_palette(path, draft_);
        message(ok ? "Палитра экспортирована." : "Не удалось экспортировать палитру.", !ok);
    } else if (auto value = import_palette(utf8_to_path(text))) {
        draft_ = *value;
        edited_ = true;
        restore_ = false;
        sync();
        update_preview();
        message("Палитра импортирована в черновик.");
    } else {
        message("Неверный формат или файл недоступен.", true);
    }
}

void PaletteEditor::choose_file() {
    if (file_dialog_) {
        file_dialog_->raise();
        file_dialog_->activateWindow();
        return;
    }
    QWidget* parent_win = root_->window();
    auto* dialog = new QFileDialog(parent_win);
    dialog->setAttribute(Qt::WA_DeleteOnClose, true);
    dialog->setWindowTitle(exporting_ ? QStringLiteral("Экспорт палитры") : QStringLiteral("Импорт палитры"));
    dialog->setNameFilter(QStringLiteral("Палитры AIGirl (*.json)"));
    dialog->setAcceptMode(exporting_ ? QFileDialog::AcceptSave : QFileDialog::AcceptOpen);
    dialog->setFileMode(exporting_ ? QFileDialog::AnyFile : QFileDialog::ExistingFile);
    dialog->setOption(QFileDialog::DontConfirmOverwrite, true);
    dialog->setDirectory(QString::fromStdString(user_home_dir()));
    if (exporting_) {
        dialog->selectFile(QString::fromStdString("aigirl-" + key_ + ".json"));
    }
    file_dialog_ = dialog;
    QObject::connect(dialog, &QFileDialog::fileSelected, dialog, [this](const QString& file) {
        if (!file.isEmpty()) {
            path_entry_->setText(file);
            run_file_action(false);
        }
    });
    QObject::connect(dialog, &QObject::destroyed, [this, dialog] {
        if (file_dialog_ == dialog) file_dialog_ = nullptr;
    });
    dialog->open();
}

void PaletteEditor::draw_picker(QPainter& painter, QWidget* widget) {
    const int w = widget->width();
    const int h = widget->height();
    if (w <= 0 || h <= 0) return;
    const auto value = to_hsl(color_at_target());
    const double selected_hue = hue_->value();
    const int hue_key = static_cast<int>(std::lround(selected_hue * 2.0));

    if (picker_cache_.width() != w || picker_cache_.height() != h || picker_cache_hue_ != hue_key) {
        picker_cache_ = QImage(w, h, QImage::Format_RGB32);
        picker_cache_hue_ = hue_key;
        for (int y = 0; y < h; ++y) {
            const double l = 1.0 - (y + 0.5) / h;
            const auto high = from_hsl({selected_hue, 1.0, l});
            const double gray = std::clamp(l, 0.0, 1.0);
            auto* scan = reinterpret_cast<QRgb*>(picker_cache_.scanLine(y));
            const double inv_w = w > 1 ? 1.0 / (w - 1) : 0.0;
            for (int x = 0; x < w; ++x) {
                const double s = x * inv_w;
                const int r = static_cast<int>(std::lround(std::clamp(gray + (high.r - gray) * s, 0.0, 1.0) * 255.0));
                const int g = static_cast<int>(std::lround(std::clamp(gray + (high.g - gray) * s, 0.0, 1.0) * 255.0));
                const int b = static_cast<int>(std::lround(std::clamp(gray + (high.b - gray) * s, 0.0, 1.0) * 255.0));
                scan[x] = qRgb(r, g, b);
            }
        }
    }

    painter.save();
    QPainterPath clip;
    clip.addRoundedRect(QRectF(0, 0, w, h), 7, 7);
    painter.setClipPath(clip);
    painter.drawImage(0, 0, picker_cache_);
    const double x = std::clamp(value.s * w, 6.0, std::max(6.0, w - 6.0));
    const double y = std::clamp((1.0 - value.l) * h, 6.0, std::max(6.0, h - 6.0));
    painter.setBrush(Qt::NoBrush);
    painter.setPen(QPen(Qt::black, 3.0));
    painter.drawEllipse(QPointF(x, y), 5.0, 5.0);
    painter.setPen(QPen(Qt::white, 1.5));
    painter.drawEllipse(QPointF(x, y), 5.0, 5.0);
    painter.restore();
}

void PaletteEditor::draw_preview(QPainter& painter, QWidget* widget) {
    const double w = widget->width();
    const double h = widget->height();
    if (w <= 0 || h <= 0) return;
    const auto surface = [&](Token token, double x, double y, double width, double height, double r) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(qcolor(palette_[token]));
        painter.drawRoundedRect(QRectF(x, y, width, height), r, r);
    };
    surface(Token::Background, 0, 0, w, h, 12);
    surface(Token::Sidebar, 1, 1, 135, h - 2, 11);
    surface(Token::SurfaceHover, 10, 57, 116, 29, 6);
    surface(Token::Accent, 11, 63, 2, 17, 1);
    paint_text(painter, "AIGirl", palette_[Token::TextPrimary], 15, 17, 16, true);
    paint_text(painter, "Главная", palette_[Token::TextSecondary], 23, 64, 12);

    const QRectF card_rect(150, 13, std::max(0.0, w - 163), std::max(0.0, h - 26));
    surface(Token::Surface, card_rect.x(), card_rect.y(), card_rect.width(), card_rect.height(), 9);
    const auto glow = palette_[Token::AccentGlow];
    QRadialGradient grad(0.68 * w, 74.0, 120.0);
    grad.setColorAt(0.0, qcolor(glow, 0.62 * std::min(1.6, palette_.glow)));
    grad.setColorAt(1.0, qcolor(glow, 0.0));
    painter.setPen(Qt::NoPen);
    painter.setBrush(grad);
    painter.drawRoundedRect(card_rect, 9, 9);

    paint_text(painter, "Активный персонаж", palette_[Token::TextPrimary], 164, 26, 16, true);
    paint_text(painter, "Codex / Antigravity", palette_[Token::TextSecondary], 164, 54, 12);
    surface(Token::Accent, 164, 77, 92, 28, 7);
    paint_text(painter, "Открыть", palette_[Token::TextOnAccent], 181, 83, 12, true);
    if (w > 420 && !original_.isNull()) {
        sprite(painter, &original_, w - 139, 17, 110, 101);
    }
}

void PaletteEditor::pick_from_sprite(double x, double y) {
    if (original_.isNull()) return;
    if (original_rgba_.isNull()) {
        original_rgba_ = original_.convertToFormat(QImage::Format_RGBA8888);
    }
    const QImage& rgba = original_rgba_;
    const double iw = rgba.width();
    const double ih = rgba.height();
    const double w = portrait_->width();
    const double h = portrait_->height();
    const double factor = std::min((w - 16.0) / iw, (h - 16.0) / ih);
    const double col = (x - (w - iw * factor) / 2.0) / factor;
    const double row = (y - (h - ih * factor) / 2.0) / factor;
    if (col < 0 || row < 0 || col >= iw || row >= ih) return;
    const auto* p = rgba.constScanLine(static_cast<int>(row)) + static_cast<int>(col) * 4;
    if (p[3] < 105) {
        message("Выберите непрозрачный пиксель.");
        return;
    }
    const Color chosen{p[0] / 255.0, p[1] / 255.0, p[2] / 255.0};
    set_color(chosen);
    eye_->setChecked(false);
    message("Выбран " + color_hex(chosen) + ".");
}

} // namespace aigirl

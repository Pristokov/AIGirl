// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#pragma once

#include <functional>
#include <initializer_list>
#include <list>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <QAbstractButton>
#include <QBoxLayout>
#include <QColor>
#include <QComboBox>
#include <QFrame>
#include <QImage>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QScrollArea>
#include <QSlider>
#include <QWidget>

#include "palette.hpp"

class QMouseEvent;
class QEnterEvent;

namespace aigirl::panel {

struct ThemeSnapshot {
    Palette primary{neutral_palette()};
    std::optional<Palette> companion;
};

const ThemeSnapshot& current_theme();
void set_current_theme(const Palette& palette, const std::optional<Palette>& companion = {});

class ToggleSwitch : public QAbstractButton {
public:
    explicit ToggleSwitch(QWidget* parent = nullptr);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void checkStateSet() override;
    void nextCheckState() override;
};

class ValueSlider : public QWidget {
public:
    ValueSlider(double minimum, double maximum, double step, int decimals = 0, QWidget* parent = nullptr);

    double value() const;
    void setValue(double v);
    void onValueChanged(std::function<void(double)> callback);

private:
    double min_{0.0};
    double max_{1.0};
    double step_{1.0};
    int decimals_{0};
    int steps_{1};
    QSlider* slider_{};
    QLabel* readout_{};
    std::function<void(double)> callback_;

    void update_readout(double v);
};

class CanvasWidget : public QWidget {
public:
    explicit CanvasWidget(QWidget* parent = nullptr);

    std::function<void(QPainter&, QWidget*)> on_paint;
    std::function<void(QMouseEvent*, QWidget*)> on_press;
    std::function<void(QMouseEvent*, QWidget*)> on_move;
    std::function<void(QMouseEvent*, QWidget*)> on_release;
    std::function<void(bool)> on_hover;

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
};

class PanelButton : public QPushButton {
public:
    explicit PanelButton(QWidget* parent = nullptr);
    QHBoxLayout* row_layout() const { return row_; }
    void set_row_layout(QHBoxLayout* row);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void changeEvent(QEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    QHBoxLayout* row_{};
    void set_children_hovered(bool hovered);
};

class PanelPopup : public QFrame {
public:
    explicit PanelPopup(QWidget* parent = nullptr);
    QFrame* body() const { return body_; }
    void popup_below(QWidget* anchor);

private:
    QFrame* body_{};
};

class FlowLayout : public QLayout {
public:
    explicit FlowLayout(QWidget* parent = nullptr, int margin = 0, int h_spacing = 6, int v_spacing = 6);
    ~FlowLayout() override;

    void addItem(QLayoutItem* item) override;
    int count() const override;
    QLayoutItem* itemAt(int index) const override;
    QLayoutItem* takeAt(int index) override;
    Qt::Orientations expandingDirections() const override;
    bool hasHeightForWidth() const override;
    int heightForWidth(int width) const override;
    QSize minimumSize() const override;
    void setGeometry(const QRect& rect) override;
    QSize sizeHint() const override;

private:
    int do_layout(const QRect& rect, bool test_only) const;

    std::vector<QLayoutItem*> items_;
    int h_space_{6};
    int v_space_{6};
};

void style(QWidget* widget, const char* name, bool enabled = true);
void repolish_tree(QWidget* widget);
void apply_theme_style(QWidget* root);
void sync_theme_inputs(QWidget* root, bool update_tooltip = false);
QFrame* box(Qt::Orientation orientation, int spacing = 0);
void set_orientation(QWidget* box_widget, Qt::Orientation orientation);
QLabel* label(const char* text, const char* css = nullptr, bool shrinkable = true);
QFrame* card(int spacing = 10);
QWidget* icon(const char* name, int size = 18);
QFrame* separator(Qt::Orientation orientation);
PanelButton* button(const char* text, const char* symbol = nullptr, const char* css = nullptr);
QScrollArea* scroll(QWidget* child);
QWidget* setting(QWidget* parent, const char* title, QWidget* control, const char* description = nullptr);
void add(QWidget* parent, QWidget* child, bool expand = false, Qt::Alignment alignment = {});
void set(QLabel* label, const std::string& value);

QComboBox* combo(std::initializer_list<std::pair<const char*, const char*>> items = {});
void combo_clear(QComboBox* box);
void combo_append(QComboBox* box, const std::string& id, const std::string& text);
bool combo_set_id(QComboBox* box, const std::string& id);
std::string combo_id(const QComboBox* box);

void click(QAbstractButton* button, std::function<void()> callback);
void toggle(QAbstractButton* control, std::function<void(bool)> callback);
void change(QComboBox* combo, std::function<void(std::string)> callback);
void slide(ValueSlider* slider, std::function<void(double)> callback);
void enter(QLineEdit* entry, std::function<void(std::string)> callback);
ValueSlider* slider(double minimum, double maximum, double step, int decimals = 0);

QString stylesheet(const Palette& palette, const std::optional<Palette>& companion = {});
QColor qcolor(Color color, double alpha = 1.0);
void sprite(QPainter& painter, const QImage* image, double x, double y, double w, double h);

class SpriteArt {
public:
    ~SpriteArt() = default;
    const QImage* get(const std::string& character, const std::string& state);
    std::vector<std::string> poses(const std::string& character) const;
    void release_poses(const std::string& character, bool keep_idle = true);

private:
    struct Image {
        std::string key;
        std::string state;
        QImage image;
    };
    std::list<Image> images_;
};

} // namespace aigirl::panel

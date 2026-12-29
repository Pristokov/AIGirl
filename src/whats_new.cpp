// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "whats_new.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>

#include <QAbstractButton>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QVBoxLayout>
#include <QWindow>

namespace aigirl {
namespace {

constexpr int kShadowPad = 14;
constexpr int kCardRadius = 16;

QColor to_qcolor(const Color& c, double alpha = 1.0) {
    return QColor::fromRgbF(
        std::clamp(c.r, 0.0, 1.0),
        std::clamp(c.g, 0.0, 1.0),
        std::clamp(c.b, 0.0, 1.0),
        std::clamp(alpha, 0.0, 1.0));
}

Color mix_color(const Color& a, const Color& b, double t) {
    return {
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t
    };
}

std::vector<int> parse_version_nums(const std::string& raw) {
    std::string s = raw;
    s.erase(s.begin(), std::find_if(s.begin(), s.end(), [](unsigned char c) { return !std::isspace(c); }));
    s.erase(std::find_if(s.rbegin(), s.rend(), [](unsigned char c) { return !std::isspace(c); }).base(), s.end());
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V')) s.erase(s.begin());
    if (const auto plus = s.find('+'); plus != std::string::npos) s.resize(plus);
    if (const auto dash = s.find('-'); dash != std::string::npos) s.resize(dash);

    std::vector<int> nums;
    std::stringstream ss(s);
    std::string part;
    while (std::getline(ss, part, '.')) {
        int val = 0;
        bool any = false;
        for (unsigned char c : part) {
            if (!std::isdigit(c)) break;
            val = val * 10 + (c - '0');
            any = true;
        }
        nums.push_back(any ? val : 0);
    }
    while (nums.size() < 3) nums.push_back(0);
    return nums;
}

int compare_release_versions(const std::string& lhs, const std::string& rhs) {
    const auto a = parse_version_nums(lhs);
    const auto b = parse_version_nums(rhs);
    const size_t n = std::max(a.size(), b.size());
    for (size_t i = 0; i < n; ++i) {
        const int av = i < a.size() ? a[i] : 0;
        const int bv = i < b.size() ? b[i] : 0;
        if (av != bv) return av < bv ? -1 : 1;
    }
    return 0;
}

const std::vector<ReleaseSummary>& release_history() {
    // Keep summaries short, friendly, and free of technical jargon. Newest first.
    static const std::vector<ReleaseSummary> kReleases = {
        {
            "v0.1.0-OB",
            {
                "Первая публичная версия AIGirl с открытым исходным кодом."
            }
        }
    };
    return kReleases;
}

class WhatsNewPopup : public QWidget {
public:
    WhatsNewPopup(const std::vector<ReleaseSummary>& summaries,
                  const std::string& header_badge,
                  const Palette& palette)
        : QWidget(nullptr, Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::NoDropShadowWindowHint),
          palette_(palette) {
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_DeleteOnClose, true);
        setWindowTitle(QStringLiteral("Что нового — AIGirl"));

#ifdef _WIN32
        const QString font_family = QStringLiteral("\"Segoe UI\", sans-serif");
#else
        const QString font_family = QStringLiteral("\"Inter\", \"Adwaita Sans\", \"Noto Sans\", sans-serif");
#endif
        const QString c_text = QString::fromStdString(color_hex(palette_[Token::TextPrimary]));
        const QString c_muted = QString::fromStdString(color_hex(palette_[Token::TextSecondary]));
        const QString c_accent = QString::fromStdString(color_hex(palette_[Token::Accent]));
        const QString c_on_accent = QString::fromStdString(color_hex(palette_[Token::TextOnAccent]));
        const QString c_border = QString::fromStdString(color_hex(palette_[Token::Border]));
        const QString c_pill_bg = QString::fromStdString(color_hex(mix_color(palette_[Token::Surface], palette_[Token::Accent], 0.16)));
        const QString c_accent_hover = QString::fromStdString(color_hex(mix_color(palette_[Token::Accent], Color{1.0, 1.0, 1.0}, 0.12)));
        const QString c_quiet_hover = QString::fromStdString(color_hex(mix_color(palette_[Token::Surface], palette_[Token::TextPrimary], 0.10)));
        const QString c_scroll_handle = QString::fromStdString(color_hex(mix_color(palette_[Token::Border], palette_[Token::Accent], 0.28)));

        setStyleSheet(QStringLiteral(
            "QLabel { font-family: %1; background: transparent; }"
            "QScrollArea { background: transparent; border: none; }"
            "QScrollArea > QWidget > QWidget { background: transparent; }"
            "QScrollBar:vertical { background: transparent; width: 6px; margin: 2px 0; }"
            "QScrollBar::handle:vertical { background: %8; border-radius: 3px; min-height: 24px; }"
            "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"
            "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }"
            "QPushButton#wn-close {"
            "  font-family: %1; font-size: 14px; font-weight: 600;"
            "  color: %2; background: transparent; border: none; border-radius: 8px;"
            "}"
            "QPushButton#wn-close:hover { background: %3; color: %4; }"
            "QPushButton#wn-ok {"
            "  font-family: %1; font-size: 13px; font-weight: 600;"
            "  color: %5; background: %6; border: none; border-radius: 10px;"
            "  padding: 8px 24px;"
            "}"
            "QPushButton#wn-ok:hover { background: %7; }"
            "QPushButton#wn-ok:pressed { background: %6; }")
            .arg(font_family, c_muted, c_quiet_hover, c_text, c_on_accent, c_accent, c_accent_hover, c_scroll_handle));

        auto* outer = new QVBoxLayout(this);
        outer->setContentsMargins(kShadowPad + 20, kShadowPad + 18, kShadowPad + 20, kShadowPad + 18);
        outer->setSpacing(12);

        // Header
        auto* header = new QHBoxLayout();
        header->setSpacing(10);

        auto* title = new QLabel(QStringLiteral("Что нового"), this);
        title->setStyleSheet(QStringLiteral("color: %1; font-size: 16px; font-weight: 700;").arg(c_text));
        header->addWidget(title);

        if (!header_badge.empty()) {
            auto* pill = new QLabel(QString::fromStdString(header_badge), this);
            pill->setStyleSheet(QStringLiteral(
                "color: %1; background: %2; border: 1px solid %3; border-radius: 8px;"
                "padding: 2px 8px; font-size: 11px; font-weight: 600;")
                .arg(c_accent, c_pill_bg, c_border));
            header->addWidget(pill, 0, Qt::AlignVCenter);
        }

        header->addStretch(1);

        auto* close_btn = new QPushButton(QStringLiteral("✕"), this);
        close_btn->setObjectName(QStringLiteral("wn-close"));
        close_btn->setFixedSize(28, 28);
        close_btn->setCursor(Qt::PointingHandCursor);
        close_btn->setToolTip(QStringLiteral("Закрыть"));
        connect(close_btn, &QPushButton::clicked, this, &QWidget::close);
        header->addWidget(close_btn);
        outer->addLayout(header);

        // Divider
        auto* sep = new QFrame(this);
        sep->setFixedHeight(1);
        sep->setStyleSheet(QStringLiteral("background: %1; border: none;").arg(c_border));
        outer->addWidget(sep);

        const bool multi = summaries.size() > 1;
        auto* list_widget = new QWidget(this);
        auto* list_layout = new QVBoxLayout(list_widget);
        list_layout->setContentsMargins(0, 0, multi ? 6 : 0, 0);
        list_layout->setSpacing(multi ? 12 : 9);

        for (size_t s_idx = 0; s_idx < summaries.size(); ++s_idx) {
            const auto& summary = summaries[s_idx];
            if (multi) {
                if (s_idx > 0) {
                    auto* sub_sep = new QFrame(list_widget);
                    sub_sep->setFixedHeight(1);
                    sub_sep->setStyleSheet(QStringLiteral("background: %1; border: none;").arg(c_border));
                    list_layout->addWidget(sub_sep);
                }
                auto* ver_row = new QHBoxLayout();
                ver_row->setContentsMargins(0, 0, 0, 0);
                auto* ver_pill = new QLabel(QString::fromStdString(summary.version), list_widget);
                ver_pill->setStyleSheet(QStringLiteral(
                    "color: %1; background: %2; border: 1px solid %3; border-radius: 7px;"
                    "padding: 2px 8px; font-size: 11px; font-weight: 700;")
                    .arg(c_accent, c_pill_bg, c_border));
                ver_row->addWidget(ver_pill);
                ver_row->addStretch(1);
                list_layout->addLayout(ver_row);
            }

            auto* items_layout = new QVBoxLayout();
            items_layout->setContentsMargins(0, 0, 0, 0);
            items_layout->setSpacing(8);
            for (const auto& text : summary.items) {
                auto* row = new QHBoxLayout();
                row->setContentsMargins(0, 0, 0, 0);
                row->setSpacing(10);

                auto* dot = new QFrame(list_widget);
                dot->setFixedSize(6, 6);
                dot->setStyleSheet(QStringLiteral("background: %1; border-radius: 3px; border: none;").arg(c_accent));
                auto* dot_col = new QVBoxLayout();
                dot_col->setContentsMargins(0, 6, 0, 0);
                dot_col->addWidget(dot, 0, Qt::AlignTop);
                dot_col->addStretch(1);
                row->addLayout(dot_col);

                auto* item_lbl = new QLabel(QString::fromUtf8(text), list_widget);
                item_lbl->setWordWrap(true);
                item_lbl->setStyleSheet(QStringLiteral("color: %1; font-size: 13px;").arg(c_text));
                row->addWidget(item_lbl, 1);

                items_layout->addLayout(row);
            }
            list_layout->addLayout(items_layout);
        }

        const int content_width = multi ? 434 : 418;
        list_widget->setFixedWidth(content_width - 40);
        list_widget->adjustSize();

        if (multi && list_widget->sizeHint().height() > 320) {
            auto* scroller = new QScrollArea(this);
            scroller->setWidgetResizable(true);
            scroller->setFrameShape(QFrame::NoFrame);
            scroller->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            scroller->setWidget(list_widget);
            scroller->setFixedHeight(320);
            outer->addWidget(scroller);
        } else {
            outer->addWidget(list_widget);
        }

        outer->addSpacing(4);

        // Footer
        auto* footer = new QHBoxLayout();
        footer->addStretch(1);
        auto* ok_btn = new QPushButton(QStringLiteral("Понятно"), this);
        ok_btn->setObjectName(QStringLiteral("wn-ok"));
        ok_btn->setCursor(Qt::PointingHandCursor);
        ok_btn->setDefault(true);
        connect(ok_btn, &QPushButton::clicked, this, &QWidget::close);
        footer->addWidget(ok_btn);
        outer->addLayout(footer);

        setFixedWidth(content_width + kShadowPad * 2);
        adjustSize();
        ok_btn->setFocus();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const QRectF card = QRectF(rect()).adjusted(kShadowPad, kShadowPad, -kShadowPad, -kShadowPad);

        // Soft layered drop shadow
        p.setPen(Qt::NoPen);
        for (int i = 0; i < 6; ++i) {
            const double spread = static_cast<double>(i + 1) * 2.0;
            const double alpha = 0.16 * (1.0 - static_cast<double>(i) / 6.0);
            p.setBrush(QColor::fromRgbF(0.0, 0.0, 0.0, alpha));
            p.drawRoundedRect(card.adjusted(-spread * 0.5, -spread * 0.25 + 3.0, spread * 0.5, spread * 0.75 + 3.0),
                              kCardRadius + spread * 0.4, kCardRadius + spread * 0.4);
        }

        // Card fill + subtle accent-tinted border
        const Color surface = palette_[Token::Surface];
        const Color border = mix_color(palette_[Token::Border], palette_[Token::Accent], 0.38);
        p.setBrush(to_qcolor(surface, 0.97));
        p.setPen(QPen(to_qcolor(border, 0.95), 1.25));
        p.drawRoundedRect(card, kCardRadius, kCardRadius);
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Escape || event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            close();
            event->accept();
            return;
        }
        QWidget::keyPressEvent(event);
    }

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
                if (QWindow* handle = windowHandle(); handle && handle->startSystemMove()) {
                    event->accept();
                    return;
                }
                dragging_ = true;
                drag_offset_ = event->globalPosition().toPoint() - frameGeometry().topLeft();
                event->accept();
                return;
            }
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (dragging_ && (event->buttons() & Qt::LeftButton)) {
            move(event->globalPosition().toPoint() - drag_offset_);
            event->accept();
            return;
        }
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton && dragging_) {
            dragging_ = false;
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

private:
    Palette palette_;
    bool dragging_{false};
    QPoint drag_offset_;
};

} // namespace

ReleaseSummary release_summary_for(const std::string& version) {
    const auto& history = release_history();
    for (const auto& entry : history) {
        if (entry.version == version) return entry;
    }
    ReleaseSummary fallback = history.front();
    if (!version.empty()) fallback.version = version;
    return fallback;
}

std::vector<ReleaseSummary> release_summaries_since(const std::string& previous_version,
                                                    const std::string& current_version) {
    const auto& history = release_history();
    if (!previous_version.empty() && compare_release_versions(previous_version, current_version) < 0) {
        std::vector<ReleaseSummary> missed;
        for (const auto& entry : history) {
            if (compare_release_versions(entry.version, previous_version) > 0 &&
                compare_release_versions(entry.version, current_version) <= 0) {
                missed.push_back(entry);
            }
        }
        if (!missed.empty()) return missed;
    }
    return {release_summary_for(current_version)};
}

QWidget* create_whats_new_popup(const std::string& version,
                                const Palette& palette,
                                QWidget* center_on,
                                const std::string& previous_version) {
    const auto summaries = release_summaries_since(previous_version, version);
    std::string header_badge = version;
    if (summaries.size() > 1 && !previous_version.empty()) {
        header_badge = previous_version + " → " + version;
    }
    auto* popup = new WhatsNewPopup(summaries, header_badge, palette);

    QScreen* screen = nullptr;
    QRect target_area;
    if (center_on && center_on->isVisible()) {
        screen = center_on->screen();
        target_area = center_on->frameGeometry();
    }
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen && !QGuiApplication::screens().isEmpty()) {
        screen = QGuiApplication::screens().front();
    }
    const QRect screen_area = screen ? screen->availableGeometry() : QRect(0, 0, 1280, 720);
    if (target_area.isEmpty()) target_area = screen_area;

    int x = target_area.x() + (target_area.width() - popup->width()) / 2;
    int y = target_area.y() + (target_area.height() - popup->height()) / 2;
    x = std::clamp(x, screen_area.x(), std::max(screen_area.x(), screen_area.right() - popup->width() + 1));
    y = std::clamp(y, screen_area.y(), std::max(screen_area.y(), screen_area.bottom() - popup->height() + 1));
    popup->move(x, y);
    if (center_on && center_on->isVisible()) {
        popup->winId();
        if (QWindow* ph = popup->windowHandle(); ph && center_on->windowHandle()) {
            ph->setTransientParent(center_on->windowHandle());
        }
    }
    popup->show();
    popup->raise();
    popup->activateWindow();
    return popup;
}

} // namespace aigirl

// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Егор Пристоков/Pristokov
//
// This file is part of AIGirl.
// AIGirl is free software: you can redistribute it and/or modify it under
// the terms of the GNU General Public License as published by the Free
// Software Foundation, version 3 of the License.

#include "panel_ui.hpp"
#include "characters/catalog.hpp"
#include "characters/sprite.hpp"
#include "platform.hpp"

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <mutex>
#include <numbers>
#include <sstream>
#include <utility>

#include <QAbstractItemView>
#include <QApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QLinearGradient>
#include <QListView>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QProxyStyle>
#include <QScreen>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStyle>
#include <QStyleFactory>
#include <QStyleOption>
#include <QStyleOptionButton>
#include <QStyleOptionComboBox>
#include <QStyleOptionProgressBar>
#include <QStyleOptionSlider>
#include <QToolTip>
#include <QTransform>
#include <QVBoxLayout>

namespace aigirl::panel {
namespace {

constexpr double pi = std::numbers::pi_v<double>;

ThemeSnapshot& mutable_theme() {
    static ThemeSnapshot snapshot;
    return snapshot;
}

std::string normalize_class_prop(const char* name) {
    std::string out = "cls_";
    if (!name) return out;
    for (const char* p = name; *p; ++p) {
        out.push_back(*p == '-' ? '_' : *p);
    }
    return out;
}

std::string rgba_css(Color c, double alpha = 1.0) {
    const int r = static_cast<int>(std::lround(std::clamp(c.r, 0.0, 1.0) * 255.0));
    const int g = static_cast<int>(std::lround(std::clamp(c.g, 0.0, 1.0) * 255.0));
    const int b = static_cast<int>(std::lround(std::clamp(c.b, 0.0, 1.0) * 255.0));
    const int a = static_cast<int>(std::lround(std::clamp(alpha, 0.0, 1.0) * 255.0));
    return "rgba(" + std::to_string(r) + "," + std::to_string(g) + "," + std::to_string(b) + "," + std::to_string(a) + ")";
}

void update_panel_button_margins(PanelButton* btn) {
    auto* row = btn ? btn->row_layout() : nullptr;
    if (!row) return;
    if (btn->property("cls_sample").toBool()) {
        row->setContentsMargins(3, 3, 3, 3);
    } else if (btn->property("cls_icon_compact").toBool()) {
        row->setContentsMargins(5, 4, 5, 4);
    } else if (btn->property("cls_return").toBool()) {
        row->setContentsMargins(16, 8, 16, 8);
    } else if (btn->property("cls_action_btn").toBool()) {
        row->setContentsMargins(14, 9, 14, 9);
        row->setSpacing(9);
    } else if (btn->property("cls_back_pill").toBool()) {
        row->setContentsMargins(14, 6, 16, 6);
        row->setSpacing(7);
    } else if (btn->property("cls_pose_btn").toBool()) {
        row->setContentsMargins(6, 6, 6, 6);
        row->setSpacing(4);
    } else if (btn->property("cls_scene_title").toBool()) {
        row->setContentsMargins(8, 3, 8, 3);
    } else if (btn->property("cls_nav").toBool()) {
        row->setContentsMargins(8, 5, 8, 5);
        row->setSpacing(7);
    } else if (btn->property("cls_family_filter").toBool()) {
        row->setContentsMargins(8, 5, 8, 5);
    } else {
        row->setContentsMargins(10, 5, 10, 5);
    }
}

QColor themed_fg_color(const QWidget* widget) {
    const auto& p = current_theme().primary;
    if (!widget) return qcolor(p[Token::TextPrimary]);
    if (!widget->isEnabled()) return qcolor(p[Token::TextSecondary]);

    const QWidget* btn = nullptr;
    for (const QWidget* cur = widget; cur; cur = cur->parentWidget()) {
        if (qobject_cast<const QAbstractButton*>(cur)) {
            btn = cur;
            break;
        }
        if (cur->property("cls_provider_mark").toBool()) {
            return qcolor(p[Token::TextOnAccent]);
        }
    }
    if (btn) {
        if (!btn->isEnabled()) return qcolor(p[Token::TextSecondary]);
        const auto* ab = static_cast<const QAbstractButton*>(btn);
        const bool checked = ab->isChecked();
        if (btn->property("cls_current").toBool() || btn->property("cls_primary").toBool() ||
            (btn->property("cls_tab_btn").toBool() && checked) ||
            (btn->property("cls_toggle_btn").toBool() && checked)) {
            return qcolor(p[Token::TextOnAccent]);
        }
        if (btn->property("cls_active_dir").toBool()) return qcolor(p[Token::Accent]);
        if (btn->property("cls_search_hit").toBool()) return qcolor(p[Token::AccentSecondary]);
        if (btn->property("cls_quiet").toBool()) {
            const bool hovered = btn->underMouse() || widget->property("cls_parent_hover").toBool();
            return qcolor(hovered ? p[Token::TextPrimary] : p[Token::TextSecondary]);
        }
        return qcolor(p[Token::TextPrimary]);
    }

    if (widget->property("cls_positive").toBool()) return qcolor(success_color);
    if (widget->property("cls_caution").toBool()) return qcolor(warning_color);
    if (widget->property("cls_negative").toBool()) return qcolor(error_color);
    if (widget->property("cls_brand").toBool() || widget->property("cls_accent_icon").toBool()) {
        return qcolor(p[Token::Accent]);
    }
    if (widget->property("cls_accent_label").toBool() || widget->property("cls_status_active").toBool()) {
        return qcolor(p[Token::AccentSecondary]);
    }
    if (widget->property("cls_detail_body").toBool()) {
        return qcolor(mix(p[Token::TextPrimary], p[Token::TextSecondary], 0.22));
    }
    if (widget->property("cls_muted").toBool() || widget->property("cls_version_badge").toBool() ||
        widget->property("cls_meta_key").toBool()) {
        return qcolor(p[Token::TextSecondary]);
    }
    return qcolor(p[Token::TextPrimary]);
}

QFont panel_base_font() {
    QFont f;
#ifdef _WIN32
    f.setFamily(QStringLiteral("Segoe UI"));
#elif defined(__APPLE__)
    f.setFamily(QStringLiteral(".AppleSystemUIFont"));
#else
    f.setFamily(QStringLiteral("Inter"));
#endif
    f.setPixelSize(13);
    f.setWeight(QFont::Normal);
    return f;
}

void update_widget_font(QWidget* w) {
    if (!w) return;
    const bool is_label = qobject_cast<QLabel*>(w) != nullptr;
    const bool is_btn = qobject_cast<QAbstractButton*>(w) != nullptr;
    if (!is_label && !is_btn) return;

    QFont f = panel_base_font();
    if (is_label) {
        if (w->property("cls_brand").toBool()) {
            f.setPixelSize(22);
            f.setWeight(QFont::DemiBold);
        } else if (w->property("cls_version_badge").toBool()) {
            f.setPixelSize(11);
            f.setWeight(QFont::Medium);
        } else if (w->property("cls_tag_pill").toBool()) {
            f.setPixelSize(11);
            f.setWeight(QFont::Medium);
        } else if (w->property("cls_detail_title").toBool()) {
            f.setPixelSize(17);
            f.setWeight(QFont::DemiBold);
        } else if (w->property("cls_detail_heading").toBool()) {
            f.setPixelSize(14);
            f.setWeight(QFont::DemiBold);
        } else if (w->property("cls_detail_body").toBool()) {
            f.setPixelSize(12);
            f.setWeight(QFont::Normal);
        } else if (w->property("cls_meta_key").toBool()) {
            f.setPixelSize(12);
            f.setWeight(QFont::Medium);
        } else if (w->property("cls_meta_val").toBool()) {
            f.setPixelSize(12);
            f.setWeight(QFont::Medium);
        } else if (w->property("cls_tiny").toBool()) {
            f.setPixelSize(12);
        } else if (w->property("cls_title").toBool()) {
            f.setPixelSize(26);
            f.setWeight(QFont::DemiBold);
        } else if (w->property("cls_hero_name").toBool()) {
            f.setPixelSize(w->property("cls_triple").toBool() ? 15 : (w->property("cls_dual").toBool() ? 19 : 26));
            f.setWeight(QFont::DemiBold);
        } else if (w->property("cls_section").toBool() || w->property("cls_quota_title").toBool()) {
            f.setPixelSize(18);
            f.setWeight(QFont::Medium);
        } else if (w->property("cls_card_name").toBool()) {
            f.setPixelSize(15);
            f.setWeight(QFont::Medium);
        } else if (w->property("cls_metric_row").toBool()) {
            f.setPixelSize(14);
        } else if (w->property("cls_metric_value").toBool()) {
            f.setPixelSize(14);
            f.setWeight(QFont::Medium);
        } else if (const QWidget* pw = w->parentWidget(); qobject_cast<const QAbstractButton*>(pw)) {
            if (pw->property("cls_return").toBool()) {
                f.setPixelSize(18);
                f.setWeight(QFont::Medium);
            } else if (pw->property("cls_action_btn").toBool()) {
                f.setPixelSize(15);
                f.setWeight(QFont::DemiBold);
            } else if (pw->property("cls_back_pill").toBool()) {
                f.setPixelSize(13);
                f.setWeight(QFont::Medium);
            } else if (pw->property("cls_pose_btn").toBool()) {
                f.setPixelSize(12);
                f.setWeight(pw->property("cls_primary").toBool() ? QFont::DemiBold : QFont::Normal);
            } else if (pw->property("cls_current").toBool() || pw->property("cls_primary").toBool()) {
                f.setPixelSize(pw->property("cls_nav").toBool() ? 12 : 13);
                f.setWeight(QFont::Medium);
            } else if (pw->property("cls_nav").toBool()) {
                f.setPixelSize(12);
                f.setWeight(QFont::Normal);
            }
        }
    } else if (is_btn) {
        const auto* ab = static_cast<const QAbstractButton*>(w);
        const bool bold = w->property("cls_primary").toBool() || w->property("cls_current").toBool() ||
                          (w->property("cls_tab_btn").toBool() && ab->isChecked()) ||
                          (w->property("cls_toggle_btn").toBool() && ab->isChecked());
        if (bold) f.setWeight(QFont::Medium);
    }
    if (w->font() != f) w->setFont(f);
}

QBrush dual_linear_brush(const QRectF& rect, const Color& c1, const Color& c2, bool diagonal = false) {
    QLinearGradient grad(rect.left(), rect.top(), rect.right(), diagonal ? rect.bottom() : rect.top());
    grad.setColorAt(0.0, qcolor(c1));
    if (!diagonal) grad.setColorAt(0.5, qcolor(mix(c1, c2, 0.5)));
    grad.setColorAt(1.0, qcolor(c2));
    return QBrush(grad);
}

class PanelThemeStyle : public QProxyStyle {
public:
    PanelThemeStyle() : QProxyStyle(QStyleFactory::create(QStringLiteral("Fusion"))) {}

    void polish(QWidget* w) override {
        QProxyStyle::polish(w);
        if (!w) return;
        update_widget_font(w);
        if (w->property("cls_version_badge").toBool()) {
            w->setContentsMargins(7, 2, 7, 2);
        }
        if (w->property("cls_tag_pill").toBool()) {
            w->setContentsMargins(8, 3, 8, 3);
        }
        if (qobject_cast<QAbstractButton*>(w) || qobject_cast<QComboBox*>(w)) {
            w->setAttribute(Qt::WA_Hover, true);
        }
        if (auto* le = qobject_cast<QLineEdit*>(w)) {
            le->setTextMargins(6, 0, 6, 0);
            le->setMinimumHeight(std::max(le->minimumHeight(), 29));
        }
        if (auto* pt = qobject_cast<QPlainTextEdit*>(w)) {
            pt->setFrameShape(QFrame::StyledPanel);
            pt->setAutoFillBackground(false);
            if (pt->document()) pt->document()->setDocumentMargin(8.0);
            if (QWidget* vp = pt->viewport()) vp->setAutoFillBackground(false);
        }
        if (auto* pb = qobject_cast<QProgressBar*>(w); pb && pb->property("cls_quota_bar").toBool()) {
            pb->setFixedHeight(9);
            pb->setMinimumWidth(std::max(pb->minimumWidth(), 90));
        }
        if (auto* cb = qobject_cast<QComboBox*>(w)) {
            cb->setMinimumHeight(std::max(cb->minimumHeight(), 28));
        }
    }

    int pixelMetric(PixelMetric metric, const QStyleOption* opt, const QWidget* widget) const override {
        if (widget && qobject_cast<const QScrollBar*>(widget)) {
            if (metric == PM_ScrollBarExtent) return 8;
            if (metric == PM_ScrollBarSliderMin) return 24;
        }
        if (widget && qobject_cast<const QSlider*>(widget)) {
            if (metric == PM_SliderThickness) return 18;
            if (metric == PM_SliderLength) return 14;
            if (metric == PM_SliderControlThickness) return 14;
        }
        if (metric == PM_DefaultFrameWidth && widget &&
            (qobject_cast<const QLineEdit*>(widget) || qobject_cast<const QPlainTextEdit*>(widget))) {
            return 1;
        }
        return QProxyStyle::pixelMetric(metric, opt, widget);
    }

    QSize sizeFromContents(ContentsType type, const QStyleOption* opt, const QSize& contents_size,
                           const QWidget* widget) const override {
        if (type == CT_PushButton && widget && !widget->property("cls_panel_btn").toBool()) {
            QSize sz = contents_size;
            sz.rwidth() += 22;
            sz.rheight() = std::max(sz.height() + 12, 34);
            return sz;
        }
        if (type == CT_ComboBox && widget) {
            QSize sz = QProxyStyle::sizeFromContents(type, opt, contents_size, widget);
            sz.rwidth() = std::max(sz.width(), contents_size.width() + 42);
            sz.rheight() = std::max(sz.height(), 30);
            return sz;
        }
        if (type == CT_LineEdit && widget) {
            QSize sz = QProxyStyle::sizeFromContents(type, opt, contents_size, widget);
            sz.rheight() = std::max(sz.height(), 29);
            return sz;
        }
        return QProxyStyle::sizeFromContents(type, opt, contents_size, widget);
    }

    QRect subElementRect(SubElement element, const QStyleOption* opt, const QWidget* widget) const override {
        if (element == SE_LineEditContents && widget) {
            return opt->rect.adjusted(6, 2, -6, -2);
        }
        if (element == SE_PushButtonContents && widget && !widget->property("cls_panel_btn").toBool()) {
            return opt->rect.adjusted(10, 4, -10, -4);
        }
        return QProxyStyle::subElementRect(element, opt, widget);
    }

    QRect subControlRect(ComplexControl cc, const QStyleOptionComplex* opt, SubControl sc,
                         const QWidget* widget) const override {
        if (cc == CC_ComboBox) {
            if (sc == SC_ComboBoxFrame) return opt->rect;
            if (sc == SC_ComboBoxArrow) return QRect(opt->rect.right() - 24, opt->rect.top(), 24, opt->rect.height());
            if (sc == SC_ComboBoxEditField) return opt->rect.adjusted(10, 2, -26, -2);
        }
        if (cc == CC_ScrollBar) {
            if (sc == SC_ScrollBarSubLine || sc == SC_ScrollBarAddLine) return {};
            if (sc == SC_ScrollBarGroove) return opt->rect.adjusted(1, 2, -1, -2);
            return QProxyStyle::subControlRect(cc, opt, sc, widget);
        }
        return QProxyStyle::subControlRect(cc, opt, sc, widget);
    }

    void drawPrimitive(PrimitiveElement pe, const QStyleOption* opt, QPainter* p,
                       const QWidget* widget) const override {
        if (!p || !widget) {
            QProxyStyle::drawPrimitive(pe, opt, p, widget);
            return;
        }
        const auto& theme = current_theme();
        const auto& pal = theme.primary;
        const bool dual = theme.companion.has_value();

        if (pe == PE_Widget || pe == PE_Frame) {
            if (widget->property("cls_aigirl_panel").toBool()) {
                p->save();
                p->setRenderHint(QPainter::Antialiasing, true);
                const QRectF r = QRectF(opt->rect).adjusted(0.5, 0.5, -0.5, -0.5);
                if (dual) {
                    const auto& p2 = *theme.companion;
                    QLinearGradient grad(r.left(), 0, r.right(), 0);
                    grad.setColorAt(0.0, qcolor(mix(pal[Token::GradientStart], pal[Token::Background], 0.35)));
                    grad.setColorAt(0.5, qcolor(mix(pal[Token::Background], p2[Token::Background], 0.5)));
                    grad.setColorAt(1.0, qcolor(mix(p2[Token::GradientEnd], p2[Token::Background], 0.35)));
                    p->setBrush(grad);
                    p->setPen(QPen(qcolor(mix(pal[Token::Border], p2[Token::Border], 0.5)), 1.0));
                } else {
                    QLinearGradient grad(r.left() + r.width() * 0.15, r.top(),
                                         r.left() + r.width() * 0.85, r.bottom());
                    grad.setColorAt(0.0, qcolor(pal[Token::GradientStart]));
                    grad.setColorAt(0.52, qcolor(pal[Token::Background]));
                    grad.setColorAt(1.0, qcolor(pal[Token::GradientEnd]));
                    p->setBrush(grad);
                    p->setPen(QPen(qcolor(pal[Token::Border]), 1.0));
                }
                p->drawRoundedRect(r, 14.0, 14.0);
                p->restore();
                return;
            }
            if (widget->property("cls_topbar").toBool()) {
                p->save();
                const Color bc = dual ? mix(pal[Token::Border], (*theme.companion)[Token::Border], 0.5) : pal[Token::Border];
                p->setPen(QPen(qcolor(bc), 1.0));
                const double y = opt->rect.bottom() + 0.5;
                p->drawLine(QPointF(opt->rect.left(), y), QPointF(opt->rect.right() + 1.0, y));
                p->restore();
                return;
            }
            if (widget->property("cls_rail").toBool()) {
                p->save();
                p->setRenderHint(QPainter::Antialiasing, true);
                const QRectF r = QRectF(opt->rect).adjusted(1.0, 0.0, 0.0, -1.0);
                QPainterPath path;
                const double rad = 13.0;
                path.moveTo(r.left(), r.top());
                path.lineTo(r.right() + 1.0, r.top());
                path.lineTo(r.right() + 1.0, r.bottom() + 1.0);
                path.lineTo(r.left() + rad, r.bottom() + 1.0);
                path.arcTo(QRectF(r.left(), r.bottom() + 1.0 - 2.0 * rad, 2.0 * rad, 2.0 * rad), 270.0, -90.0);
                path.closeSubpath();
                p->fillPath(path, qcolor(pal[Token::Sidebar], dual ? 0.72 : 0.70));
                const Color bc = dual ? mix(pal[Token::Border], (*theme.companion)[Token::Border], 0.5) : pal[Token::Border];
                p->setPen(QPen(qcolor(bc, 0.66), 1.0));
                p->drawLine(QPointF(r.right() + 0.5, r.top()), QPointF(r.right() + 0.5, r.bottom() + 1.0));
                p->restore();
                return;
            }
            if (widget->property("cls_card").toBool()) {
                p->save();
                p->setRenderHint(QPainter::Antialiasing, true);
                const QRectF r = QRectF(opt->rect).adjusted(0.5, 0.5, -0.5, -0.5);
                if (dual) {
                    const auto& p2 = *theme.companion;
                    p->setBrush(dual_linear_brush(r, pal[Token::Surface], p2[Token::Surface]));
                    const Color bc = widget->property("cls_active_card").toBool()
                        ? pal[Token::Accent]
                        : mix(pal[Token::Border], p2[Token::Border], 0.5);
                    p->setPen(QPen(qcolor(bc, widget->property("cls_active_card").toBool() ? 1.0 : 0.55), 1.0));
                } else {
                    p->setBrush(qcolor(pal[Token::Surface]));
                    const bool active = widget->property("cls_active_card").toBool();
                    p->setPen(QPen(qcolor(active ? pal[Token::Accent] : pal[Token::Border], active ? 1.0 : 0.55), 1.0));
                }
                p->drawRoundedRect(r, 18.0, 18.0);
                p->restore();
                return;
            }
            if (widget->property("cls_provider_mark").toBool()) {
                p->save();
                p->setRenderHint(QPainter::Antialiasing, true);
                const QRectF r = QRectF(opt->rect).adjusted(0.5, 0.5, -0.5, -0.5);
                p->setBrush(qcolor(pal[Token::Background], 0.86));
                const Color border_c = dual
                    ? mix(mix(pal[Token::Border], (*theme.companion)[Token::Border], 0.5),
                          mix(pal[Token::Accent], (*theme.companion)[Token::Accent], 0.5), 0.30)
                    : mix(pal[Token::Border], pal[Token::Accent], 0.30);
                p->setPen(QPen(qcolor(border_c, 0.85), 1.0));
                p->drawRoundedRect(r, 11.0, 11.0);
                p->restore();
                return;
            }
            if (widget->property("cls_dev_badge").toBool()) {
                p->save();
                p->setRenderHint(QPainter::Antialiasing, true);
                const QRectF r = QRectF(opt->rect).adjusted(0.5, 0.5, -0.5, -0.5);
                p->setBrush(qcolor(pal[Token::Background], 0.86));
                p->setPen(QPen(qcolor(mix(pal[Token::Border], pal[Token::Accent], 0.30), 0.85), 1.0));
                p->drawRoundedRect(r, 11.0, 11.0);
                p->restore();
                return;
            }
            if (widget->property("cls_family_pill").toBool()) {
                p->save();
                p->setRenderHint(QPainter::Antialiasing, true);
                const QRectF r = QRectF(opt->rect).adjusted(0.5, 0.5, -0.5, -0.5);
                const double rad = r.height() / 2.0;
                p->setBrush(qcolor(pal[Token::Background], 0.72));
                p->setPen(QPen(qcolor(pal[Token::Border], 0.88), 1.0));
                p->drawRoundedRect(r, rad, rad);
                p->restore();
                return;
            }
            if (widget->property("cls_subtle_rule").toBool()) {
                p->fillRect(opt->rect, qcolor(pal[Token::Border]));
                return;
            }
            if (pe == PE_Frame && qobject_cast<const QPlainTextEdit*>(widget)) {
                p->save();
                p->setRenderHint(QPainter::Antialiasing, true);
                const QRectF r = QRectF(opt->rect).adjusted(0.5, 0.5, -0.5, -0.5);
                const bool focused = widget->hasFocus();
                p->setBrush(qcolor(pal[Token::Background]));
                p->setPen(QPen(qcolor(focused ? pal[Token::Accent] : pal[Token::Border]), 1.0));
                p->drawRoundedRect(r, 8.0, 8.0);
                p->restore();
                return;
            }
            if (pe == PE_Widget) return;
        }

        if (pe == PE_PanelLineEdit || pe == PE_FrameLineEdit) {
            if (pe == PE_FrameLineEdit) return;
            p->save();
            p->setRenderHint(QPainter::Antialiasing, true);
            const QRectF r = QRectF(opt->rect).adjusted(0.5, 0.5, -0.5, -0.5);
            const bool focused = (opt->state & State_HasFocus) || widget->hasFocus();
            p->setBrush(qcolor(pal[Token::Background]));
            p->setPen(QPen(qcolor(focused ? pal[Token::Accent] : pal[Token::Border]), 1.0));
            p->drawRoundedRect(r, 8.0, 8.0);
            p->restore();
            return;
        }
        if (pe == PE_FrameFocusRect) return;

        QProxyStyle::drawPrimitive(pe, opt, p, widget);
    }

    void drawControl(ControlElement ce, const QStyleOption* opt, QPainter* p,
                     const QWidget* widget) const override {
        if (!p || !widget) {
            QProxyStyle::drawControl(ce, opt, p, widget);
            return;
        }
        const auto& theme = current_theme();
        const auto& pal = theme.primary;
        const bool dual = theme.companion.has_value();

        if (ce == CE_PushButtonBevel) {
            const auto* btn = qstyleoption_cast<const QStyleOptionButton*>(opt);
            const bool enabled = (opt->state & State_Enabled) != 0;
            const bool hovered = enabled && (opt->state & State_MouseOver) != 0;
            const bool checked = (opt->state & State_On) != 0;
            const bool is_quiet = widget->property("cls_quiet").toBool();
            const bool is_nav = widget->property("cls_nav").toBool();
            const bool is_scene = widget->property("cls_scene_title").toBool();
            const bool is_current = widget->property("cls_current").toBool();
            const bool is_primary = widget->property("cls_primary").toBool() ||
                                    (widget->property("cls_tab_btn").toBool() && checked) ||
                                    (widget->property("cls_toggle_btn").toBool() && checked);
            const bool is_active_dir = widget->property("cls_active_dir").toBool();
            const bool is_search_hit = widget->property("cls_search_hit").toBool();
            const bool is_back_pill = widget->property("cls_back_pill").toBool();
            const bool is_action = widget->property("cls_action_btn").toBool();
            const bool is_pose = widget->property("cls_pose_btn").toBool();
            const bool pressed = enabled && (opt->state & State_Sunken) != 0;
            const double rad = is_back_pill
                ? std::max(10.0, opt->rect.height() / 2.0)
                : (widget->property("cls_return").toBool() || is_action) ? 13.0
                : (is_nav || is_pose) ? 9.0
                : 8.0;

            QBrush bg(Qt::NoBrush);
            QPen border(Qt::NoPen);
            if (is_current || is_primary) {
                if (!enabled && !is_current) {
                    bg = QBrush(qcolor(pal[Token::SurfaceHover]));
                    border = QPen(qcolor(pal[Token::Border]), 1.0);
                } else if (dual && (is_current || widget->property("cls_primary").toBool() || widget->property("cls_tab_btn").toBool())) {
                    const Token tok = hovered ? Token::AccentHover : Token::Accent;
                    bg = dual_linear_brush(opt->rect, pal[tok], (*theme.companion)[tok]);
                    border = QPen(qcolor(mix(pal[tok], (*theme.companion)[tok], 0.5)), 1.0);
                } else {
                    const Color fill = pressed
                        ? mix(pal[Token::Accent], pal[Token::Background], 0.14)
                        : hovered ? pal[Token::AccentHover] : pal[Token::Accent];
                    bg = QBrush(qcolor(fill));
                    border = QPen(qcolor(fill), 1.0);
                }
            } else if (is_back_pill) {
                const Color fill = pressed
                    ? pal[Token::SurfaceHover]
                    : hovered ? mix(pal[Token::Surface], pal[Token::Accent], 0.14) : pal[Token::Background];
                bg = QBrush(qcolor(fill, hovered ? 0.94 : 0.84));
                border = QPen(qcolor(hovered ? pal[Token::AccentHover] : pal[Token::Accent], hovered ? 1.0 : 0.82), 1.25);
            } else if (is_active_dir) {
                bg = QBrush(qcolor(pal[Token::Accent], hovered ? 0.24 : 0.14));
                border = QPen(qcolor(hovered ? pal[Token::AccentHover] : pal[Token::Accent]), 1.0);
            } else if (is_search_hit) {
                bg = QBrush(qcolor(hovered ? pal[Token::Surface] : pal[Token::SurfaceHover]));
                border = QPen(qcolor(pal[Token::Accent]), 1.0);
            } else if (is_quiet || is_nav || is_scene) {
                if (hovered) {
                    bg = QBrush(qcolor(pal[Token::SurfaceHover], is_scene ? 0.80 : 1.0));
                }
            } else {
                bg = QBrush(qcolor((!enabled || hovered) ? pal[Token::Surface] : pal[Token::SurfaceHover]));
                border = QPen(qcolor(hovered ? pal[Token::Accent] : pal[Token::Border]), 1.0);
            }

            if (bg.style() == Qt::NoBrush && border.style() == Qt::NoPen) return;
            p->save();
            p->setRenderHint(QPainter::Antialiasing, true);
            const QRectF r = QRectF(opt->rect).adjusted(0.5, 0.5, -0.5, -0.5);
            p->setBrush(bg);
            p->setPen(border);
            p->drawRoundedRect(r, rad, rad);
            p->restore();
            Q_UNUSED(btn);
            return;
        }

        if (ce == CE_PushButtonLabel) {
            if (widget->property("cls_panel_btn").toBool()) return;
            const auto* btn = qstyleoption_cast<const QStyleOptionButton*>(opt);
            if (!btn || btn->text.isEmpty()) return;
            p->save();
            p->setFont(widget->font());
            p->setPen(themed_fg_color(widget));
            p->drawText(opt->rect, Qt::AlignCenter | Qt::TextShowMnemonic, btn->text);
            p->restore();
            return;
        }

        if (ce == CE_ComboBoxLabel) {
            const auto* cb = qstyleoption_cast<const QStyleOptionComboBox*>(opt);
            if (!cb) return;
            const QRect text_rect = subControlRect(CC_ComboBox, cb, SC_ComboBoxEditField, widget);
            p->save();
            p->setFont(widget->font());
            p->setPen(qcolor((opt->state & State_Enabled) ? pal[Token::TextPrimary] : pal[Token::TextSecondary]));
            const QString elided = p->fontMetrics().elidedText(cb->currentText, Qt::ElideRight, std::max(0, text_rect.width()));
            p->drawText(text_rect, Qt::AlignLeft | Qt::AlignVCenter, elided);
            p->restore();
            return;
        }

        if (ce == CE_ProgressBarGroove && widget->property("cls_quota_bar").toBool()) {
            p->save();
            p->setRenderHint(QPainter::Antialiasing, true);
            const bool sec = widget->property("cls_secondary").toBool();
            p->setPen(Qt::NoPen);
            p->setBrush(qcolor(pal[sec ? Token::AccentSecondary : Token::Accent], 0.23));
            p->drawRoundedRect(QRectF(opt->rect), 4.0, 4.0);
            p->restore();
            return;
        }

        if (ce == CE_ProgressBarContents && widget->property("cls_quota_bar").toBool()) {
            const auto* pb = qstyleoption_cast<const QStyleOptionProgressBar*>(opt);
            if (!pb || pb->maximum <= pb->minimum || pb->progress <= pb->minimum) return;
            const double ratio = std::clamp(
                double(pb->progress - pb->minimum) / double(pb->maximum - pb->minimum), 0.0, 1.0);
            const double fill_w = std::max(0.0, opt->rect.width() * ratio);
            if (fill_w <= 0.5) return;
            p->save();
            p->setRenderHint(QPainter::Antialiasing, true);
            const bool sec = widget->property("cls_secondary").toBool();
            const QRectF r(opt->rect.left(), opt->rect.top(), fill_w, opt->rect.height());
            p->setPen(Qt::NoPen);
            if (dual) {
                p->setBrush(dual_linear_brush(QRectF(opt->rect), pal[Token::Accent], (*theme.companion)[Token::Accent]));
            } else {
                p->setBrush(qcolor(pal[sec ? Token::AccentSecondary : Token::Accent]));
            }
            p->drawRoundedRect(r, 4.0, 4.0);
            p->restore();
            return;
        }

        if (ce == CE_ProgressBarLabel && widget->property("cls_quota_bar").toBool()) return;

        QProxyStyle::drawControl(ce, opt, p, widget);
    }

    void drawComplexControl(ComplexControl cc, const QStyleOptionComplex* opt, QPainter* p,
                            const QWidget* widget) const override {
        if (!p || !widget) {
            QProxyStyle::drawComplexControl(cc, opt, p, widget);
            return;
        }
        const auto& theme = current_theme();
        const auto& pal = theme.primary;
        const bool dual = theme.companion.has_value();

        if (cc == CC_ComboBox) {
            const auto* cb = qstyleoption_cast<const QStyleOptionComboBox*>(opt);
            if (!cb) return;
            const bool enabled = (opt->state & State_Enabled) != 0;
            const bool hovered = enabled && (opt->state & State_MouseOver) != 0;
            p->save();
            p->setRenderHint(QPainter::Antialiasing, true);
            const QRectF r = QRectF(opt->rect).adjusted(0.5, 0.5, -0.5, -0.5);
            p->setBrush(qcolor((!enabled || hovered) ? pal[Token::Surface] : pal[Token::SurfaceHover]));
            p->setPen(QPen(qcolor(hovered ? pal[Token::Accent] : pal[Token::Border]), 1.0));
            p->drawRoundedRect(r, 8.0, 8.0);
            p->restore();
            return;
        }

        if (cc == CC_Slider) {
            const auto* sl = qstyleoption_cast<const QStyleOptionSlider*>(opt);
            if (!sl) return;
            const QRect groove = subControlRect(CC_Slider, sl, SC_SliderGroove, widget);
            const QRect handle = subControlRect(CC_Slider, sl, SC_SliderHandle, widget);
            const double cy = opt->rect.center().y() + 0.5;
            const QRectF track(groove.left(), cy - 2.5, groove.width(), 5.0);
            const double hx = handle.center().x() + 0.5;
            const QRectF filled(track.left(), track.top(), std::clamp(hx - track.left(), 0.0, track.width()), track.height());

            p->save();
            p->setRenderHint(QPainter::Antialiasing, true);
            p->setBrush(qcolor(pal[Token::Background]));
            p->setPen(QPen(qcolor(pal[Token::Border]), 1.0));
            p->drawRoundedRect(track, 2.5, 2.5);
            if (filled.width() > 0.5) {
                p->setPen(Qt::NoPen);
                if (dual) {
                    p->setBrush(dual_linear_brush(track, pal[Token::Accent], (*theme.companion)[Token::Accent]));
                } else {
                    p->setBrush(qcolor(pal[Token::Accent]));
                }
                p->drawRoundedRect(filled, 2.5, 2.5);
            }
            p->setBrush(qcolor(pal[Token::Accent]));
            p->setPen(QPen(qcolor(pal[Token::AccentSecondary]), 1.0));
            p->drawEllipse(QPointF(hx, cy), 6.5, 6.5);
            p->restore();
            return;
        }

        if (cc == CC_ScrollBar) {
            const auto* sb = qstyleoption_cast<const QStyleOptionSlider*>(opt);
            if (!sb) return;
            const QRect slider_rect = subControlRect(CC_ScrollBar, sb, SC_ScrollBarSlider, widget);
            if (!slider_rect.isValid() || slider_rect.isEmpty()) return;
            p->save();
            p->setRenderHint(QPainter::Antialiasing, true);
            p->setPen(Qt::NoPen);
            p->setBrush(qcolor(pal[Token::Border]));
            const QRectF r = (sb->orientation == Qt::Vertical)
                ? QRectF(slider_rect).adjusted(1.5, 1.0, -1.5, -1.0)
                : QRectF(slider_rect).adjusted(1.0, 1.5, -1.0, -1.5);
            p->drawRoundedRect(r, 3.5, 3.5);
            p->restore();
            return;
        }

        QProxyStyle::drawComplexControl(cc, opt, p, widget);
    }
};

PanelThemeStyle* shared_panel_style() {
    static auto* s = new PanelThemeStyle();
    return s;
}

class ElideLabel : public QLabel {
public:
    explicit ElideLabel(const QString& text, bool shrinkable, QWidget* parent = nullptr)
        : QLabel(text, parent), shrinkable_(shrinkable) {
        setAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        setSizePolicy(shrinkable ? QSizePolicy::Preferred : QSizePolicy::Minimum, QSizePolicy::Preferred);
    }

    QSize minimumSizeHint() const override {
        if (!shrinkable_ || wordWrap()) return QLabel::minimumSizeHint();
        const QSize base = QLabel::minimumSizeHint();
        return {std::min(base.width(), 16), base.height()};
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        if (property("cls_version_badge").toBool()) {
            const auto& pal = current_theme().primary;
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setBrush(qcolor(pal[Token::SurfaceHover], 0.85));
            painter.setPen(QPen(qcolor(pal[Token::Border], 0.75), 1.0));
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7.0, 7.0);
        } else if (property("cls_tag_pill").toBool()) {
            const auto& pal = current_theme().primary;
            painter.setRenderHint(QPainter::Antialiasing, true);
            painter.setBrush(qcolor(pal[Token::Accent], 0.14));
            painter.setPen(QPen(qcolor(pal[Token::Accent], 0.46), 1.0));
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 7.5, 7.5);
        }
        const QRect r = contentsRect();
        painter.setFont(font());
        painter.setPen(themed_fg_color(this));
        if (wordWrap()) {
            painter.drawText(r, static_cast<int>(alignment()) | Qt::TextWordWrap, text());
        } else if (shrinkable_) {
            const QString elided = painter.fontMetrics().elidedText(text(), Qt::ElideRight, std::max(0, r.width()));
            painter.drawText(r, static_cast<int>(alignment()), elided);
        } else {
            painter.drawText(r, static_cast<int>(alignment()), text());
        }
    }

private:
    bool shrinkable_{true};
};

class IconWidget : public QWidget {
public:
    IconWidget(std::string name, int size, QWidget* parent = nullptr)
        : QWidget(parent), name_(std::move(name)), size_(size) {
        setFixedSize(size_, size_);
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        setProperty("cls_icon", true);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        const double w = width();
        const double h = height();
        const double s = std::min(w, h) / 24.0;
        painter.translate((w - 24.0 * s) / 2.0, (h - 24.0 * s) / 2.0);
        painter.scale(s, s);

        QColor fg = themed_fg_color(this);
        if (!isEnabled()) fg.setAlphaF(0.45);
        QPen pen(fg, 1.65, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);

        QPainterPath path;
        const auto line = [&](double x1, double y1, double x2, double y2) {
            path.moveTo(x1, y1);
            path.lineTo(x2, y2);
        };
        const auto circle = [&](double cx, double cy, double r) {
            path.addEllipse(QPointF(cx, cy), r, r);
        };

        if (name_ == "home") {
            path.moveTo(3, 11);
            path.lineTo(12, 4);
            path.lineTo(21, 11);
            path.moveTo(6, 9);
            path.lineTo(6, 20);
            path.lineTo(18, 20);
            path.lineTo(18, 9);
            path.addRect(10, 14, 4, 6);
        } else if (name_ == "gallery") {
            circle(12, 7, 4);
            path.moveTo(4, 21);
            path.cubicTo(4, 11, 20, 11, 20, 21);
            path.closeSubpath();
        } else if (name_ == "chevron") {
            path.moveTo(5, 9);
            path.lineTo(12, 16);
            path.lineTo(19, 9);
        } else if (name_ == "chevron-left") {
            path.moveTo(15, 5.5);
            path.lineTo(8.5, 12);
            path.lineTo(15, 18.5);
        } else if (name_ == "chevron-right") {
            path.moveTo(9, 5.5);
            path.lineTo(15.5, 12);
            path.lineTo(9, 18.5);
        } else if (name_ == "calendar") {
            path.addRoundedRect(QRectF(3.5, 5.5, 17.0, 15.0), 2.5, 2.5);
            line(3.5, 10.5, 20.5, 10.5);
            line(8.0, 3.2, 8.0, 7.2);
            line(16.0, 3.2, 16.0, 7.2);
        } else if (name_ == "bolt") {
            path.moveTo(13.5, 2.5);
            path.lineTo(5.5, 13.0);
            path.lineTo(11.5, 13.0);
            path.lineTo(10.5, 21.5);
            path.lineTo(18.5, 11.0);
            path.lineTo(12.5, 11.0);
            path.closeSubpath();
            painter.setBrush(fg);
            painter.setPen(Qt::NoPen);
        } else if (name_ == "layers") {
            path.moveTo(12, 3.5);
            path.lineTo(20.5, 8.0);
            path.lineTo(12, 12.5);
            path.lineTo(3.5, 8.0);
            path.closeSubpath();
            path.moveTo(3.5, 12.5);
            path.lineTo(12, 17.0);
            path.lineTo(20.5, 12.5);
            path.moveTo(3.5, 16.5);
            path.lineTo(12, 21.0);
            path.lineTo(20.5, 16.5);
        } else if (name_ == "grid") {
            path.addRoundedRect(QRectF(4, 4, 6.5, 6.5), 1.5, 1.5);
            path.addRoundedRect(QRectF(13.5, 4, 6.5, 6.5), 1.5, 1.5);
            path.addRoundedRect(QRectF(4, 13.5, 6.5, 6.5), 1.5, 1.5);
            path.addRoundedRect(QRectF(13.5, 13.5, 6.5, 6.5), 1.5, 1.5);
        } else if (name_ == "sparkle") {
            path.moveTo(12, 2.5);
            path.quadTo(12, 12, 21.5, 12);
            path.quadTo(12, 12, 12, 21.5);
            path.quadTo(12, 12, 2.5, 12);
            path.quadTo(12, 12, 12, 2.5);
            path.closeSubpath();
            painter.setBrush(fg);
            painter.setPen(Qt::NoPen);
        } else if (name_ == "google") {
            // Crisp Google DeepMind / Gemini 4-point star emblem + secondary spark
            path.moveTo(11.0, 2.5);
            path.quadTo(11.0, 11.0, 19.5, 11.0);
            path.quadTo(11.0, 11.0, 11.0, 19.5);
            path.quadTo(11.0, 11.0, 2.5, 11.0);
            path.quadTo(11.0, 11.0, 11.0, 2.5);
            path.closeSubpath();
            QPainterPath sub;
            sub.moveTo(18.5, 14.5);
            sub.quadTo(18.5, 18.0, 22.0, 18.0);
            sub.quadTo(18.5, 18.0, 18.5, 21.5);
            sub.quadTo(18.5, 18.0, 15.0, 18.0);
            sub.quadTo(18.5, 18.0, 18.5, 14.5);
            sub.closeSubpath();
            path.addPath(sub);
            painter.setBrush(fg);
            painter.setPen(Qt::NoPen);
        } else if (name_ == "openai") {
            // Iconic 6-petal interlocking OpenAI blossom with clear hexagonal center
            pen.setWidthF(1.55);
            painter.setPen(pen);
            for (int i = 0; i < 6; ++i) {
                const double a = i * pi / 3.0 - pi / 2.0;
                const double cx = 12.0 + 4.4 * std::cos(a);
                const double cy = 12.0 + 4.4 * std::sin(a);
                QPainterPath loop;
                loop.addRoundedRect(QRectF(-2.9, -5.2, 5.8, 10.4), 2.9, 2.9);
                QTransform tf;
                tf.translate(cx, cy);
                tf.rotate(a * 180.0 / pi + 32.0);
                path.addPath(tf.map(loop));
            }
        } else if (name_ == "anthropic") {
            // Iconic Anthropic geometric "A\" mark
            pen.setWidthF(2.15);
            painter.setPen(pen);
            path.moveTo(4.0, 19.0);
            path.lineTo(9.3, 5.0);
            path.lineTo(14.6, 19.0);
            line(6.3, 14.2, 12.3, 14.2);
            line(14.2, 5.0, 19.8, 19.0);
        } else if (name_ == "deepseek") {
            // Clean DeepSeek-inspired whale/fin silhouette
            pen.setWidthF(1.85);
            painter.setPen(pen);
            path.moveTo(3.5, 13.5);
            path.cubicTo(4.5, 7.5, 11.5, 6.2, 15.8, 9.8);
            path.cubicTo(17.8, 8.2, 19.8, 7.8, 21.0, 8.4);
            path.cubicTo(20.0, 10.6, 19.6, 12.0, 20.6, 14.0);
            path.cubicTo(18.0, 14.4, 16.5, 14.0, 15.0, 13.6);
            path.cubicTo(12.2, 17.8, 5.8, 18.0, 3.5, 13.5);
            path.addEllipse(QPointF(8.6, 11.6), 0.7, 0.7);
        } else if (name_ == "model") {
            path.moveTo(12, 2);
            for (auto [x, y] : {std::pair{21.0, 7.0}, {21.0, 17.0}, {12.0, 22.0}, {3.0, 17.0}, {3.0, 7.0}}) {
                path.lineTo(x, y);
            }
            path.closeSubpath();
            path.moveTo(3, 7);
            path.lineTo(12, 12);
            path.lineTo(21, 7);
            line(12, 12, 12, 22);
        } else if (name_ == "activity") {
            path.moveTo(2, 12);
            path.lineTo(7, 12);
            path.lineTo(10, 4);
            path.lineTo(14, 20);
            path.lineTo(17, 12);
            path.lineTo(22, 12);
        } else if (name_ == "code") {
            path.moveTo(9, 5);
            path.lineTo(2, 12);
            path.lineTo(9, 19);
            path.moveTo(15, 5);
            path.lineTo(22, 12);
            path.lineTo(15, 19);
        } else if (name_ == "plug") {
            path.moveTo(7, 9);
            path.lineTo(17, 9);
            path.lineTo(17, 13);
            path.cubicTo(17, 19, 7, 19, 7, 13);
            path.closeSubpath();
            line(9, 4, 9, 9);
            line(15, 4, 15, 9);
            line(12, 18, 12, 21);
        } else if (name_ == "palette") {
            circle(12, 12, 8);
            circle(9, 8, 1);
            circle(15, 8, 1);
            circle(8, 14, 1);
            circle(14, 15, 1);
        } else if (name_ == "settings") {
            line(4, 7, 8, 7);
            line(12, 7, 20, 7);
            circle(10, 7, 2);
            line(4, 17, 13, 17);
            line(17, 17, 20, 17);
            circle(15, 17, 2);
        } else if (name_ == "close") {
            line(6, 6, 18, 18);
            line(18, 6, 6, 18);
        } else if (name_ == "down") {
            line(12, 5, 12, 19);
            line(7, 14, 12, 19);
            line(12, 19, 17, 14);
        } else if (name_ == "play") {
            path.moveTo(8, 5);
            path.lineTo(19, 12);
            path.lineTo(8, 19);
            path.closeSubpath();
        } else if (name_ == "codex") {
            path.addRoundedRect(QRectF(3, 4, 18, 16), 4, 4);
            path.moveTo(7, 9);
            path.lineTo(10, 12);
            path.lineTo(7, 15);
            line(13, 15, 17, 15);
        } else if (name_ == "orbit") {
            circle(12, 12, 2);
            QPainterPath ring;
            ring.addEllipse(QPointF(0, 0), 10, 10);
            QTransform t1;
            t1.translate(12, 12);
            t1.rotate(-0.65 * 180.0 / pi);
            t1.scale(1.0, 0.43);
            path.addPath(t1.map(ring));
            QTransform t2;
            t2.translate(12, 12);
            t2.rotate(0.75 * 180.0 / pi);
            t2.scale(1.0, 0.43);
            path.addPath(t2.map(ring));
        } else if (name_ == "reload") {
            const QRectF arc_rect(5, 5, 14, 14);
            const double start_deg = 0.6 * 180.0 / pi;
            const double sweep_deg = -5.3 * 180.0 / pi;
            path.arcMoveTo(arc_rect, start_deg);
            path.arcTo(arc_rect, start_deg, sweep_deg);
            line(18, 4, 18, 10);
            line(18, 10, 12, 10);
        } else if (name_ == "download") {
            line(12, 4, 12, 15);
            path.moveTo(7.5, 10.5);
            path.lineTo(12, 15.2);
            path.lineTo(16.5, 10.5);
            path.moveTo(5, 19.5);
            path.lineTo(19, 19.5);
        } else if (name_ == "folder") {
            path.moveTo(3, 7);
            path.lineTo(3, 18);
            path.quadTo(3, 19.5, 4.5, 19.5);
            path.lineTo(19.5, 19.5);
            path.quadTo(21, 19.5, 21, 18);
            path.lineTo(21, 9.5);
            path.quadTo(21, 8, 19.5, 8);
            path.lineTo(11.5, 8);
            path.lineTo(9.5, 5.5);
            path.lineTo(4.5, 5.5);
            path.quadTo(3, 5.5, 3, 7);
            path.closeSubpath();
        } else if (name_ == "bug") {
            path.addRoundedRect(QRectF(7.5, 8.5, 9, 11), 4.5, 4.5);
            line(9.5, 6.2, 8.2, 4.5);
            line(14.5, 6.2, 15.8, 4.5);
            path.moveTo(9.3, 8.6);
            path.quadTo(12, 5.6, 14.7, 8.6);
            line(4.5, 12.0, 7.5, 12.0);
            line(16.5, 12.0, 19.5, 12.0);
            line(4.0, 16.0, 7.7, 15.2);
            line(20.0, 16.0, 16.3, 15.2);
            line(5.2, 19.5, 8.2, 17.8);
            line(18.8, 19.5, 15.8, 17.8);
        } else {
            circle(12, 12, 5);
        }
        painter.drawPath(path);
    }

private:
    std::string name_;
    int size_{18};
};

} // namespace

const ThemeSnapshot& current_theme() { return mutable_theme(); }

void set_current_theme(const Palette& palette, const std::optional<Palette>& companion) {
    mutable_theme().primary = palette;
    mutable_theme().companion = companion;
}

ToggleSwitch::ToggleSwitch(QWidget* parent) : QAbstractButton(parent) {
    setCheckable(true);
    setCursor(Qt::PointingHandCursor);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setFixedSize(38, 20);
}

QSize ToggleSwitch::sizeHint() const { return {38, 20}; }
QSize ToggleSwitch::minimumSizeHint() const { return {38, 20}; }

void ToggleSwitch::checkStateSet() {
    QAbstractButton::checkStateSet();
    update();
}

void ToggleSwitch::nextCheckState() {
    QAbstractButton::nextCheckState();
    update();
}

void ToggleSwitch::paintEvent(QPaintEvent*) {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    const auto& theme = current_theme();
    const auto& p = theme.primary;
    const bool checked = isChecked();
    const bool enabled = isEnabled();

    const QRectF track(0.75, 0.75, width() - 1.5, height() - 1.5);
    const double radius = track.height() / 2.0;

    if (checked) {
        if (theme.companion) {
            const auto& p2 = *theme.companion;
            QLinearGradient grad(track.left(), 0, track.right(), 0);
            grad.setColorAt(0.0, qcolor(p[Token::Accent], enabled ? 1.0 : 0.45));
            grad.setColorAt(0.5, qcolor(mix(p[Token::Accent], p2[Token::Accent], 0.5), enabled ? 1.0 : 0.45));
            grad.setColorAt(1.0, qcolor(p2[Token::Accent], enabled ? 1.0 : 0.45));
            painter.setBrush(grad);
            painter.setPen(QPen(qcolor(mix(p[Token::Accent], p2[Token::Accent], 0.5), enabled ? 1.0 : 0.45), 1.0));
        } else {
            painter.setBrush(qcolor(p[Token::Accent], enabled ? 1.0 : 0.45));
            painter.setPen(QPen(qcolor(p[Token::Accent], enabled ? 1.0 : 0.45), 1.0));
        }
    } else {
        painter.setBrush(qcolor(p[Token::Background], enabled ? 1.0 : 0.5));
        painter.setPen(QPen(qcolor(p[Token::Border], enabled ? 1.0 : 0.5), 1.0));
    }
    painter.drawRoundedRect(track, radius, radius);

    const double knob_d = height() - 6.0;
    const double knob_x = checked ? (width() - knob_d - 3.0) : 3.0;
    const QRectF knob(knob_x, 3.0, knob_d, knob_d);
    painter.setPen(Qt::NoPen);
    painter.setBrush(qcolor(checked ? p[Token::TextOnAccent] : p[Token::TextPrimary], enabled ? 1.0 : 0.5));
    painter.drawEllipse(knob);
}

ValueSlider::ValueSlider(double minimum, double maximum, double step, int decimals, QWidget* parent)
    : QWidget(parent),
      min_(minimum),
      max_(maximum),
      step_(step > 0.0 ? step : 1.0),
      decimals_(std::max(0, decimals)) {
    steps_ = std::max(1, static_cast<int>(std::lround((max_ - min_) / step_)));
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(8);
    slider_ = new QSlider(Qt::Horizontal, this);
    slider_->setRange(0, steps_);
    slider_->setSingleStep(1);
    slider_->setPageStep(std::max(1, steps_ / 10));
    slider_->setMinimumWidth(130);
    readout_ = new ElideLabel(QString(), false, this);
    readout_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    readout_->setMinimumWidth(38);
    panel::style(readout_, "muted");
    row->addWidget(slider_, 1);
    row->addWidget(readout_, 0);
    setMinimumWidth(175);
    update_readout(min_);

    QObject::connect(slider_, &QSlider::valueChanged, this, [this](int pos) {
        const double v = std::clamp(min_ + pos * step_, min_, max_);
        update_readout(v);
        if (callback_) callback_(v);
    });
}

double ValueSlider::value() const {
    return std::clamp(min_ + slider_->value() * step_, min_, max_);
}

void ValueSlider::setValue(double v) {
    const double clamped = std::clamp(v, min_, max_);
    const int pos = std::clamp(static_cast<int>(std::lround((clamped - min_) / step_)), 0, steps_);
    {
        QSignalBlocker blocker(slider_);
        slider_->setValue(pos);
    }
    update_readout(std::clamp(min_ + pos * step_, min_, max_));
}

void ValueSlider::onValueChanged(std::function<void(double)> callback) {
    callback_ = std::move(callback);
}

void ValueSlider::update_readout(double v) {
    std::ostringstream ss;
    ss.imbue(std::locale::classic());
    ss << std::fixed << std::setprecision(decimals_) << v;
    readout_->setText(QString::fromStdString(ss.str()));
}

CanvasWidget::CanvasWidget(QWidget* parent) : QWidget(parent) {
    setAttribute(Qt::WA_StyledBackground, false);
}

void CanvasWidget::paintEvent(QPaintEvent*) {
    if (!on_paint) return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    on_paint(painter, this);
}

void CanvasWidget::mousePressEvent(QMouseEvent* event) {
    if (on_press) {
        on_press(event, this);
        if (event->isAccepted()) return;
    }
    QWidget::mousePressEvent(event);
}

void CanvasWidget::mouseMoveEvent(QMouseEvent* event) {
    if (on_move) {
        on_move(event, this);
        if (event->isAccepted()) return;
    }
    QWidget::mouseMoveEvent(event);
}

void CanvasWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (on_release) {
        on_release(event, this);
        if (event->isAccepted()) return;
    }
    QWidget::mouseReleaseEvent(event);
}

void CanvasWidget::enterEvent(QEnterEvent* event) {
    if (on_hover) on_hover(true);
    QWidget::enterEvent(event);
}

void CanvasWidget::leaveEvent(QEvent* event) {
    if (on_hover) on_hover(false);
    QWidget::leaveEvent(event);
}

PanelButton::PanelButton(QWidget* parent) : QPushButton(parent) {
    setCursor(Qt::PointingHandCursor);
    setAutoDefault(false);
    setDefault(false);
}

void PanelButton::set_row_layout(QHBoxLayout* row) {
    row_ = row;
    update_panel_button_margins(this);
}

QSize PanelButton::sizeHint() const {
    if (!row_) return QPushButton::sizeHint();
    const QSize hint = row_->sizeHint();
    return {std::max(hint.width() + 2, 24), std::max(hint.height() + 2, 26)};
}

QSize PanelButton::minimumSizeHint() const {
    if (!row_) return QPushButton::minimumSizeHint();
    const QSize hint = row_->minimumSize();
    return {std::max(hint.width() + 2, 24), std::max(hint.height() + 2, 26)};
}

void PanelButton::changeEvent(QEvent* event) {
    QPushButton::changeEvent(event);
    if (event->type() == QEvent::EnabledChange || event->type() == QEvent::StyleChange ||
        event->type() == QEvent::PaletteChange) {
        for (auto* child : findChildren<QWidget*>()) child->update();
    }
}

void PanelButton::set_children_hovered(bool hovered) {
    if (!property("cls_quiet").toBool()) return;
    for (auto* child : findChildren<QWidget*>()) {
        if (qobject_cast<QLabel*>(child) || child->property("cls_icon").toBool()) {
            child->setProperty("cls_parent_hover", hovered);
            child->update();
        }
    }
}

void PanelButton::enterEvent(QEnterEvent* event) {
    QPushButton::enterEvent(event);
    set_children_hovered(true);
}

void PanelButton::leaveEvent(QEvent* event) {
    QPushButton::leaveEvent(event);
    set_children_hovered(false);
}

PanelPopup::PanelPopup(QWidget* parent) : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint) {
    setAttribute(Qt::WA_TranslucentBackground, true);
    setFrameShape(QFrame::NoFrame);
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    body_ = new QFrame(this);
    body_->setFrameShape(QFrame::NoFrame);
    body_->setAttribute(Qt::WA_StyledBackground, true);
    panel::style(body_, "aigirl-popup");
    outer->addWidget(body_);
}

void PanelPopup::popup_below(QWidget* anchor) {
    if (!anchor) return;
    const auto& theme = current_theme();
    setStyleSheet(panel::stylesheet(theme.primary, theme.companion));
    repolish_tree(this);
    adjustSize();
    QPoint pos = anchor->mapToGlobal(QPoint(0, anchor->height() + 4));
    if (QScreen* screen = QGuiApplication::screenAt(pos)) {
        const QRect avail = screen->availableGeometry();
        if (pos.x() + width() > avail.right()) pos.setX(std::max(avail.left(), avail.right() - width()));
        if (pos.y() + height() > avail.bottom()) {
            const int above = anchor->mapToGlobal(QPoint(0, 0)).y() - height() - 4;
            if (above >= avail.top()) pos.setY(above);
        }
    }
    move(pos);
    show();
    raise();
}

FlowLayout::FlowLayout(QWidget* parent, int margin, int h_spacing, int v_spacing)
    : QLayout(parent), h_space_(h_spacing), v_space_(v_spacing) {
    setContentsMargins(margin, margin, margin, margin);
}

FlowLayout::~FlowLayout() {
    while (QLayoutItem* item = takeAt(0)) {
        delete item;
    }
}

void FlowLayout::addItem(QLayoutItem* item) {
    items_.push_back(item);
}

int FlowLayout::count() const {
    return static_cast<int>(items_.size());
}

QLayoutItem* FlowLayout::itemAt(int index) const {
    if (index < 0 || static_cast<size_t>(index) >= items_.size()) return nullptr;
    return items_[static_cast<size_t>(index)];
}

QLayoutItem* FlowLayout::takeAt(int index) {
    if (index < 0 || static_cast<size_t>(index) >= items_.size()) return nullptr;
    QLayoutItem* item = items_[static_cast<size_t>(index)];
    items_.erase(items_.begin() + index);
    return item;
}

Qt::Orientations FlowLayout::expandingDirections() const {
    return {};
}

bool FlowLayout::hasHeightForWidth() const {
    return true;
}

int FlowLayout::heightForWidth(int width) const {
    return do_layout(QRect(0, 0, width, 0), true);
}

void FlowLayout::setGeometry(const QRect& rect) {
    QLayout::setGeometry(rect);
    do_layout(rect, false);
}

QSize FlowLayout::sizeHint() const {
    return minimumSize();
}

QSize FlowLayout::minimumSize() const {
    QSize size;
    for (const QLayoutItem* item : items_) {
        size = size.expandedTo(item->minimumSize());
    }
    const QMargins m = contentsMargins();
    size += QSize(m.left() + m.right(), m.top() + m.bottom());
    return size;
}

int FlowLayout::do_layout(const QRect& rect, bool test_only) const {
    const QMargins m = contentsMargins();
    const QRect effective = rect.adjusted(m.left(), m.top(), -m.right(), -m.bottom());
    int x = effective.x();
    int y = effective.y();
    int line_height = 0;

    for (QLayoutItem* item : items_) {
        const QSize hint = item->sizeHint();
        int next_x = x + hint.width() + h_space_;
        if (next_x - h_space_ > effective.right() + 1 && line_height > 0) {
            x = effective.x();
            y += line_height + v_space_;
            next_x = x + hint.width() + h_space_;
            line_height = 0;
        }
        if (!test_only) {
            item->setGeometry(QRect(QPoint(x, y), hint));
        }
        x = next_x;
        line_height = std::max(line_height, hint.height());
    }
    return y + line_height - rect.y() + m.bottom();
}

void repolish_tree(QWidget* widget) {
    if (!widget) return;
    if (QStyle* s = widget->style()) {
        s->unpolish(widget);
        s->polish(widget);
    }
    widget->update();
    for (auto* child : widget->findChildren<QWidget*>()) {
        if (QStyle* cs = child->style()) {
            cs->unpolish(child);
            cs->polish(child);
        }
        child->update();
    }
}

void apply_theme_style(QWidget* root) {
    if (!root) return;
    PanelThemeStyle* theme_style = shared_panel_style();
    const auto apply_one = [&](auto&& self, QWidget* w) -> void {
        if (!w) return;
        if (w != root) {
            if (dynamic_cast<PanelPopup*>(w)) return;
            if (QByteArray(w->metaObject()->className()) == "QComboBoxPrivateContainer") return;
            if (w->isWindow()) return;
        }
        w->setStyle(theme_style);
        for (QObject* child : w->children()) {
            if (auto* cw = qobject_cast<QWidget*>(child)) {
                self(self, cw);
            }
        }
    };
    apply_one(apply_one, root);
    sync_theme_inputs(root, true);
}

void sync_theme_inputs(QWidget* root, bool update_tooltip) {
    const auto& pal = current_theme().primary;
    const QColor bg = qcolor(pal[Token::Background]);
    const QColor surface = qcolor(pal[Token::Surface]);
    const QColor text = qcolor(pal[Token::TextPrimary]);
    const QColor muted = qcolor(pal[Token::TextSecondary]);
    const QColor accent = qcolor(pal[Token::Accent]);
    const QColor on_accent = qcolor(pal[Token::TextOnAccent]);

    if (root) {
        const auto apply_pal = [&](QWidget* w, bool transparent_base) {
            QPalette wp = w->palette();
            wp.setColor(QPalette::Base, transparent_base ? Qt::transparent : bg);
            wp.setColor(QPalette::Window, transparent_base ? Qt::transparent : bg);
            wp.setColor(QPalette::Text, text);
            wp.setColor(QPalette::WindowText, text);
            wp.setColor(QPalette::PlaceholderText, muted);
            wp.setColor(QPalette::Highlight, accent);
            wp.setColor(QPalette::HighlightedText, on_accent);
            w->setPalette(wp);
        };
        for (auto* le : root->findChildren<QLineEdit*>()) {
            if (le->window() != root) continue;
            apply_pal(le, true);
        }
        for (auto* pt : root->findChildren<QPlainTextEdit*>()) {
            if (pt->window() != root) continue;
            apply_pal(pt, true);
            if (QWidget* vp = pt->viewport()) apply_pal(vp, true);
        }
    }
    if (update_tooltip) {
        QPalette tp = QToolTip::palette();
        tp.setColor(QPalette::ToolTipBase, surface);
        tp.setColor(QPalette::ToolTipText, text);
        tp.setColor(QPalette::Window, surface);
        tp.setColor(QPalette::WindowText, text);
        QToolTip::setPalette(tp);
    }
}

void style(QWidget* widget, const char* name, bool enabled) {
    if (!widget || !name || !*name) return;
    const std::string prop = normalize_class_prop(name);
    const QVariant prev = widget->property(prop.c_str());
    const bool was = prev.isValid() && prev.toBool();
    if (was == enabled && prev.isValid()) return;
    widget->setProperty(prop.c_str(), enabled);
    if (auto* btn = dynamic_cast<PanelButton*>(widget)) {
        update_panel_button_margins(btn);
    }
    repolish_tree(widget);
}

QFrame* box(Qt::Orientation orientation, int spacing) {
    auto* frame = new QFrame();
    frame->setFrameShape(QFrame::NoFrame);
    frame->setAttribute(Qt::WA_StyledBackground, true);
    QBoxLayout* layout = (orientation == Qt::Horizontal)
        ? static_cast<QBoxLayout*>(new QHBoxLayout(frame))
        : static_cast<QBoxLayout*>(new QVBoxLayout(frame));
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(spacing);
    return frame;
}

void set_orientation(QWidget* box_widget, Qt::Orientation orientation) {
    if (!box_widget) return;
    if (auto* layout = dynamic_cast<QBoxLayout*>(box_widget->layout())) {
        layout->setDirection(orientation == Qt::Horizontal ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
    }
}

QLabel* label(const char* text, const char* cls, bool shrinkable) {
    auto* widget = new ElideLabel(QString::fromUtf8(text ? text : ""), shrinkable);
    if (cls) style(widget, cls);
    return widget;
}

QFrame* card(int spacing) {
    auto* widget = box(Qt::Vertical, spacing);
    if (auto* l = widget->layout()) l->setContentsMargins(14, 14, 14, 14);
    style(widget, "card");
    return widget;
}

QWidget* icon(const char* name, int size) {
    return new IconWidget(name ? name : "", size);
}

QFrame* separator(Qt::Orientation orientation) {
    auto* line = new QFrame();
    line->setFrameShape(QFrame::NoFrame);
    line->setAttribute(Qt::WA_StyledBackground, true);
    style(line, "subtle-rule");
    if (orientation == Qt::Horizontal) {
        line->setFixedHeight(1);
        line->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    } else {
        line->setFixedWidth(1);
        line->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    }
    return line;
}

PanelButton* button(const char* text, const char* symbol, const char* cls) {
    auto* widget = new PanelButton();
    widget->setProperty("cls_panel_btn", true);
    auto* row = new QHBoxLayout(widget);
    row->setSpacing(8);
    widget->set_row_layout(row);
    if (cls) style(widget, cls);
    const bool is_nav = cls && std::string_view(cls) == "nav";
    if (symbol) {
        auto* ic = icon(symbol, is_nav ? 21 : 18);
        ic->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        row->addWidget(ic, 0, Qt::AlignVCenter);
    }
    if (text) {
        widget->setAccessibleName(QString::fromUtf8(text));
        auto* lbl = label(text, nullptr, false);
        lbl->setAttribute(Qt::WA_TransparentForMouseEvents, true);
        row->addWidget(lbl, 1, Qt::AlignVCenter);
    }
    return widget;
}

QScrollArea* scroll(QWidget* child) {
    auto* scroller = new QScrollArea();
    scroller->setFrameShape(QFrame::NoFrame);
    scroller->setWidgetResizable(true);
    scroller->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroller->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    scroller->setWidget(child);
    scroller->viewport()->setAutoFillBackground(false);
    if (child) child->setAutoFillBackground(false);
    return scroller;
}

QWidget* setting(QWidget* parent, const char* title, QWidget* control, const char* description) {
    auto* row = box(Qt::Horizontal, 15);
    style(row, "setting");
    auto* text = box(Qt::Vertical, 3);
    auto* caption = label(title);
    caption->setBuddy(control);
    if (title) control->setAccessibleName(QString::fromUtf8(title));
    add(text, caption);
    if (description) {
        auto* desc = label(description, "muted");
        desc->setWordWrap(true);
        add(text, desc);
    }
    add(row, text, true, Qt::AlignVCenter);
    add(row, control, false, Qt::AlignVCenter);
    add(parent, row);
    return control;
}

void add(QWidget* parent, QWidget* child, bool expand, Qt::Alignment alignment) {
    if (!parent || !child) return;
    if (auto* btn = dynamic_cast<PanelButton*>(parent); btn && btn->row_layout()) {
        btn->row_layout()->addWidget(child, expand ? 1 : 0, alignment);
        return;
    }
    if (auto* layout = dynamic_cast<QBoxLayout*>(parent->layout())) {
        layout->addWidget(child, expand ? 1 : 0, alignment);
        return;
    }
    if (auto* layout = parent->layout()) {
        layout->addWidget(child);
    }
}

void set(QLabel* lbl, const std::string& value) {
    if (!lbl) return;
    const QString next = QString::fromUtf8(value.c_str(), static_cast<int>(value.size()));
    if (lbl->text() != next) lbl->setText(next);
}

class PanelComboBox : public QComboBox {
public:
    explicit PanelComboBox(QWidget* parent = nullptr) : QComboBox(parent) {
        auto* list = new QListView(this);
        list->setFrameShape(QFrame::NoFrame);
        list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        list->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        list->setAutoFillBackground(false);
        if (QWidget* vp = list->viewport()) {
            vp->setAutoFillBackground(false);
            QPalette vpal = vp->palette();
            vpal.setColor(QPalette::Base, Qt::transparent);
            vpal.setColor(QPalette::Window, Qt::transparent);
            vp->setPalette(vpal);
        }
        setView(list);
        setMaxVisibleItems(12);
        configure_popup_container();
    }

    void showPopup() override {
        configure_popup_container();
        if (QWidget* popup = view() ? view()->window() : nullptr; popup && popup != this) {
            const auto& theme = current_theme();
            popup->setStyleSheet(panel::stylesheet(theme.primary, theme.companion));
        }
        QComboBox::showPopup();
        configure_popup_container();
        if (QWidget* popup = view() ? view()->window() : nullptr; popup && popup != this) {
            // Re-enforce zero margins & hidden Fusion scrollers after Qt lays out the popup.
            popup->setContentsMargins(0, 0, 0, 0);
            if (QLayout* layout = popup->layout()) {
                layout->setContentsMargins(0, 0, 0, 0);
                layout->setSpacing(0);
            }
            for (QObject* child : popup->children()) {
                auto* w = qobject_cast<QWidget*>(child);
                if (w && w != view() && QByteArray(w->metaObject()->className()).contains("Scroller")) {
                    w->hide();
                    w->setFixedHeight(0);
                }
            }
            popup->updateGeometry();
        }
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        QComboBox::paintEvent(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QColor fg = themed_fg_color(this);
        if (!isEnabled()) fg.setAlphaF(0.45);
        QPen pen(fg, 1.55, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        const double cx = width() - 13.5;
        const double cy = height() * 0.5;
        QPainterPath chevron;
        chevron.moveTo(cx - 3.6, cy - 1.7);
        chevron.lineTo(cx, cy + 2.1);
        chevron.lineTo(cx + 3.6, cy - 1.7);
        painter.drawPath(chevron);
    }

private:
    void configure_popup_container() {
        QWidget* popup = view() ? view()->window() : nullptr;
        if (!popup || popup == this) return;
        const Qt::WindowFlags desired = Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint;
        if ((popup->windowFlags() & desired) != desired) {
            popup->setWindowFlags((popup->windowFlags() | desired));
        }
        popup->setAttribute(Qt::WA_TranslucentBackground, true);
        popup->setAttribute(Qt::WA_NoSystemBackground, true);
        popup->setAutoFillBackground(false);
        QPalette pal = popup->palette();
        pal.setColor(QPalette::Window, Qt::transparent);
        pal.setColor(QPalette::Base, Qt::transparent);
        popup->setPalette(pal);
        if (auto* frame = qobject_cast<QFrame*>(popup)) {
            frame->setFrameShape(QFrame::NoFrame);
            frame->setLineWidth(0);
            frame->setMidLineWidth(0);
        }
        popup->setContentsMargins(0, 0, 0, 0);
        if (QLayout* layout = popup->layout()) {
            layout->setContentsMargins(0, 0, 0, 0);
            layout->setSpacing(0);
        }
    }
};

QComboBox* combo(std::initializer_list<std::pair<const char*, const char*>> items) {
    auto* out = new PanelComboBox();
    out->setMinimumWidth(120);
    out->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    out->setMinimumContentsLength(10);
    for (auto [id, title] : items) {
        combo_append(out, id ? id : "", title ? title : "");
    }
    if (out->count() > 0) out->setCurrentIndex(0);
    return out;
}

void combo_clear(QComboBox* box) {
    if (!box) return;
    QSignalBlocker blocker(box);
    box->clear();
}

void combo_append(QComboBox* box, const std::string& id, const std::string& text) {
    if (!box) return;
    QSignalBlocker blocker(box);
    box->addItem(QString::fromUtf8(text.c_str(), static_cast<int>(text.size())),
                 QString::fromUtf8(id.c_str(), static_cast<int>(id.size())));
}

bool combo_set_id(QComboBox* box, const std::string& id) {
    if (!box) return false;
    const QString target = QString::fromUtf8(id.c_str(), static_cast<int>(id.size()));
    const int idx = box->findData(target);
    if (idx < 0) return false;
    if (box->currentIndex() != idx) {
        box->setCurrentIndex(idx);
    }
    return true;
}

std::string combo_id(const QComboBox* box) {
    if (!box || box->currentIndex() < 0) return {};
    return box->currentData().toString().toStdString();
}

void click(QAbstractButton* btn, std::function<void()> callback) {
    if (!btn) return;
    QObject::connect(btn, &QAbstractButton::clicked, btn, [cb = std::move(callback)]() { cb(); });
}

void toggle(QAbstractButton* control, std::function<void(bool)> callback) {
    if (!control) return;
    QObject::connect(control, &QAbstractButton::toggled, control, [cb = std::move(callback)](bool on) { cb(on); });
}

void change(QComboBox* box, std::function<void(std::string)> callback) {
    if (!box) return;
    QObject::connect(box, &QComboBox::currentIndexChanged, box, [box, cb = std::move(callback)](int idx) {
        if (idx >= 0) cb(box->itemData(idx).toString().toStdString());
    });
}

void slide(ValueSlider* s, std::function<void(double)> callback) {
    if (!s) return;
    s->onValueChanged(std::move(callback));
}

void enter(QLineEdit* entry, std::function<void(std::string)> callback) {
    if (!entry) return;
    QObject::connect(entry, &QLineEdit::returnPressed, entry, [entry, cb = std::move(callback)]() {
        cb(entry->text().toStdString());
    });
}

ValueSlider* slider(double minimum, double maximum, double step, int decimals) {
    return new ValueSlider(minimum, maximum, step, decimals);
}

QString stylesheet(const Palette& palette, const std::optional<Palette>& companion) {
    set_current_theme(palette, companion);
    const auto hex = [&](Token t) { return color_hex(palette[t]); };
    const auto ahex = [&](Token t, double a) { return rgba_css(palette[t], a); };

    const std::string c_bg = hex(Token::Background);
    const std::string c_sidebar = hex(Token::Sidebar);
    const std::string c_surface = hex(Token::Surface);
    const std::string c_surface_hover = hex(Token::SurfaceHover);
    const std::string c_accent = hex(Token::Accent);
    const std::string c_accent_hover = hex(Token::AccentHover);
    const std::string c_accent_sec = hex(Token::AccentSecondary);
    const std::string c_text = hex(Token::TextPrimary);
    const std::string c_muted = hex(Token::TextSecondary);
    const std::string c_on_accent = hex(Token::TextOnAccent);
    const std::string c_border = hex(Token::Border);
    const std::string c_grad_start = hex(Token::GradientStart);
    const std::string c_grad_end = hex(Token::GradientEnd);
    const std::string c_pos = color_hex(success_color);
    const std::string c_caut = color_hex(warning_color);
    const std::string c_neg = color_hex(error_color);

    std::ostringstream css;
    css << R"QSS(
QWidget {
    color: )QSS" << c_text << R"QSS(;
    font-family: "Inter", "Adwaita Sans", "Noto Sans", "Segoe UI", sans-serif;
    font-size: 13px;
}
QToolTip {
    background-color: )QSS" << c_surface << R"QSS(;
    color: )QSS" << c_text << R"QSS(;
    border: 1px solid )QSS" << c_border << R"QSS(;
    border-radius: 6px;
    padding: 5px 8px;
}
QFrame[cls_aigirl_panel="true"] {
    background: qlineargradient(x1:0.15, y1:0, x2:0.85, y2:1, stop:0 )QSS" << c_grad_start
        << ", stop:0.52 " << c_bg << ", stop:1 " << c_grad_end << R"QSS();
    border: 1px solid )QSS" << c_border << R"QSS(;
    border-radius: 14px;
}
QFrame[cls_aigirl_popup="true"] {
    background-color: )QSS" << c_surface << R"QSS(;
    border: 1px solid )QSS" << c_border << R"QSS(;
    border-radius: 12px;
}
QFrame[cls_topbar="true"] {
    background: transparent;
    border: none;
    border-bottom: 1px solid )QSS" << c_border << R"QSS(;
}
QFrame[cls_rail="true"] {
    background-color: )QSS" << ahex(Token::Sidebar, 0.70) << R"QSS(;
    border: none;
    border-right: 1px solid )QSS" << ahex(Token::Border, 0.66) << R"QSS(;
    border-bottom-left-radius: 13px;
}
QFrame[cls_card="true"] {
    background-color: )QSS" << c_surface << R"QSS(;
    border: 1px solid )QSS" << ahex(Token::Border, 0.55) << R"QSS(;
    border-radius: 18px;
}
QFrame[cls_active_card="true"] {
    border: 1px solid )QSS" << c_accent << R"QSS(;
}
QFrame[cls_provider_mark="true"] {
    background-color: )QSS" << ahex(Token::Background, 0.86) << R"QSS(;
    border: 1px solid )QSS" << ahex(Token::Border, 0.85) << R"QSS(;
    border-radius: 11px;
}
QFrame[cls_subtle_rule="true"] {
    background-color: )QSS" << c_border << R"QSS(;
    border: none;
}
QFrame[cls_setting="true"] {
    background: transparent;
    border: none;
    padding: 3px 0px;
}
QScrollArea, QScrollArea > QWidget, QScrollArea > QWidget > QWidget {
    background: transparent;
    border: none;
}
QLabel {
    background: transparent;
    color: )QSS" << c_text << R"QSS(;
}
QLabel[cls_brand="true"] {
    color: )QSS" << c_accent << R"QSS(;
    font-size: 22px;
    font-weight: 600;
}
QLabel[cls_version_badge="true"] {
    color: )QSS" << c_muted << R"QSS(;
    background-color: )QSS" << ahex(Token::SurfaceHover, 0.85) << R"QSS(;
    border: 1px solid )QSS" << ahex(Token::Border, 0.75) << R"QSS(;
    border-radius: 7px;
    padding: 2px 7px;
    font-size: 11px;
    font-weight: 500;
}
QLabel[cls_muted="true"] { color: )QSS" << c_muted << R"QSS(; }
QLabel[cls_tiny="true"] { font-size: 12px; }
QLabel[cls_title="true"] { font-size: 26px; font-weight: 600; }
QLabel[cls_hero_name="true"] { font-size: 26px; font-weight: 600; }
QLabel[cls_hero_name="true"][cls_dual="true"] { font-size: 19px; }
QLabel[cls_hero_name="true"][cls_triple="true"] { font-size: 15px; }
QLabel[cls_section="true"] { font-size: 18px; font-weight: 500; }
QLabel[cls_card_name="true"] { font-size: 15px; font-weight: 500; }
QLabel[cls_metric_row="true"] { font-size: 14px; }
QLabel[cls_metric_value="true"] { font-size: 14px; font-weight: 500; }
QLabel[cls_quota_title="true"] { font-size: 18px; font-weight: 500; }
QLabel[cls_accent_label="true"] { color: )QSS" << c_accent_sec << R"QSS(; }
QLabel[cls_status_active="true"] { color: )QSS" << c_accent_sec << R"QSS(; }
QLabel[cls_positive="true"], QWidget[cls_icon="true"][cls_positive="true"] { color: )QSS" << c_pos << R"QSS(; }
QLabel[cls_caution="true"], QWidget[cls_icon="true"][cls_caution="true"] { color: )QSS" << c_caut << R"QSS(; }
QLabel[cls_negative="true"], QWidget[cls_icon="true"][cls_negative="true"] { color: )QSS" << c_neg << R"QSS(; }

QProgressBar[cls_quota_bar="true"] {
    min-height: 9px;
    max-height: 9px;
    min-width: 90px;
    border: none;
    border-radius: 4px;
    background-color: )QSS" << ahex(Token::Accent, 0.23) << R"QSS(;
    text-align: center;
}
QProgressBar[cls_quota_bar="true"]::chunk {
    border-radius: 4px;
    background-color: )QSS" << c_accent << R"QSS(;
}
QProgressBar[cls_quota_bar="true"][cls_secondary="true"] {
    background-color: )QSS" << ahex(Token::AccentSecondary, 0.23) << R"QSS(;
}
QProgressBar[cls_quota_bar="true"][cls_secondary="true"]::chunk {
    background-color: )QSS" << c_accent_sec << R"QSS(;
}

QPushButton {
    min-height: 24px;
    padding: 5px 10px;
    border-radius: 8px;
    color: )QSS" << c_text << R"QSS(;
    background-color: )QSS" << c_surface_hover << R"QSS(;
    border: 1px solid )QSS" << c_border << R"QSS(;
}
QPushButton[cls_panel_btn="true"] {
    padding: 0px;
}
QPushButton:hover {
    background-color: )QSS" << c_surface << R"QSS(;
    border-color: )QSS" << c_accent << R"QSS(;
}
QPushButton:disabled {
    background-color: )QSS" << c_surface << R"QSS(;
    border-color: )QSS" << c_border << R"QSS(;
    color: )QSS" << c_muted << R"QSS(;
}
QPushButton[cls_quiet="true"] {
    background-color: transparent;
    border-color: transparent;
    color: )QSS" << c_muted << R"QSS(;
}
QPushButton[cls_quiet="true"] QLabel, QPushButton[cls_quiet="true"] QWidget[cls_icon="true"] {
    color: )QSS" << c_muted << R"QSS(;
}
QPushButton[cls_quiet="true"]:hover {
    background-color: )QSS" << c_surface_hover << R"QSS(;
    color: )QSS" << c_text << R"QSS(;
}
QPushButton[cls_quiet="true"] QLabel[cls_parent_hover="true"],
QPushButton[cls_quiet="true"] QWidget[cls_icon="true"][cls_parent_hover="true"] {
    color: )QSS" << c_text << R"QSS(;
}
QPushButton[cls_active_dir="true"] {
    background-color: )QSS" << ahex(Token::Accent, 0.14) << R"QSS(;
    border: 1px solid )QSS" << c_accent << R"QSS(;
    color: )QSS" << c_accent << R"QSS(;
}
QPushButton[cls_active_dir="true"] QWidget[cls_icon="true"] {
    color: )QSS" << c_accent << R"QSS(;
}
QPushButton[cls_active_dir="true"]:hover {
    background-color: )QSS" << ahex(Token::Accent, 0.24) << R"QSS(;
    border-color: )QSS" << c_accent_hover << R"QSS(;
}
QPushButton[cls_primary="true"], QPushButton[cls_tab_btn="true"]:checked {
    background-color: )QSS" << c_accent << R"QSS(;
    border: 1px solid )QSS" << c_accent << R"QSS(;
    color: )QSS" << c_on_accent << R"QSS(;
    font-weight: 500;
}
QPushButton[cls_primary="true"] QLabel,
QPushButton[cls_primary="true"] QWidget[cls_icon="true"] {
    color: )QSS" << c_on_accent << R"QSS(;
    font-weight: 500;
}
QPushButton[cls_primary="true"]:hover {
    background-color: )QSS" << c_accent_hover << R"QSS(;
    border-color: )QSS" << c_accent_hover << R"QSS(;
}
QPushButton[cls_primary="true"]:disabled {
    background-color: )QSS" << c_surface_hover << R"QSS(;
    border-color: )QSS" << c_border << R"QSS(;
    color: )QSS" << c_muted << R"QSS(;
}
QPushButton[cls_nav="true"] {
    min-height: 28px;
    border-radius: 9px;
    border: 1px solid transparent;
    background-color: transparent;
    color: )QSS" << c_text << R"QSS(;
}
QPushButton[cls_nav="true"] QLabel {
    font-size: 12px;
    font-weight: 400;
    color: )QSS" << c_text << R"QSS(;
}
QPushButton[cls_nav="true"] QWidget[cls_icon="true"] {
    color: )QSS" << c_text << R"QSS(;
}
QPushButton[cls_nav="true"]:hover {
    background-color: )QSS" << c_surface_hover << R"QSS(;
}
QPushButton[cls_current="true"] {
    background-color: )QSS" << c_accent << R"QSS(;
    border: 1px solid )QSS" << c_accent << R"QSS(;
    color: )QSS" << c_on_accent << R"QSS(;
}
QPushButton[cls_current="true"]:hover {
    background-color: )QSS" << c_accent_hover << R"QSS(;
    border: 1px solid )QSS" << c_accent_hover << R"QSS(;
}
QPushButton[cls_current="true"] QLabel,
QPushButton[cls_current="true"] QWidget[cls_icon="true"] {
    color: )QSS" << c_on_accent << R"QSS(;
    font-weight: 500;
}
QPushButton[cls_scene_title="true"] {
    background-color: transparent;
    border: 1px solid transparent;
    border-radius: 8px;
}
QPushButton[cls_scene_title="true"]:hover {
    background-color: )QSS" << ahex(Token::SurfaceHover, 0.80) << R"QSS(;
}
QPushButton[cls_return="true"] {
    min-height: 44px;
    border-radius: 13px;
}
QPushButton[cls_return="true"] QLabel {
    font-size: 18px;
    font-weight: 500;
}
QPushButton[cls_search_hit="true"] {
    background-color: )QSS" << c_surface_hover << R"QSS(;
    border: 1px solid )QSS" << c_accent << R"QSS(;
}
QPushButton[cls_search_hit="true"] QLabel {
    color: )QSS" << c_accent_sec << R"QSS(;
}
QPushButton[cls_toggle_btn="true"]:checked {
    background-color: )QSS" << c_accent << R"QSS(;
    border: 1px solid )QSS" << c_accent << R"QSS(;
    color: )QSS" << c_on_accent << R"QSS(;
    font-weight: 500;
}
QLabel:disabled, QWidget[cls_icon="true"]:disabled,
QPushButton[cls_primary="true"] QLabel:disabled,
QPushButton[cls_primary="true"] QWidget[cls_icon="true"]:disabled {
    color: )QSS" << c_muted << R"QSS(;
}

QComboBox {
    combobox-popup: 0;
    min-height: 28px;
    padding: 3px 26px 3px 10px;
    border-radius: 8px;
    color: )QSS" << c_text << R"QSS(;
    background-color: )QSS" << c_surface_hover << R"QSS(;
    border: 1px solid )QSS" << c_border << R"QSS(;
}
QComboBox:hover {
    background-color: )QSS" << c_surface << R"QSS(;
    border-color: )QSS" << c_accent << R"QSS(;
}
QComboBox:disabled {
    background-color: )QSS" << c_surface << R"QSS(;
    color: )QSS" << c_muted << R"QSS(;
}
QComboBox::drop-down {
    subcontrol-origin: padding;
    subcontrol-position: top right;
    border: none;
    background: transparent;
    width: 24px;
}
QComboBox::down-arrow {
    image: none;
    border: none;
    width: 0px;
    height: 0px;
}
QComboBoxPrivateContainer {
    background-color: transparent;
    border: none;
    margin: 0px;
    padding: 0px;
}
QComboBox QAbstractItemView {
    background-color: )QSS" << c_surface << R"QSS(;
    color: )QSS" << c_text << R"QSS(;
    border: 1px solid )QSS" << c_border << R"QSS(;
    border-radius: 8px;
    selection-background-color: )QSS" << c_accent << R"QSS(;
    selection-color: )QSS" << c_on_accent << R"QSS(;
    outline: 0;
    padding: 4px;
    margin: 0px;
}
QComboBox QAbstractItemView::item {
    min-height: 24px;
    padding: 4px 10px;
    border-radius: 5px;
    color: )QSS" << c_text << R"QSS(;
    background-color: transparent;
}
QComboBox QAbstractItemView::item:hover {
    background-color: )QSS" << c_surface_hover << R"QSS(;
    color: )QSS" << c_text << R"QSS(;
}
QComboBox QAbstractItemView::item:selected {
    background-color: )QSS" << c_accent << R"QSS(;
    color: )QSS" << c_on_accent << R"QSS(;
}

QLineEdit, QPlainTextEdit {
    background-color: )QSS" << c_bg << R"QSS(;
    color: )QSS" << c_text << R"QSS(;
    border: 1px solid )QSS" << c_border << R"QSS(;
    border-radius: 8px;
    selection-background-color: )QSS" << c_accent << R"QSS(;
    selection-color: )QSS" << c_on_accent << R"QSS(;
}
QLineEdit {
    min-height: 29px;
    padding: 2px 8px;
}
QLineEdit:focus, QPlainTextEdit:focus {
    border: 1px solid )QSS" << c_accent << R"QSS(;
}

QSlider::groove:horizontal {
    height: 5px;
    background: )QSS" << c_bg << R"QSS(;
    border: 1px solid )QSS" << c_border << R"QSS(;
    border-radius: 3px;
}
QSlider::sub-page:horizontal {
    background: )QSS" << c_accent << R"QSS(;
    border-radius: 3px;
}
QSlider::handle:horizontal {
    width: 14px;
    height: 14px;
    margin: -5px 0px;
    border-radius: 7px;
    background: )QSS" << c_accent << R"QSS(;
    border: 1px solid )QSS" << c_accent_sec << R"QSS(;
}

QScrollBar:vertical {
    background: transparent;
    width: 8px;
    margin: 2px;
}
QScrollBar::handle:vertical {
    background: )QSS" << c_border << R"QSS(;
    border-radius: 4px;
    min-height: 24px;
}
QScrollBar:horizontal {
    background: transparent;
    height: 8px;
    margin: 2px;
}
QScrollBar::handle:horizontal {
    background: )QSS" << c_border << R"QSS(;
    border-radius: 4px;
    min-width: 24px;
}
QScrollBar::add-line, QScrollBar::sub-line, QScrollBar::add-page, QScrollBar::sub-page {
    background: transparent;
    width: 0px;
    height: 0px;
}
)QSS";

    if (companion) {
        const auto& p1 = palette;
        const auto& p2 = *companion;
        const auto h = [](Color c) { return color_hex(c); };
        const std::string bg_l = h(mix(p1[Token::GradientStart], p1[Token::Background], 0.35));
        const std::string bg_m = h(mix(p1[Token::Background], p2[Token::Background], 0.5));
        const std::string bg_r = h(mix(p2[Token::GradientEnd], p2[Token::Background], 0.35));
        const std::string border_m = h(mix(p1[Token::Border], p2[Token::Border], 0.5));
        const std::string border_m_55 = rgba_css(mix(p1[Token::Border], p2[Token::Border], 0.5), 0.55);
        const std::string border_m_66 = rgba_css(mix(p1[Token::Border], p2[Token::Border], 0.5), 0.66);
        const std::string sidebar_l = rgba_css(p1[Token::Sidebar], 0.72);
        const std::string surf_l = h(p1[Token::Surface]);
        const std::string surf_m = h(mix(p1[Token::Surface], p2[Token::Surface], 0.5));
        const std::string surf_r = h(p2[Token::Surface]);
        const std::string acc_l = h(p1[Token::Accent]);
        const std::string acc_m = h(mix(p1[Token::Accent], p2[Token::Accent], 0.5));
        const std::string acc_r = h(p2[Token::Accent]);
        const std::string acch_l = h(p1[Token::AccentHover]);
        const std::string acch_m = h(mix(p1[Token::AccentHover], p2[Token::AccentHover], 0.5));
        const std::string acch_r = h(p2[Token::AccentHover]);

        css << R"QSS(
QFrame[cls_aigirl_panel="true"] {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 )QSS" << bg_l << ", stop:0.5 " << bg_m << ", stop:1 " << bg_r << R"QSS();
    border-color: )QSS" << border_m << R"QSS(;
}
QFrame[cls_topbar="true"] { border-bottom-color: )QSS" << border_m << R"QSS(; }
QFrame[cls_rail="true"] { background-color: )QSS" << sidebar_l << "; border-right-color: " << border_m_66 << R"QSS(; }
QFrame[cls_card="true"] {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 )QSS" << surf_l << ", stop:0.5 " << surf_m << ", stop:1 " << surf_r << R"QSS();
    border-color: )QSS" << border_m_55 << R"QSS(;
}
QFrame[cls_provider_mark="true"] {
    border-color: )QSS" << border_m << R"QSS(;
}
QProgressBar[cls_quota_bar="true"]::chunk {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 )QSS" << acc_l << ", stop:0.5 " << acc_m << ", stop:1 " << acc_r << R"QSS();
}
QPushButton[cls_primary="true"], QPushButton[cls_current="true"], QPushButton[cls_tab_btn="true"]:checked {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 )QSS" << acc_l << ", stop:0.5 " << acc_m << ", stop:1 " << acc_r << R"QSS();
    border-color: )QSS" << acc_m << R"QSS(;
}
QPushButton[cls_primary="true"]:hover, QPushButton[cls_current="true"]:hover {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 )QSS" << acch_l << ", stop:0.5 " << acch_m << ", stop:1 " << acch_r << R"QSS();
    border-color: )QSS" << acch_m << R"QSS(;
}
QSlider::sub-page:horizontal {
    background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 )QSS" << acc_l << ", stop:1 " << acc_r << R"QSS();
}
)QSS";
    }

    return QString::fromStdString(css.str());
}

QColor qcolor(Color c, double alpha) {
    return QColor::fromRgbF(
        static_cast<float>(std::clamp(c.r, 0.0, 1.0)),
        static_cast<float>(std::clamp(c.g, 0.0, 1.0)),
        static_cast<float>(std::clamp(c.b, 0.0, 1.0)),
        static_cast<float>(std::clamp(alpha, 0.0, 1.0)));
}

namespace {

struct ScaledSpriteCacheEntry {
    qint64 source_key = 0;
    int width = 0;
    int height = 0;
    QImage image;
};

QImage cached_scaled_sprite(const QImage& source, int target_w, int target_h) {
    static std::mutex mutex;
    static std::list<ScaledSpriteCacheEntry> cache;
    constexpr size_t max_entries = 96;

    const qint64 key = source.cacheKey();
    {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = std::find_if(cache.begin(), cache.end(), [&](const ScaledSpriteCacheEntry& entry) {
            return entry.source_key == key && entry.width == target_w && entry.height == target_h;
        });
        if (it != cache.end()) {
            cache.splice(cache.begin(), cache, it);
            return cache.front().image;
        }
    }

    QImage scaled = downscale_sprite_hq(source, target_w, target_h);
    if (scaled.isNull()) return {};

    {
        std::lock_guard<std::mutex> lock(mutex);
        auto it = std::find_if(cache.begin(), cache.end(), [&](const ScaledSpriteCacheEntry& entry) {
            return entry.source_key == key && entry.width == target_w && entry.height == target_h;
        });
        if (it != cache.end()) {
            cache.splice(cache.begin(), cache, it);
            return cache.front().image;
        }
        cache.push_front(ScaledSpriteCacheEntry{key, target_w, target_h, scaled});
        if (cache.size() > max_entries) {
            cache.pop_back();
        }
    }
    return scaled;
}

} // namespace

void sprite(QPainter& painter, const QImage* image, double x, double y, double w, double h) {
    if (!image || image->isNull() || w <= 0.0 || h <= 0.0) return;
    const double iw = image->width();
    const double ih = image->height();
    const double factor = std::min(w / iw, h / ih);
    const double dw = iw * factor;
    const double dh = ih * factor;

    // QPainter::combinedTransform() already includes devicePixelRatioF() in Qt6.
    const QTransform tf = painter.combinedTransform();
    double sx = std::hypot(tf.m11(), tf.m12());
    double sy = std::hypot(tf.m21(), tf.m22());
    if (sx <= 0.0 || sy <= 0.0) {
        const double dpr = painter.device() ? painter.device()->devicePixelRatioF() : 1.0;
        sx = sy = std::max(1.0, dpr);
    }

    const int target_px_w = std::max(1, static_cast<int>(std::lround(dw * sx)));
    const int target_px_h = std::max(1, static_cast<int>(std::lround(dh * sy)));

    const QImage* draw_source = image;
    QImage scaled_holder;
    if (target_px_w < image->width() || target_px_h < image->height()) {
        scaled_holder = cached_scaled_sprite(*image, target_px_w, target_px_h);
        if (!scaled_holder.isNull()) {
            draw_source = &scaled_holder;
        }
    }

    double dest_x = x + (w - dw) / 2.0;
    double dest_y = y + (h - dh) / 2.0;
    double dest_w = dw;
    double dest_h = dh;

    // Snap static axis-aligned cards/previews to exact device pixels so the 1:1 pre-filtered
    // sprite avoids half-pixel bilinear softening, while keeping animated sub-pixel lift smooth.
    if (tf.type() <= QTransform::TxScale && tf.m11() > 0.0 && tf.m22() > 0.0 &&
        draw_source != image &&
        draw_source->width() == target_px_w && draw_source->height() == target_px_h) {
        const bool static_y = std::abs(y - std::round(y)) < 1e-4;
        dest_x = (std::round(dest_x * sx + tf.dx()) - tf.dx()) / sx;
        if (static_y) {
            dest_y = (std::round(dest_y * sy + tf.dy()) - tf.dy()) / sy;
        }
        dest_w = static_cast<double>(target_px_w) / sx;
        dest_h = static_cast<double>(target_px_h) / sy;
    }

    painter.save();
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.drawImage(QRectF(dest_x, dest_y, dest_w, dest_h), *draw_source);
    painter.restore();
}

const QImage* SpriteArt::get(const std::string& key, const std::string& state) {
    auto it = std::find_if(images_.begin(), images_.end(), [&](const auto& item) {
        return item.key == key && item.state == state;
    });
    if (it != images_.end()) {
        images_.splice(images_.begin(), images_, it);
        return images_.front().image.isNull() ? nullptr : &images_.front().image;
    }

    const auto path = sprite_frame_path(character_sprite_directory(key), state);
    QImage image;
    if (!path.empty()) {
        QImage loaded(QString::fromStdString(path_utf8(path)));
        if (!loaded.isNull()) {
            QImage premul = loaded.convertToFormat(QImage::Format_ARGB32_Premultiplied);
            const int width = premul.width();
            const int height = premul.height();
            int left = width, top = height, right = -1, bottom = -1;
            for (int y = 0; y < height; ++y) {
                const auto* row = reinterpret_cast<const QRgb*>(premul.constScanLine(y));
                for (int x = 0; x < width; ++x) {
                    if (qAlpha(row[x]) < 8) continue;
                    left = std::min(left, x);
                    right = std::max(right, x);
                    top = std::min(top, y);
                    bottom = std::max(bottom, y);
                }
            }
            if (right >= left) {
                image = premul.copy(left, top, right - left + 1, bottom - top + 1);
            } else {
                image = std::move(premul);
            }
        }
    }

    images_.push_front({key, state, std::move(image)});
    if (images_.size() > 40) {
        images_.pop_back();
    }
    return images_.front().image.isNull() ? nullptr : &images_.front().image;
}

std::vector<std::string> SpriteArt::poses(const std::string& key) const {
    const auto dir = character_sprite_directory(key);
    std::vector<std::string> result;
    for (const char* state : {"idle", "thinking", "reading", "working", "task_complete", "notify", "petted",
                              "walk_left", "walk_right", "walk", "drag", "fall", "bounce"}) {
        if (!sprite_frame_path(dir, state).empty()) result.emplace_back(state);
    }
    return result;
}

void SpriteArt::release_poses(const std::string& key, bool keep_idle) {
    if (key.empty()) return;
    images_.remove_if([&](const Image& item) {
        if (item.key != key) return false;
        if (keep_idle && (item.state == "idle" || item.state == "card")) return false;
        return true;
    });
}

} // namespace aigirl::panel

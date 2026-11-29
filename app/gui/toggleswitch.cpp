// SPDX-License-Identifier: MIT
#include "toggleswitch.h"
#include <cmath>

ToggleSwitch::ToggleSwitch(QWidget *parent) : QAbstractButton(parent) {
    setCheckable(true);
    setChecked(false);
    setFixedSize(40, 20);
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
}

QSize ToggleSwitch::sizeHint() const {
    return QSize(40, 20);
}

void ToggleSwitch::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const bool on = isChecked();
    if (!isEnabled()) {
        p.setOpacity(0.6);
    }
    const QPalette &pal = palette();
    const QColor bg = pal.button().color();
    const QColor fg = pal.buttonText().color();
    const QColor hl = pal.highlight().color();
    const bool hover = underMouse() || hasFocus();

    auto blend = [](const QColor &a, const QColor &b, qreal t) {
        return QColor::fromRgbF(
            a.redF() * (1.0 - t) + b.redF() * t,
            a.greenF() * (1.0 - t) + b.greenF() * t,
            a.blueF() * (1.0 - t) + b.blueF() * t,
            1.0
        );
    };

    const qreal margin = std::floor(height() / 6.0);
    const QRectF trackRect(0.0, margin, width(), height() - 2.0 * margin);
    const qreal radius = trackRect.height() / 2.0;
    const QColor trackBase = blend(bg, fg, 0.1);
    const QColor trackBorder = on ? hl : blend(bg, fg, 0.3);

    p.setPen(QPen(trackBorder, 1.0));
    p.setBrush(trackBase);
    p.drawRoundedRect(trackRect.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);

    const qreal knobD = height();
    const qreal knobX = on ? (width() - knobD) : 0.0;
    const qreal handleRight = knobX + knobD;

    if (on) {
        QColor active = hl;
        active.setAlphaF(0.5);
        p.setPen(Qt::NoPen);
        p.setBrush(active);
        const QRectF overlay(trackRect.left(), trackRect.top(),
                             handleRight - trackRect.left(), trackRect.height());
        p.drawRoundedRect(overlay, radius, radius);
        p.setPen(QPen(trackBorder, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(trackRect.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
    }

    const QColor handleBg = bg;
    const QColor handleBorder = hover ? hl : blend(bg, fg, 0.3);
    p.setPen(QPen(handleBorder, 1.0));
    p.setBrush(handleBg);
    p.drawEllipse(QRectF(knobX + 0.5, 0.5, knobD - 1.0, knobD - 1.0));
}

void ToggleSwitch::checkStateSet() {
    QAbstractButton::checkStateSet();
    update();
}

void ToggleSwitch::enterEvent(QEnterEvent *e) {
    QAbstractButton::enterEvent(e);
    update();
}

void ToggleSwitch::leaveEvent(QEvent *e) {
    QAbstractButton::leaveEvent(e);
    update();
}

void ToggleSwitch::focusInEvent(QFocusEvent *e) {
    QAbstractButton::focusInEvent(e);
    update();
}

void ToggleSwitch::focusOutEvent(QFocusEvent *e) {
    QAbstractButton::focusOutEvent(e);
    update();
}

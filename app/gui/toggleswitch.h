// SPDX-License-Identifier: MIT
#ifndef MSIGC_TOGGLESWITCH_H
#define MSIGC_TOGGLESWITCH_H

#include <QAbstractButton>
#include <QColor>
#include <QPaintEvent>
#include <QPainter>
#include <QPalette>
#include <QRectF>
#include <QSize>

/// KDE Desktop-style sliding switch: 2:1 indicator, track with height/6 margins,
/// semi-transparent highlight overlay when on, Button-themed handle.
class ToggleSwitch : public QAbstractButton {
    Q_OBJECT
public:
    explicit ToggleSwitch(QWidget *parent = nullptr);
    QSize sizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;
    void checkStateSet() override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void focusInEvent(QFocusEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
};

#endif // MSIGC_TOGGLESWITCH_H

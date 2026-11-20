#ifndef MSIGC_FANCURVEWIDGET_H
#define MSIGC_FANCURVEWIDGET_H

#include <QByteArray>
#include <QContextMenuEvent>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>
#include <QWidget>

struct CurvePoint {
    int temp = 0;   // 0 - 100 °C
    int duty = 0;   // 0 - 100 %
};

/// Interactive fan curve chart widget modeled after official PC cooling utilities.
/// Supports smooth point dragging with strict monotonicity, bounds clamping,
/// dynamic readout tooltips, presets, and live simulated temperature preview.
class FanCurveWidget : public QWidget {
    Q_OBJECT
public:
    explicit FanCurveWidget(QWidget *parent = nullptr);

    void resetToDefault();
    void setPresetSilent();
    void setPresetBalanced();
    void setPresetPerformance();
    void setPresetFullSpeed();
    void setPresetOemGaming();
    void setPresetOemSilent();

    const QVector<CurvePoint>& points() const;
    void setPoints(const QVector<CurvePoint>& pts);

    QString toPointsString() const;
    bool fromPointsString(const QString &str);

    QByteArray toJson() const;
    bool fromJson(const QByteArray &data);

    int simTemp() const;
    void setSimTemp(int t);

    int dutyForTemp(int temp) const;
    void addPointAt(int temp, int duty);
    void removeSelectedPoint();
    void removePointNear(int temp);

signals:
    void curveChanged();
    void simTempChanged(int temp, int duty);

protected:
    QRectF plotArea() const;
    QPointF toWidgetPos(int temp, int duty) const;
    void fromWidgetPos(const QPointF &pos, int &temp, int &duty) const;
    int hitTest(const QPointF &pos) const;

    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    QVector<CurvePoint> m_points;
    int m_dragIndex = -1;
    int m_hoverIndex = -1;
    int m_selectedIndex = -1;
    int m_simTemp = 50;

    const qreal m_leftMargin = 45;
    const qreal m_rightMargin = 20;
    const qreal m_topMargin = 22;
    const qreal m_bottomMargin = 35;
};

#endif // MSIGC_FANCURVEWIDGET_H

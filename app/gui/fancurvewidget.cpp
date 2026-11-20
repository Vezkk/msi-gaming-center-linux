#include "fancurvewidget.h"
#include <QAction>
#include <QFont>
#include <QFontMetrics>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLinearGradient>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <algorithm>

FanCurveWidget::FanCurveWidget(QWidget *parent) : QWidget(parent) {
    setMinimumSize(480, 280);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    resetToDefault();
}

void FanCurveWidget::resetToDefault() {
    setPresetBalanced();
}

void FanCurveWidget::setPresetSilent() {
    m_points = { {0, 0}, {40, 0}, {55, 15}, {65, 25}, {75, 45}, {85, 65}, {95, 100} };
    m_selectedIndex = -1;
    update();
    emit curveChanged();
    emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
}

void FanCurveWidget::setPresetBalanced() {
    m_points = { {0, 20}, {35, 25}, {50, 35}, {65, 50}, {75, 65}, {85, 85}, {95, 100} };
    m_selectedIndex = -1;
    update();
    emit curveChanged();
    emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
}

void FanCurveWidget::setPresetPerformance() {
    m_points = { {0, 30}, {35, 40}, {50, 55}, {65, 70}, {75, 85}, {85, 100}, {95, 100} };
    m_selectedIndex = -1;
    update();
    emit curveChanged();
    emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
}

void FanCurveWidget::setPresetFullSpeed() {
    m_points = { {0, 100}, {20, 100}, {40, 100}, {60, 100}, {75, 100}, {85, 100}, {95, 100} };
    m_selectedIndex = -1;
    update();
    emit curveChanged();
    emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
}

void FanCurveWidget::setPresetOemGaming() {
    m_points = { {50, 20}, {66, 40}, {82, 45}, {84, 60}, {88, 70}, {90, 75}, {95, 100} };
    m_selectedIndex = -1;
    update();
    emit curveChanged();
    emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
}

void FanCurveWidget::setPresetOemSilent() {
    m_points = { {0, 20}, {40, 20}, {55, 20}, {65, 20}, {75, 28}, {80, 35}, {95, 35} };
    m_selectedIndex = -1;
    update();
    emit curveChanged();
    emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
}

const QVector<CurvePoint>& FanCurveWidget::points() const {
    return m_points;
}

void FanCurveWidget::setPoints(const QVector<CurvePoint>& pts) {
    if (pts.size() < 2) return;
    m_points = pts;
    std::sort(m_points.begin(), m_points.end(), [](const CurvePoint &a, const CurvePoint &b) {
        return a.temp < b.temp;
    });
    m_selectedIndex = -1;
    update();
    emit curveChanged();
    emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
}

QString FanCurveWidget::toPointsString() const {
    QStringList parts;
    for (const auto &p : m_points) {
        parts << QStringLiteral("%1:%2").arg(p.temp).arg(p.duty);
    }
    return parts.join(QLatin1Char(','));
}

bool FanCurveWidget::fromPointsString(const QString &str) {
    QVector<CurvePoint> pts;
    const QStringList tokens = str.split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts);
    for (const QString &tok : tokens) {
        const int idx = tok.indexOf(QLatin1Char(':'));
        if (idx <= 0) continue;
        bool ok1 = false, ok2 = false;
        int t = tok.left(idx).toInt(&ok1);
        int d = tok.mid(idx + 1).toInt(&ok2);
        if (ok1 && ok2 && t >= 0 && t <= 120 && d >= 0 && d <= 100) {
            pts.append({t, d});
        }
    }
    if (pts.size() >= 2) {
        setPoints(pts);
        return true;
    }
    return false;
}

QByteArray FanCurveWidget::toJson() const {
    QJsonObject root;
    root[QStringLiteral("knob_mode")] = QStringLiteral("Custom");
    root[QStringLiteral("name_type")] = QStringLiteral("Cpu");
    QJsonArray arr;
    for (const auto &p : m_points) {
        QJsonObject pt;
        pt[QStringLiteral("temperature")] = p.temp;
        pt[QStringLiteral("duty")] = p.duty;
        arr.append(pt);
    }
    root[QStringLiteral("points")] = arr;
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

bool FanCurveWidget::fromJson(const QByteArray &data) {
    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(data, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return false;
    QJsonObject root = doc.object();
    QJsonArray arr = root[QStringLiteral("points")].toArray();
    if (arr.size() < 2) return false;
    QVector<CurvePoint> pts;
    for (const auto &val : arr) {
        QJsonObject o = val.toObject();
        int t = o[QStringLiteral("temperature")].toInt();
        int d = o[QStringLiteral("duty")].toInt();
        pts.append({qBound(0, t, 120), qBound(0, d, 100)});
    }
    setPoints(pts);
    return true;
}

int FanCurveWidget::simTemp() const {
    return m_simTemp;
}

void FanCurveWidget::setSimTemp(int t) {
    m_simTemp = qBound(0, t, 100);
    update();
    emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
}

int FanCurveWidget::dutyForTemp(int temp) const {
    if (m_points.isEmpty()) return 0;
    if (temp <= m_points.first().temp) return m_points.first().duty;
    if (temp >= m_points.last().temp) return m_points.last().duty;
    for (int i = 0; i < m_points.size() - 1; ++i) {
        const auto &a = m_points[i];
        const auto &b = m_points[i + 1];
        if (temp >= a.temp && temp <= b.temp) {
            if (b.temp == a.temp) return a.duty;
            double frac = static_cast<double>(temp - a.temp) / (b.temp - a.temp);
            return qBound(0, qRound(a.duty + frac * (b.duty - a.duty)), 100);
        }
    }
    return m_points.last().duty;
}

void FanCurveWidget::addPointAt(int temp, int duty) {
    if (m_points.size() >= 7) return;
    temp = qBound(0, temp, 100);
    duty = qBound(0, duty, 100);
    for (const auto &p : m_points) {
        if (qAbs(p.temp - temp) < 2) return;
    }
    m_points.append({temp, duty});
    std::sort(m_points.begin(), m_points.end(), [](const CurvePoint &a, const CurvePoint &b) {
        return a.temp < b.temp;
    });
    m_selectedIndex = -1;
    update();
    emit curveChanged();
    emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
}

void FanCurveWidget::removeSelectedPoint() {
    if (m_selectedIndex >= 0 && m_selectedIndex < m_points.size() && m_points.size() > 2) {
        m_points.removeAt(m_selectedIndex);
        m_selectedIndex = -1;
        m_dragIndex = -1;
        update();
        emit curveChanged();
        emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
    }
}

void FanCurveWidget::removePointNear(int temp) {
    if (m_points.size() <= 2) return;
    int bestIdx = -1;
    int bestDist = 999;
    for (int i = 0; i < m_points.size(); ++i) {
        int d = qAbs(m_points[i].temp - temp);
        if (d < bestDist) {
            bestDist = d;
            bestIdx = i;
        }
    }
    if (bestIdx >= 0) {
        m_points.removeAt(bestIdx);
        m_selectedIndex = -1;
        update();
        emit curveChanged();
        emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
    }
}

QRectF FanCurveWidget::plotArea() const {
    return QRectF(m_leftMargin, m_topMargin,
                  width() - m_leftMargin - m_rightMargin,
                  height() - m_topMargin - m_bottomMargin);
}

QPointF FanCurveWidget::toWidgetPos(int temp, int duty) const {
    QRectF r = plotArea();
    qreal x = r.left() + (static_cast<qreal>(temp) / 100.0) * r.width();
    qreal y = r.bottom() - (static_cast<qreal>(duty) / 100.0) * r.height();
    return QPointF(x, y);
}

void FanCurveWidget::fromWidgetPos(const QPointF &pos, int &temp, int &duty) const {
    QRectF r = plotArea();
    qreal tx = ((pos.x() - r.left()) / r.width()) * 100.0;
    qreal ty = ((r.bottom() - pos.y()) / r.height()) * 100.0;
    temp = qBound(0, qRound(tx), 100);
    duty = qBound(0, qRound(ty), 100);
}

int FanCurveWidget::hitTest(const QPointF &pos) const {
    const qreal radiusSq = 12.0 * 12.0;
    for (int i = 0; i < m_points.size(); ++i) {
        QPointF ptPos = toWidgetPos(m_points[i].temp, m_points[i].duty);
        qreal dx = pos.x() - ptPos.x();
        qreal dy = pos.y() - ptPos.y();
        if (dx * dx + dy * dy <= radiusSq) {
            return i;
        }
    }
    return -1;
}

void FanCurveWidget::paintEvent(QPaintEvent *) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    QRectF plot = plotArea();

    p.setPen(QPen(QColor(36, 43, 53), 1));
    p.setBrush(QColor(18, 21, 26));
    p.drawRoundedRect(rect().adjusted(2, 2, -2, -2), 6, 6);

    p.setPen(QPen(QColor(48, 54, 61), 1));
    p.setBrush(QColor(13, 17, 23));
    p.drawRect(plot);

    QFont tickFont = font();
    tickFont.setPointSize(8);
    p.setFont(tickFont);

    for (int duty = 0; duty <= 100; duty += 10) {
        qreal y = plot.bottom() - (duty / 100.0) * plot.height();
        bool isMajor = (duty % 20 == 0);
        p.setPen(isMajor ? QPen(QColor(42, 50, 62), 1, Qt::SolidLine)
                         : QPen(QColor(26, 32, 40), 1, Qt::DotLine));
        p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));

        if (isMajor) {
            p.setPen(QColor(139, 148, 158));
            QString label = QStringLiteral("%1%").arg(duty);
            QRectF textRect(0, y - 8, m_leftMargin - 6, 16);
            p.drawText(textRect, Qt::AlignRight | Qt::AlignVCenter, label);
        }
    }

    for (int temp = 0; temp <= 100; temp += 10) {
        qreal x = plot.left() + (temp / 100.0) * plot.width();
        bool isMajor = (temp % 20 == 0);
        p.setPen(isMajor ? QPen(QColor(42, 50, 62), 1, Qt::SolidLine)
                         : QPen(QColor(26, 32, 40), 1, Qt::DotLine));
        p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));

        if (isMajor) {
            p.setPen(QColor(139, 148, 158));
            QString label = QStringLiteral("%1°").arg(temp);
            QRectF textRect(x - 15, plot.bottom() + 4, 30, 16);
            p.drawText(textRect, Qt::AlignCenter, label);
        }
    }

    QFont titleFont = font();
    titleFont.setPointSize(8);
    titleFont.setBold(true);
    p.setFont(titleFont);
    p.setPen(QColor(160, 170, 185));
    p.drawText(QRectF(plot.left(), height() - 16, plot.width(), 16),
               Qt::AlignCenter, tr("Temperature (°C)"));
    p.drawText(QRectF(m_leftMargin - 2, 4, plot.width(), 14),
               Qt::AlignLeft, tr("Fan Speed (%)"));

    if (m_points.size() < 2) return;

    QPainterPath fillPath;
    QPointF firstPos = toWidgetPos(m_points.first().temp, m_points.first().duty);
    fillPath.moveTo(plot.left(), plot.bottom());
    fillPath.lineTo(plot.left(), firstPos.y());
    fillPath.lineTo(firstPos);
    for (int i = 1; i < m_points.size(); ++i) {
        fillPath.lineTo(toWidgetPos(m_points[i].temp, m_points[i].duty));
    }
    QPointF lastPos = toWidgetPos(m_points.last().temp, m_points.last().duty);
    fillPath.lineTo(plot.right(), lastPos.y());
    fillPath.lineTo(plot.right(), plot.bottom());
    fillPath.closeSubpath();

    QLinearGradient grad(0, plot.top(), 0, plot.bottom());
    grad.setColorAt(0.0, QColor(255, 42, 64, 80));
    grad.setColorAt(1.0, QColor(255, 42, 64, 5));
    p.setBrush(grad);
    p.setPen(Qt::NoPen);
    p.drawPath(fillPath);

    p.setPen(QPen(QColor(255, 42, 64), 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    p.drawLine(QPointF(plot.left(), firstPos.y()), firstPos);
    for (int i = 0; i < m_points.size() - 1; ++i) {
        p.drawLine(toWidgetPos(m_points[i].temp, m_points[i].duty),
                   toWidgetPos(m_points[i + 1].temp, m_points[i + 1].duty));
    }
    p.drawLine(lastPos, QPointF(plot.right(), lastPos.y()));

    int curDuty = dutyForTemp(m_simTemp);
    QPointF simPos = toWidgetPos(m_simTemp, curDuty);

    p.setPen(QPen(QColor(0, 210, 255, 180), 1, Qt::DashLine));
    p.drawLine(QPointF(simPos.x(), plot.bottom()), simPos);
    p.drawLine(QPointF(plot.left(), simPos.y()), simPos);

    p.setPen(QPen(QColor(0, 210, 255), 2));
    p.setBrush(QColor(0, 210, 255, 120));
    p.drawEllipse(simPos, 7, 7);
    p.setBrush(Qt::white);
    p.drawEllipse(simPos, 3, 3);

    p.setPen(Qt::NoPen);
    p.setBrush(QColor(10, 25, 40, 210));
    QRectF simBadge(simPos.x() - 32, simPos.y() - 24, 64, 18);
    if (simBadge.top() < plot.top()) simBadge.moveTop(simPos.y() + 8);
    if (simBadge.left() < plot.left()) simBadge.moveLeft(plot.left() + 4);
    if (simBadge.right() > plot.right()) simBadge.moveRight(plot.right() - 4);
    p.drawRoundedRect(simBadge, 3, 3);
    p.setPen(QColor(0, 210, 255));
    p.setFont(tickFont);
    p.drawText(simBadge, Qt::AlignCenter, QStringLiteral("%1°C | %2%").arg(m_simTemp).arg(curDuty));

    for (int i = 0; i < m_points.size(); ++i) {
        QPointF ptPos = toWidgetPos(m_points[i].temp, m_points[i].duty);
        bool isSelected = (i == m_selectedIndex);
        bool isHovered = (i == m_hoverIndex);
        bool isDragged = (i == m_dragIndex);

        if (isSelected || isHovered || isDragged) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255, 42, 64, 90));
            p.drawEllipse(ptPos, 11, 11);
        }

        p.setPen(QPen(QColor(255, 42, 64), 2));
        p.setBrush(isSelected ? QColor(255, 200, 200) : Qt::white);
        p.drawEllipse(ptPos, 6, 6);
    }

    int tipIdx = (m_dragIndex >= 0) ? m_dragIndex : m_hoverIndex;
    if (tipIdx >= 0 && tipIdx < m_points.size()) {
        const auto &pt = m_points[tipIdx];
        QPointF ptPos = toWidgetPos(pt.temp, pt.duty);
        QString text = QStringLiteral(" %1°C  ·  %2% ").arg(pt.temp).arg(pt.duty);
        QFont tipFont = font();
        tipFont.setPointSize(9);
        tipFont.setBold(true);
        QFontMetrics fm(tipFont);
        int tw = fm.horizontalAdvance(text) + 12;
        int th = fm.height() + 8;

        qreal tipX = ptPos.x() - tw / 2.0;
        qreal tipY = ptPos.y() - th - 12.0;
        if (tipY < plot.top() + 4) tipY = ptPos.y() + 12.0;
        if (tipX < plot.left() + 4) tipX = plot.left() + 4;
        if (tipX + tw > plot.right() - 4) tipX = plot.right() - tw - 4;

        QRectF tipRect(tipX, tipY, tw, th);
        p.setPen(QPen(QColor(255, 42, 64), 1.5));
        p.setBrush(QColor(24, 28, 36, 240));
        p.drawRoundedRect(tipRect, 4, 4);

        p.setPen(Qt::white);
        p.setFont(tipFont);
        p.drawText(tipRect, Qt::AlignCenter, text);
    }
}

void FanCurveWidget::mousePressEvent(QMouseEvent *e) {
    if (e->button() == Qt::LeftButton) {
        int hit = hitTest(e->position());
        if (hit >= 0) {
            m_dragIndex = hit;
            m_selectedIndex = hit;
            setCursor(Qt::ClosedHandCursor);
            update();
        } else {
            m_selectedIndex = -1;
            update();
        }
    }
}

void FanCurveWidget::mouseMoveEvent(QMouseEvent *e) {
    if (m_dragIndex >= 0 && (e->buttons() & Qt::LeftButton)) {
        int newTemp = 0, newDuty = 0;
        fromWidgetPos(e->position(), newTemp, newDuty);

        int minTemp = (m_dragIndex > 0) ? m_points[m_dragIndex - 1].temp + 1 : 0;
        int maxTemp = (m_dragIndex < m_points.size() - 1) ? m_points[m_dragIndex + 1].temp - 1 : 100;
        newTemp = qBound(minTemp, newTemp, maxTemp);
        newDuty = qBound(0, newDuty, 100);

        m_points[m_dragIndex].temp = newTemp;
        m_points[m_dragIndex].duty = newDuty;
        update();
        emit curveChanged();
        emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
    } else {
        int hit = hitTest(e->position());
        if (hit != m_hoverIndex) {
            m_hoverIndex = hit;
            setCursor(hit >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
            update();
        }
    }
}

void FanCurveWidget::mouseReleaseEvent(QMouseEvent *e) {
    if (e->button() == Qt::LeftButton && m_dragIndex >= 0) {
        m_dragIndex = -1;
        setCursor(hitTest(e->position()) >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
    }
}

void FanCurveWidget::mouseDoubleClickEvent(QMouseEvent *e) {
    if (e->button() == Qt::LeftButton) {
        int t = 0, d = 0;
        fromWidgetPos(e->position(), t, d);
        addPointAt(t, d);
    }
}

void FanCurveWidget::contextMenuEvent(QContextMenuEvent *e) {
    int hit = hitTest(e->pos());
    QMenu menu(this);
    if (hit >= 0) {
        m_selectedIndex = hit;
        QAction *delAct = menu.addAction(tr("Delete Point (%1°C, %2%)").arg(m_points[hit].temp).arg(m_points[hit].duty));
        delAct->setEnabled(m_points.size() > 2);
        connect(delAct, &QAction::triggered, this, &FanCurveWidget::removeSelectedPoint);
    } else {
        int t = 0, d = 0;
        fromWidgetPos(e->pos(), t, d);
        QAction *addAct = menu.addAction(tr("Add Point Here (%1°C, %2%)").arg(t).arg(d));
        addAct->setEnabled(m_points.size() < 7);
        connect(addAct, &QAction::triggered, [this, t, d]() { addPointAt(t, d); });
    }
    menu.exec(e->globalPos());
}

void FanCurveWidget::keyPressEvent(QKeyEvent *e) {
    if ((e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && m_selectedIndex >= 0) {
        removeSelectedPoint();
    } else {
        QWidget::keyPressEvent(e);
    }
}

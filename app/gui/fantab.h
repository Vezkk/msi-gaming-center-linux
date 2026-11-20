#ifndef MSIGC_FANTAB_H
#define MSIGC_FANTAB_H

#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QSlider;
class QTimer;
class FanCurveWidget;

/// Fan control panel: presets, interactive curve editor, live thermal simulation,
/// JSON import/export, and hardware application via NCT6685D Super-IO.
class FanTab : public QWidget {
    Q_OBJECT
public:
    explicit FanTab(QWidget *parent = nullptr);

    FanCurveWidget *curveWidget() const { return m_curve; }

public slots:
    void refresh();
    void tach();
    void preview();
    void apply();
    void exportJson();
    void importJson();
    void setLogsVisible(bool on);

private:
    QStringList applyArgs(bool dryRun) const;

    FanCurveWidget *m_curve = nullptr;
    QComboBox *m_oemKnob = nullptr;
    QSlider *m_simSlider = nullptr;
    QCheckBox *m_autoCycle = nullptr;
    QLabel *m_simTelemetry = nullptr;
    QTimer *m_cycleTimer = nullptr;
    int m_cycleDir = 1;

    QPlainTextEdit *m_view = nullptr;
    QPushButton *m_refreshBtn = nullptr;
    QLabel *m_hwStatus = nullptr;
};

#endif // MSIGC_FANTAB_H

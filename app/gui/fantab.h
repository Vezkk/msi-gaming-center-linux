// SPDX-License-Identifier: MIT
#ifndef MSIGC_FANTAB_H
#define MSIGC_FANTAB_H

#include <QByteArray>
#include <QPair>
#include <QProcess>
#include <QWidget>

class QComboBox;
class QHideEvent;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QShowEvent;
class QTimer;
class FanCurveWidget;

/// Fan control panel: presets, interactive curve editor, live telemetry,
/// and immediate hardware application via NCT6685D Super-IO.
class FanTab : public QWidget {
    Q_OBJECT
public:
    explicit FanTab(QWidget *parent = nullptr);

    static constexpr int autoApplyDelayMs = 200;

    /// CPU temperature in °C from `sensors --json`, or -1 when unavailable.
    static int cpuTempFromSensorsJson(const QByteArray &json);
    /// {RPM, duty percent} from `fan tach --json`, or {-1, -1} when unavailable.
    static QPair<int, int> fanFromTachJson(const QByteArray &json);
    /// Build a non-interactive privileged invocation; never opens a password prompt.
    static void privilegedInvocation(const QStringList &cliArgs, QString &program,
                                     QStringList &args, QString &stdinData);
    static bool isAuthorizationError(const QString &output);

    FanCurveWidget *curveWidget() const { return m_curve; }

public slots:
    void refresh();
    void tach();
    void preview();
    void setLogsVisible(bool on);
    /// Write the current curve to settings immediately (also done on quit).
    void persistCurve();

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private slots:
    void onCurveChanged();
    void autoApply();
    void onApplyFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void pollTelemetry();
    void onFanFinished(int exitCode, QProcess::ExitStatus exitStatus);

private:
    QStringList applyArgs(bool dryRun) const;
    void ensureLogView();
    QProcess *applyProcess();
    QProcess *fanProcess();

    FanCurveWidget *m_curve = nullptr;
    QComboBox *m_oemKnob = nullptr;

    QLabel *m_fanLabel = nullptr;
    QLabel *m_cpuLabel = nullptr;
    QTimer *m_telemetryTimer = nullptr;
    QProcess *m_fanProcess = nullptr;
    QProcess *m_applyProcess = nullptr;
    bool m_fanAuthBlocked = false;
    bool m_applyPending = false;
    bool m_curveDirty = false;

    QPlainTextEdit *m_view = nullptr;
    QPushButton *m_refreshBtn = nullptr;
    QLabel *m_hwStatus = nullptr;
    QTimer *m_applyTimer = nullptr;
};

#endif // MSIGC_FANTAB_H

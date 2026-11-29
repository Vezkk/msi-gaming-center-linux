// SPDX-License-Identifier: MIT
#include "fantab.h"
#include "fancurvewidget.h"
#include "../sudohelper.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>

FanTab::FanTab(QWidget *parent) : QWidget(parent) {
    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(8);

    // --- Row 1: Presets ---
    auto *presetRow = new QHBoxLayout();
    presetRow->addWidget(new QLabel(tr("Presets:"), this));

    auto *silentBtn = new QPushButton(tr("Silent"), this);
    auto *balancedBtn = new QPushButton(tr("Balanced"), this);
    auto *perfBtn = new QPushButton(tr("Performance"), this);
    auto *fullBtn = new QPushButton(tr("Full Speed"), this);

    m_oemKnob = new QComboBox(this);
    m_oemKnob->addItem(tr("OEM Gaming"));
    m_oemKnob->addItem(tr("OEM Silent"));

    auto *resetBtn = new QPushButton(tr("Reset"), this);

    presetRow->addWidget(silentBtn);
    presetRow->addWidget(balancedBtn);
    presetRow->addWidget(perfBtn);
    presetRow->addWidget(fullBtn);
    presetRow->addWidget(m_oemKnob);
    presetRow->addWidget(resetBtn);
    presetRow->addStretch();
    layout->addLayout(presetRow);

    // --- Row 2: Interactive Curve Widget ---
    m_curve = new FanCurveWidget(this);
    // Restore before curveChanged is connected: showing the saved curve must
    // not arm the debounced hardware write.
    m_curve->fromPointsString(msigcFanLastPoints());
    layout->addWidget(m_curve, 1);

    // --- Row 3: Live Telemetry ---
    auto *telemetryRow = new QHBoxLayout();
    m_cpuLabel = new QLabel(tr("CPU: N/A"), this);
    m_fanLabel = new QLabel(tr("Fan: N/A"), this);
    for (QLabel *label : {m_cpuLabel, m_fanLabel}) {
        label->setStyleSheet(QStringLiteral("font-weight: bold; color: #00d2ff;"));
    }
    telemetryRow->addWidget(m_cpuLabel);
    telemetryRow->addWidget(m_fanLabel);
    telemetryRow->addStretch();
    layout->addLayout(telemetryRow);

    // --- Row 4: Hardware Actions ---
    auto *actionsRow = new QHBoxLayout();
    m_refreshBtn = new QPushButton(tr("Refresh"), this);
    auto *tachBtn = new QPushButton(tr("Tach"), this);
    auto *previewBtn = new QPushButton(tr("Preview (dry-run)"), this);

    actionsRow->addWidget(m_refreshBtn);
    actionsRow->addWidget(tachBtn);
    actionsRow->addWidget(previewBtn);
    actionsRow->addStretch();
    layout->addLayout(actionsRow);

    // Hardware status feedback
    m_hwStatus = new QLabel(this);
    m_hwStatus->setStyleSheet(QStringLiteral("font-weight: bold; color: #00ff88; padding: 4px 8px; background-color: #1a221a; border: 1px solid #2e442e; border-radius: 4px;"));
    m_hwStatus->setText(tr("Curve applies automatically after each change"));
    layout->addWidget(m_hwStatus);

    // --- Row 4: CLI Output / Log Console ---
    // Created only when logs are enabled; see ensureLogView().

    // Presets
    connect(silentBtn, &QPushButton::clicked, m_curve, &FanCurveWidget::setPresetSilent);
    connect(balancedBtn, &QPushButton::clicked, m_curve, &FanCurveWidget::setPresetBalanced);
    connect(perfBtn, &QPushButton::clicked, m_curve, &FanCurveWidget::setPresetPerformance);
    connect(fullBtn, &QPushButton::clicked, m_curve, &FanCurveWidget::setPresetFullSpeed);
    connect(m_oemKnob, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (idx == 0) m_curve->setPresetOemGaming();
        else if (idx == 1) m_curve->setPresetOemSilent();
    });
    connect(resetBtn, &QPushButton::clicked, m_curve, &FanCurveWidget::resetToDefault);

    // Every curve change is applied to hardware after a short debounce.
    m_applyTimer = new QTimer(this);
    m_applyTimer->setSingleShot(true);
    connect(m_curve, &FanCurveWidget::curveChanged, this, &FanTab::onCurveChanged);
    connect(m_applyTimer, &QTimer::timeout, this, &FanTab::autoApply);
    // Flush immediately on quit so an edit inside the debounce window is not lost.
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit,
            this, &FanTab::persistCurve);

    // Telemetry is polled only while this tab is visible. Privileged reads run
    // asynchronously on a non-interactive process so the GUI never blocks.
    m_telemetryTimer = new QTimer(this);
    m_telemetryTimer->setInterval(1500);
    connect(m_telemetryTimer, &QTimer::timeout, this, &FanTab::pollTelemetry);

    // Hardware CLI actions
    connect(m_refreshBtn, &QPushButton::clicked, this, &FanTab::refresh);
    connect(tachBtn, &QPushButton::clicked, this, &FanTab::tach);
    connect(previewBtn, &QPushButton::clicked, this, &FanTab::preview);
}

void FanTab::onCurveChanged() {
    m_curveDirty = true;
    m_applyTimer->start(autoApplyDelayMs);
}

QProcess *FanTab::applyProcess() {
    if (!m_applyProcess) {
        m_applyProcess = new QProcess(this);
        connect(m_applyProcess, &QProcess::finished, this, &FanTab::onApplyFinished);
    }
    return m_applyProcess;
}

QProcess *FanTab::fanProcess() {
    if (!m_fanProcess) {
        m_fanProcess = new QProcess(this);
        connect(m_fanProcess, &QProcess::finished, this, &FanTab::onFanFinished);
    }
    return m_fanProcess;
}

void FanTab::privilegedInvocation(const QStringList &cliArgs, QString &program,
                                  QStringList &args, QString &stdinData) {
    program = QStringLiteral("sudo");
    stdinData.clear();
    const QString cached = msigcGetCachedPassword();
    args = cached.isEmpty() ? QStringList{QStringLiteral("-n")}
                            : QStringList{QStringLiteral("-S"), QStringLiteral("-p"), QString()};
    args += msigcSudoCliPath();
    args += cliArgs;
    if (!cached.isEmpty()) stdinData = cached + QLatin1Char('\n');
}

bool FanTab::isAuthorizationError(const QString &output) {
    return output.contains(QStringLiteral("authorization"), Qt::CaseInsensitive) ||
           output.contains(QStringLiteral("password"), Qt::CaseInsensitive) ||
           output.contains(QStringLiteral("needs root"), Qt::CaseInsensitive) ||
           output.contains(QStringLiteral("polkit"), Qt::CaseInsensitive);
}

void FanTab::persistCurve() {
    if (!m_curveDirty) return;
    msigcSetFanLastPoints(m_curve->toPointsString());
    m_curveDirty = false;
}

void FanTab::autoApply() {
    // One settings write per settled edit, not one per mouse-move signal.
    // Done before the hardware call so a refused or failed apply still keeps
    // the user's choice.
    persistCurve();
    if (m_applyProcess && m_applyProcess->state() != QProcess::NotRunning) {
        m_applyPending = true;
        return;
    }
    QString program;
    QStringList args;
    QString stdinData;
    privilegedInvocation(applyArgs(false), program, args, stdinData);
    m_hwStatus->setText(tr("Applying curve…"));
    QProcess *proc = applyProcess();
    proc->start(program, args);
    if (!stdinData.isEmpty()) {
        proc->write(stdinData.toUtf8());
        proc->closeWriteChannel();
    }
}

void FanTab::onApplyFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    Q_UNUSED(exitCode);
    Q_UNUSED(exitStatus);
    const QString out = QString::fromLocal8Bit(m_applyProcess->readAllStandardOutput()).trimmed();
    const QString err = QString::fromLocal8Bit(m_applyProcess->readAllStandardError()).trimmed();
    if (m_view) m_view->appendPlainText(out.isEmpty() ? err : out);
    if (out.contains(QStringLiteral("fan apply ok"))) {
        m_hwStatus->setStyleSheet(QStringLiteral("font-weight: bold; color: #00ff88; padding: 4px 8px; background-color: #1a221a; border: 1px solid #2e442e; border-radius: 4px;"));
        m_hwStatus->setText(tr("✓ Hardware curve applied (7 points written to NCT6685D Bank 11)"));
    } else if (isAuthorizationError(out) || isAuthorizationError(err) ||
               (out.isEmpty() && !err.isEmpty()) || (out.startsWith(QStringLiteral("error:")))) {
        msigcClearPasswordCache();
        m_hwStatus->setStyleSheet(QStringLiteral("font-weight: bold; color: #ff5555; padding: 4px 8px; background-color: #2a1515; border: 1px solid #552222; border-radius: 4px;"));
        m_hwStatus->setText(tr("✗ Error: hardware control authorization required"));
    } else {
        m_hwStatus->setText(out.left(80));
    }
    if (m_applyPending) {
        m_applyPending = false;
        QTimer::singleShot(0, this, &FanTab::autoApply);
    }
}

int FanTab::cpuTempFromSensorsJson(const QByteArray &json) {
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray()) return -1;

    int fallback = -1;
    int coreMax = -1;
    for (const QJsonValue &chipVal : doc.array()) {
        const QJsonObject chip = chipVal.toObject();
        const QString name = chip.value(QStringLiteral("name")).toString();
        for (const QJsonValue &tempVal : chip.value(QStringLiteral("temps")).toArray()) {
            const QJsonObject temp = tempVal.toObject();
            const double celsius = temp.value(QStringLiteral("celsius")).toDouble();
            if (celsius < -40.0 || celsius > 135.0) continue;
            const int value = qRound(celsius);
            if (name == QStringLiteral("coretemp")) {
                if (temp.value(QStringLiteral("label")).toString() == QStringLiteral("Package id 0")) {
                    return value;
                }
                if (value > coreMax) coreMax = value;
            }
            if (value > fallback) fallback = value;
        }
    }
    return coreMax >= 0 ? coreMax : fallback;
}

QPair<int, int> FanTab::fanFromTachJson(const QByteArray &json) {
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(json, &err);
    if (err.error != QJsonParseError::NoError || !doc.isArray()) return {-1, -1};

    int fallbackRpm = -1;
    int fallbackDuty = -1;
    for (const QJsonValue &val : doc.array()) {
        const QJsonObject fan = val.toObject();
        const int channel = fan.value(QStringLiteral("channel")).toInt(-1);
        const int rpm = fan.value(QStringLiteral("rpm")).toInt(0);
        const int duty = fan.value(QStringLiteral("duty_percent")).toInt(0);
        if (rpm <= 0 && duty <= 0) continue;
        if (channel == 1 && rpm > 0) return {rpm, duty};
        if (rpm > 0 && fallbackRpm < 0) {
            fallbackRpm = rpm;
            fallbackDuty = duty;
        } else if (duty > 0 && fallbackDuty < 0) {
            fallbackDuty = duty;
        }
    }
    if (fallbackRpm >= 0) return {fallbackRpm, fallbackDuty};
    if (fallbackDuty >= 0) return {-1, fallbackDuty};
    return {-1, -1};
}

void FanTab::pollTelemetry() {
    const int cpu = cpuTempFromSensorsJson(
        msigcRunCli({QStringLiteral("sensors"), QStringLiteral("--json")}).toUtf8());
    m_cpuLabel->setText(cpu >= 0 ? tr("CPU: %1 °C").arg(cpu) : tr("CPU: N/A"));
    m_curve->setLiveTemp(cpu);

    if (m_fanAuthBlocked || (m_fanProcess && m_fanProcess->state() != QProcess::NotRunning)) return;
    QString program;
    QStringList args;
    QString stdinData;
    privilegedInvocation({QStringLiteral("fan"), QStringLiteral("tach"), QStringLiteral("--json")},
                         program, args, stdinData);
    QProcess *proc = fanProcess();
    proc->start(program, args);
    if (!stdinData.isEmpty()) {
        proc->write(stdinData.toUtf8());
        proc->closeWriteChannel();
    }
}

void FanTab::onFanFinished(int exitCode, QProcess::ExitStatus exitStatus) {
    Q_UNUSED(exitCode);
    Q_UNUSED(exitStatus);
    const QString out = QString::fromLocal8Bit(m_fanProcess->readAllStandardOutput()).trimmed();
    const QString err = QString::fromLocal8Bit(m_fanProcess->readAllStandardError()).trimmed();
    if (isAuthorizationError(out) || isAuthorizationError(err)) {
        msigcClearPasswordCache();
        m_fanAuthBlocked = true;
        m_fanLabel->setText(tr("Fan: N/A (authorization required)"));
        return;
    }
    const QPair<int, int> fan = fanFromTachJson(out.toUtf8());
    if (fan.first >= 0) {
        m_fanLabel->setText(tr("Fan: %1 RPM (%2%)").arg(fan.first).arg(fan.second));
    } else if (fan.second >= 0) {
        m_fanLabel->setText(tr("Fan: — RPM (%1%)").arg(fan.second));
    } else {
        m_fanLabel->setText(tr("Fan: N/A"));
    }
}

void FanTab::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    if (!m_telemetryTimer->isActive()) {
        pollTelemetry();
        m_telemetryTimer->start();
    }
}

void FanTab::hideEvent(QHideEvent *event) {
    QWidget::hideEvent(event);
    m_telemetryTimer->stop();
}

void FanTab::ensureLogView() {
    if (m_view) return;
    m_view = new QPlainTextEdit(this);
    m_view->setReadOnly(true);
    m_view->setMaximumBlockCount(200);
    m_view->setMaximumHeight(120);
    m_view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    qobject_cast<QVBoxLayout *>(layout())->addWidget(m_view);
}

void FanTab::refresh() {
    if (!m_view) return;
    m_view->setPlainText(msigcRunCli({QStringLiteral("fan"), QStringLiteral("status")}));
}

void FanTab::tach() {
    if (!m_view) return;
    const QString tachOut = msigcRunSudoCli({QStringLiteral("fan"), QStringLiteral("tach")}, this);
    m_view->setPlainText(tachOut);
    QRegularExpression re(QStringLiteral("fan1:\\s*count=\\s*(\\d+).*?pwm=\\s*(\\d+)\\s*\\((\\d+)%\\)"));
    auto m = re.match(tachOut);
    if (m.hasMatch() && m_hwStatus) {
        m_hwStatus->setStyleSheet(QStringLiteral("font-weight: bold; color: #00d2ff; padding: 4px 8px; background-color: #142028; border: 1px solid #1e3a4b; border-radius: 4px;"));
        m_hwStatus->setText(tr("Live Tach: Fan1 at %1% PWM (%2 count / raw PWM %3)")
                                .arg(m.captured(3))
                                .arg(m.captured(1))
                                .arg(m.captured(2)));
    }
}

void FanTab::preview() {
    if (!m_view) return;
    m_view->setPlainText(msigcRunCli(applyArgs(true)));
}

void FanTab::setLogsVisible(bool on) {
    if (on) ensureLogView();
    if (m_view) m_view->setVisible(on);
    m_refreshBtn->setEnabled(on);
    if (on) refresh();
}

QStringList FanTab::applyArgs(bool dryRun) const {
    QStringList a = {QStringLiteral("fan"), QStringLiteral("apply"),
                     QStringLiteral("--custom-points=") + m_curve->toPointsString()};
    if (dryRun) a += QStringLiteral("--dry-run");
    else a += QStringLiteral("--allow-writes");
    return a;
}

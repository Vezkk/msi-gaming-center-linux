#include "fantab.h"
#include "fancurvewidget.h"
#include "../sudohelper.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

FanTab::FanTab(QWidget *parent) : QWidget(parent) {
    auto *layout = new QVBoxLayout(this);
    layout->setSpacing(8);

    // --- Row 1: Presets & Point Tools ---
    auto *presetRow = new QHBoxLayout();
    presetRow->addWidget(new QLabel(tr("Presets:"), this));

    auto *silentBtn = new QPushButton(tr("Silent"), this);
    auto *balancedBtn = new QPushButton(tr("Balanced"), this);
    auto *perfBtn = new QPushButton(tr("Performance"), this);
    auto *fullBtn = new QPushButton(tr("Full Speed"), this);

    m_oemKnob = new QComboBox(this);
    m_oemKnob->addItem(tr("OEM Gaming"));
    m_oemKnob->addItem(tr("OEM Silent"));

    auto *addPtBtn = new QPushButton(tr("+ Add Point"), this);
    auto *delPtBtn = new QPushButton(tr("- Delete Point"), this);
    auto *resetBtn = new QPushButton(tr("Reset"), this);

    presetRow->addWidget(silentBtn);
    presetRow->addWidget(balancedBtn);
    presetRow->addWidget(perfBtn);
    presetRow->addWidget(fullBtn);
    presetRow->addWidget(m_oemKnob);
    presetRow->addSpacing(10);
    presetRow->addWidget(addPtBtn);
    presetRow->addWidget(delPtBtn);
    presetRow->addWidget(resetBtn);
    presetRow->addStretch();
    layout->addLayout(presetRow);

    // --- Row 2: Interactive Curve Widget ---
    m_curve = new FanCurveWidget(this);
    layout->addWidget(m_curve, 1);

    // --- Row 3: Live Temperature Simulation Panel ---
    auto *simFrame = new QGroupBox(tr("Live Thermal Simulation & Preview"), this);
    auto *simLayout = new QHBoxLayout(simFrame);
    simLayout->setContentsMargins(10, 6, 10, 6);

    simLayout->addWidget(new QLabel(tr("Sim Temp:"), this));
    m_simSlider = new QSlider(Qt::Horizontal, this);
    m_simSlider->setRange(0, 100);
    m_simSlider->setValue(50);
    m_simSlider->setTickPosition(QSlider::TicksBelow);
    m_simSlider->setTickInterval(10);
    simLayout->addWidget(m_simSlider, 1);

    m_autoCycle = new QCheckBox(tr("Auto Cycle"), this);
    simLayout->addWidget(m_autoCycle);

    m_simTelemetry = new QLabel(this);
    m_simTelemetry->setStyleSheet(QStringLiteral("font-weight: bold; color: #00d2ff; padding: 0 6px;"));
    simLayout->addWidget(m_simTelemetry);

    layout->addWidget(simFrame);

    // --- Row 4: Hardware Control & Data Management Actions ---
    auto *actionsRow = new QHBoxLayout();
    auto *exportBtn = new QPushButton(tr("Export JSON"), this);
    auto *importBtn = new QPushButton(tr("Import JSON"), this);
    m_refreshBtn = new QPushButton(tr("Refresh"), this);
    auto *tachBtn = new QPushButton(tr("Tach"), this);
    auto *previewBtn = new QPushButton(tr("Preview (dry-run)"), this);
    auto *applyBtn = new QPushButton(tr("Apply"), this);

    actionsRow->addWidget(exportBtn);
    actionsRow->addWidget(importBtn);
    actionsRow->addSpacing(15);
    actionsRow->addWidget(m_refreshBtn);
    actionsRow->addWidget(tachBtn);
    actionsRow->addWidget(previewBtn);
    actionsRow->addWidget(applyBtn);
    actionsRow->addStretch();
    layout->addLayout(actionsRow);

    // Hardware Status Feedback Label
    m_hwStatus = new QLabel(this);
    m_hwStatus->setStyleSheet(QStringLiteral("font-weight: bold; color: #00ff88; padding: 4px 8px; background-color: #1a221a; border: 1px solid #2e442e; border-radius: 4px;"));
    m_hwStatus->setText(tr("Hardware: Standby (Click Apply to program 7-point curve to NCT6685D)"));
    layout->addWidget(m_hwStatus);

    // --- Row 5: CLI Output / Log Console ---
    m_view = new QPlainTextEdit(this);
    m_view->setReadOnly(true);
    m_view->setMaximumHeight(120);
    m_view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    layout->addWidget(m_view);

    // Wire Presets
    connect(silentBtn, &QPushButton::clicked, m_curve, &FanCurveWidget::setPresetSilent);
    connect(balancedBtn, &QPushButton::clicked, m_curve, &FanCurveWidget::setPresetBalanced);
    connect(perfBtn, &QPushButton::clicked, m_curve, &FanCurveWidget::setPresetPerformance);
    connect(fullBtn, &QPushButton::clicked, m_curve, &FanCurveWidget::setPresetFullSpeed);
    connect(m_oemKnob, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (idx == 0) m_curve->setPresetOemGaming();
        else if (idx == 1) m_curve->setPresetOemSilent();
    });
    connect(resetBtn, &QPushButton::clicked, m_curve, &FanCurveWidget::resetToDefault);

    // Wire Point Modification Buttons
    connect(addPtBtn, &QPushButton::clicked, this, [this]() {
        int t = m_curve->simTemp();
        int d = m_curve->dutyForTemp(t);
        m_curve->addPointAt(t, d);
    });
    connect(delPtBtn, &QPushButton::clicked, this, [this]() {
        m_curve->removePointNear(m_curve->simTemp());
    });

    // Wire Simulation
    connect(m_simSlider, &QSlider::valueChanged, this, [this](int val) {
        m_curve->setSimTemp(val);
    });
    connect(m_curve, &FanCurveWidget::simTempChanged, this, [this](int temp, int duty) {
        int approxRpm = qRound(duty / 100.0 * 3000.0);
        m_simTelemetry->setText(tr("Sim: %1°C  →  Fan Speed: %2% (~%3 RPM)")
                                    .arg(temp)
                                    .arg(duty)
                                    .arg(approxRpm));
    });

    m_cycleTimer = new QTimer(this);
    connect(m_cycleTimer, &QTimer::timeout, this, [this]() {
        int cur = m_curve->simTemp();
        if (cur >= 85) m_cycleDir = -1;
        else if (cur <= 35) m_cycleDir = 1;
        m_simSlider->setValue(cur + m_cycleDir);
    });
    connect(m_autoCycle, &QCheckBox::toggled, this, [this](bool on) {
        if (on) m_cycleTimer->start(60);
        else m_cycleTimer->stop();
    });

    // Wire JSON Export / Import
    connect(exportBtn, &QPushButton::clicked, this, &FanTab::exportJson);
    connect(importBtn, &QPushButton::clicked, this, &FanTab::importJson);

    // Wire Hardware CLI Actions
    connect(m_refreshBtn, &QPushButton::clicked, this, &FanTab::refresh);
    connect(tachBtn, &QPushButton::clicked, this, &FanTab::tach);
    connect(previewBtn, &QPushButton::clicked, this, &FanTab::preview);
    connect(applyBtn, &QPushButton::clicked, this, &FanTab::apply);

    // Initialize simulation readout
    m_curve->setSimTemp(50);
}

void FanTab::refresh() {
    m_view->setPlainText(msigcRunCli({QStringLiteral("fan"), QStringLiteral("status")}));
}

void FanTab::tach() {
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
    m_view->setPlainText(msigcRunCli(applyArgs(true)));
}

void FanTab::apply() {
    const QString out = msigcRunSudoCli(applyArgs(false), this);
    m_view->setPlainText(out);
    if (out.contains(QStringLiteral("fan apply ok"))) {
        const QString tachOut = msigcRunSudoCli({QStringLiteral("fan"), QStringLiteral("tach")}, this);
        m_view->appendPlainText(tachOut);
        QRegularExpression re(QStringLiteral("fan1:\\s*count=\\s*(\\d+).*?pwm=\\s*(\\d+)\\s*\\((\\d+)%\\)"));
        auto m = re.match(tachOut);
        if (m.hasMatch() && m_hwStatus) {
            m_hwStatus->setStyleSheet(QStringLiteral("font-weight: bold; color: #00ff88; padding: 4px 8px; background-color: #1a221a; border: 1px solid #2e442e; border-radius: 4px;"));
            m_hwStatus->setText(tr("✓ Hardware Curve Active: Fan1 running at %1% PWM (%2 count / raw PWM %3)")
                                    .arg(m.captured(3))
                                    .arg(m.captured(1))
                                    .arg(m.captured(2)));
        } else if (m_hwStatus) {
            m_hwStatus->setStyleSheet(QStringLiteral("font-weight: bold; color: #00ff88; padding: 4px 8px; background-color: #1a221a; border: 1px solid #2e442e; border-radius: 4px;"));
            m_hwStatus->setText(tr("✓ Hardware Curve Applied (7 points written to NCT6685D Bank 11)"));
        }
    } else if (out.startsWith(QStringLiteral("error:")) && m_hwStatus) {
        m_hwStatus->setStyleSheet(QStringLiteral("font-weight: bold; color: #ff5555; padding: 4px 8px; background-color: #2a1515; border: 1px solid #552222; border-radius: 4px;"));
        m_hwStatus->setText(tr("✗ Error: ") + out);
    } else if (m_hwStatus) {
        m_hwStatus->setText(out.left(80));
    }
}

void FanTab::exportJson() {
    QString path = QFileDialog::getSaveFileName(this, tr("Export Fan Curve JSON"),
                                                QDir::homePath() + QStringLiteral("/fan-curve.json"),
                                                tr("JSON Files (*.json)"));
    if (!path.isEmpty()) {
        QFile f(path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            f.write(m_curve->toJson());
            f.close();
        }
    }
    QApplication::clipboard()->setText(QString::fromUtf8(m_curve->toJson()));
    m_view->setPlainText(tr("Fan curve JSON copied to clipboard%1\nPoints: %2")
                             .arg(path.isEmpty() ? QString() : tr(" and saved to %1").arg(path))
                             .arg(m_curve->toPointsString()));
}

void FanTab::importJson() {
    QString path = QFileDialog::getOpenFileName(this, tr("Import Fan Curve JSON"),
                                                QDir::homePath(),
                                                tr("JSON Files (*.json)"));
    if (!path.isEmpty()) {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly)) {
            QByteArray data = f.readAll();
            f.close();
            if (m_curve->fromJson(data)) {
                m_view->setPlainText(tr("Successfully imported fan curve from %1\nPoints: %2")
                                         .arg(path, m_curve->toPointsString()));
            } else {
                m_view->setPlainText(tr("Failed to parse fan curve JSON from %1").arg(path));
            }
        }
    }
}

void FanTab::setLogsVisible(bool on) {
    m_view->setVisible(on);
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

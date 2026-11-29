// SPDX-License-Identifier: MIT
#include "settingstab.h"

#include <QCheckBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QLabel>
#include <QSettings>
#include <QVBoxLayout>

#include "../sudohelper.h"

static void setSetting(const QString &key, const QVariant &value) {
    QSettings s = msigcAppSettings();
    s.setValue(key, value);
}

SettingsTab::SettingsTab(QWidget *parent) : QWidget(parent) {
    QSettings s = msigcAppSettings();
    auto *layout = new QVBoxLayout(this);

    auto *logGroup = new QGroupBox(tr("Logs"), this);
    auto *lg = new QVBoxLayout(logGroup);
    auto *hint = new QLabel(
        tr("CLI output is hidden by default. With \"Enable logs\" turned on, "
           "each tab shows its `msi-gc` command log under the buttons."),
        logGroup);
    hint->setWordWrap(true);
    lg->addWidget(hint);
    m_showLogs = new QCheckBox(tr("Enable logs"), logGroup);
    lg->addWidget(m_showLogs);
    // Order matters: set state before connecting, or the initial toggle
    // would emit a change for a value the user did not click.
    m_showLogs->setChecked(s.value(QStringLiteral("logs/enabled"), false).toBool());
    connect(m_showLogs, &QCheckBox::toggled, this, &SettingsTab::setShowLogs);
    layout->addWidget(logGroup);

    auto *lifeGroup = new QGroupBox(tr("Startup & exit behavior"), this);
    auto *life = new QVBoxLayout(lifeGroup);
    m_ledOffOnExit = new QCheckBox(
        tr("Turn LEDs off when the app closes"), lifeGroup);
    m_ledOffOnExit->setToolTip(tr("Runs `sudo msi-gc led off --bus=superio` on quit"));
    m_restoreFans = new QCheckBox(
        tr("Restore BIOS fan curves when the app closes"), lifeGroup);
    m_restoreFans->setToolTip(tr(
        "Runs `sudo msi-gc fan restore` on quit; the snapshot is taken from the "
        "BIOS tables when a Fan Apply runs (smartfan-slot1.bak under root's cache)"));
    m_applyOnStart = new QCheckBox(
        tr("Re-apply last LED color/effect at launch"), lifeGroup);
    m_applyOnStart->setToolTip(tr(
        "Stores the color/effect after a successful LED Apply and replays it "
        "the next time the GUI starts"));
    // Set state before connecting (same ordering rule as above).
    m_ledOffOnExit->setChecked(s.value(QStringLiteral("exit/ledOff"), false).toBool());
    m_restoreFans->setChecked(s.value(QStringLiteral("exit/restoreFans"), false).toBool());
    m_applyOnStart->setChecked(s.value(QStringLiteral("start/applyLed"), true).toBool());
    connect(m_ledOffOnExit, &QCheckBox::toggled, this,
            [](bool v) { setSetting(QStringLiteral("exit/ledOff"), v); });
    connect(m_restoreFans, &QCheckBox::toggled, this,
            [](bool v) { setSetting(QStringLiteral("exit/restoreFans"), v); });
    connect(m_applyOnStart, &QCheckBox::toggled, this,
            [](bool v) { setSetting(QStringLiteral("start/applyLed"), v); });

    m_applyFanOnStart = new QCheckBox(
        tr("Re-apply last fan curve at launch"), lifeGroup);
    m_applyFanOnStart->setObjectName(QStringLiteral("applyFanOnStart"));
    m_applyFanOnStart->setToolTip(tr(
        "Replays the stored curve with `msi-gc fan apply --allow-writes` when the GUI starts"));
    m_applyFanOnStart->setChecked(s.value(QStringLiteral("start/applyFan"), true).toBool());
    connect(m_applyFanOnStart, &QCheckBox::toggled, this,
            [](bool v) { setSetting(QStringLiteral("start/applyFan"), v); });
    life->addWidget(m_ledOffOnExit);
    life->addWidget(m_restoreFans);
    life->addWidget(m_applyOnStart);
    life->addWidget(m_applyFanOnStart);
    layout->addWidget(lifeGroup);

    auto *infoGroup = new QGroupBox(tr("Machine & safety (read-only)"), this);
    auto *info = new QFormLayout(infoGroup);
    auto *cliLabel = new QLabel(msigcCliPath(), infoGroup);
    cliLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    info->addRow(tr("Backend CLI:"), cliLabel);
    info->addRow(tr("Write gate:"),
                 new QLabel(tr("--allow-writes + root + MSI model match (docs/HARDWARE_RUNBOOK.md)"), infoGroup));
    info->addRow(tr("Authorization:"),
                 new QLabel(QStringLiteral("Polkit (org.msi_gc.control-hardware / pkexec)"), infoGroup));
    info->addRow(tr("Fan snapshot:"),
                 new QLabel(tr("~/.cache/msi-gc/smartfan-slot1.bak (root's cache when run via sudo)"), infoGroup));
    layout->addWidget(infoGroup);
    layout->addStretch();
}

bool SettingsTab::isLogsEnabled() const {
    return m_showLogs ? m_showLogs->isChecked() : false;
}

void SettingsTab::setShowLogs(bool on) {
    setSetting(QStringLiteral("logs/enabled"), on);
    emit logsToggled(on);
}

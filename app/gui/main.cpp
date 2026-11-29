// SPDX-License-Identifier: MIT
// msi-gc-gui: Qt6 control-panel shell for the MSI Gaming Center Linux port.
// Tabs shell out to the `msi-gc` Rust CLI (see ../crates/cli).
// Reads are free; writes (LED Apply, LED on/off, HDD LED, Fan Apply) shell out
// with --allow-writes and the backend still enforces its own WriteGate
// (root + MSI model match), so they fail closed with a clear message.
// Log style: every tab's CLI output area is HIDDEN unless the user enables
// "Enable logs" in the Settings tab; then the log appears under the buttons.

#include <QApplication>
#include <QDebug>
#include <QSettings>
#include <QTimer>

#include "../sudohelper.h"
#include "ledtab.h"
#include "mainwindow.h"

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("MSI Gaming Center (Linux)"));
    app.setApplicationVersion(QStringLiteral("0.1.0"));
    app.setOrganizationName(QStringLiteral("msi-gc-linux"));
    msigcLog("startup", "gui starting, trace v6 active");

    const QStringList args = app.arguments();
    const bool smoke = args.contains(QStringLiteral("--smoke"));
    const bool selftest = args.contains(QStringLiteral("--selftest"));

    if (selftest) {
        // Widget-level regression test, no hardware/CLI touched.
        // Run headless: QT_QPA_PLATFORM=offscreen msi-gc-gui --selftest
        const int r = LedTab::runToggleSelfTest();
        if (r != 0) return r;
        const int r2 = LedTab::runEffectButtonsSelfTest();
        if (r2 != 0) return r2;
        return LedTab::runStateSyncSelfTest();
    }

    MainWindow window;

    if (smoke) {
        // Construction-only smoke test (used with QT_QPA_PLATFORM=offscreen).
        QTimer::singleShot(0, &app, &QApplication::quit);
        if (app.exec() != 0) qWarning() << "smoke run failed";
        return 0;
    }

    QSettings store;

    // Opt-in: replay the last verified LED state from shared Settings.
    if (store.value(QStringLiteral("start/applyLed"), false).toBool()) {
        const QString lastRgb = msigcLedLastRgb(QString());
        if (!lastRgb.isEmpty()) {
            msigcRunSudoCli({QStringLiteral("led"), QStringLiteral("set"),
                             QStringLiteral("--bus=superio"),
                             QStringLiteral("--rgb=") + lastRgb,
                             QStringLiteral("--mode=") + QString::number(msigcLedLastMode(0)),
                             QStringLiteral("--allow-writes")});
        }
    }

    // Replay the last fan curve unless the user turned it off in Settings.
    if (store.value(QStringLiteral("start/applyFan"), true).toBool()) {
        const QString fanPoints = msigcFanLastPoints();
        if (!fanPoints.isEmpty()) {
            msigcRunSudoCli({QStringLiteral("fan"), QStringLiteral("apply"),
                             QStringLiteral("--custom-points=") + fanPoints,
                             QStringLiteral("--allow-writes")});
        }
    }

    // Exit automation (each opt-in via Settings).
    QObject::connect(&app, &QApplication::aboutToQuit, [] {
        QSettings s;
        if (s.value(QStringLiteral("exit/ledOff"), false).toBool()) {
            msigcRunSudoCli({QStringLiteral("led"), QStringLiteral("off"),
                             QStringLiteral("--bus=superio"), QStringLiteral("--allow-writes")});
        }
        if (s.value(QStringLiteral("exit/restoreFans"), false).toBool()) {
            msigcRunSudoCli({QStringLiteral("fan"), QStringLiteral("restore"),
                             QStringLiteral("--allow-writes")});
        }
    });

    window.show();
    return app.exec();
}

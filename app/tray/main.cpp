// msi-gc-tray: system-tray widget for the MSI Gaming Center Linux port.
// Lives in the taskbar (QSystemTrayIcon) and lets you toggle the lights on/off
// and change the color without opening the full GUI.
// Backend: shells out to `sudo -n msi-gc led …` (same as the GUI).
// Shares QSettings with the GUI, so the last color is shared between both apps.

#include <QApplication>
#include <QColor>
#include <QColorDialog>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QProcess>
#include <QSettings>
#include <QSystemTrayIcon>
#include <cstdlib>
#include <unistd.h>

#include "../sudohelper.h"

/// Tray icon color = current LED color. When lights are off we dim it.
static QIcon makeIcon(const QColor &c, bool on) {
    QPixmap pm(22, 22);
    pm.fill(Qt::transparent);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing);
    QColor fill = on ? c : c.darker(220);
    p.setBrush(fill);
    p.setPen(Qt::NoPen);
    p.drawEllipse(2, 2, 18, 18);
    return QIcon(pm);
}

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setApplicationName("msi-gc-tray");
    app.setOrganizationName("msi-gc-linux");
    msigcLog("startup", "tray starting, trace v6 active");
    app.setQuitOnLastWindowClosed(false);

    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        // No system tray available (e.g. headless). Run anyway; menu won't show.
    }

    QSettings s;
    QColor color = QColor(s.value(QStringLiteral("led/lastRgb"), QStringLiteral("#400000")).toString());
    bool lightsOn = s.value(QStringLiteral("tray/lightsOn"), true).toBool();

    QSystemTrayIcon tray;
    tray.setIcon(makeIcon(color, lightsOn));
    tray.setToolTip(QStringLiteral("MSI Gaming Center — Lights: %1").arg(lightsOn ? QStringLiteral("ON") : QStringLiteral("OFF")));
    tray.show();

    QMenu menu;
    auto *actOn = menu.addAction(QStringLiteral("Lights on"));
    auto *actOff = menu.addAction(QStringLiteral("Lights off"));
    auto *actColor = menu.addAction(QStringLiteral("Change color…"));
    menu.addSeparator();
    auto *actQuit = menu.addAction(QStringLiteral("Quit"));

    auto setLights = [&](bool on) {
        lightsOn = on;
        s.setValue(QStringLiteral("tray/lightsOn"), on);
        const QString out = msigcRunSudoCli({QStringLiteral("led"),
                                        on ? QStringLiteral("on") : QStringLiteral("off"),
                                        QStringLiteral("--bus=superio"), QStringLiteral("--allow-writes")});
        const bool ok = out.startsWith(QStringLiteral("superio led"));
        tray.setIcon(makeIcon(color, on));
        tray.setToolTip(ok
                            ? QStringLiteral("MSI Gaming Center — Lights: %1").arg(on ? QStringLiteral("ON") : QStringLiteral("OFF"))
                            : out);
        actOn->setEnabled(!on);
        actOff->setEnabled(on);
    };

    auto changeColor = [&]() {
        const QColor c = QColorDialog::getColor(color, nullptr, QStringLiteral("Pick LED color"));
        if (!c.isValid()) return;
        color = c;
        s.setValue(QStringLiteral("led/lastRgb"), c.name());
        const QStringList a = {QStringLiteral("led"), QStringLiteral("set"),
                               QStringLiteral("--bus=superio"), QStringLiteral("--rgb="),
                               QStringLiteral("%1%2%3")
                                   .arg(c.red(), 2, 16, QChar('0'))
                                   .arg(c.green(), 2, 16, QChar('0'))
                                   .arg(c.blue(), 2, 16, QChar('0')),
                               QStringLiteral("--mode=0"), QStringLiteral("--allow-writes")};
        const QString out = msigcRunSudoCli(a);
        const bool ok = out.startsWith(QStringLiteral("superio led"));
        tray.setIcon(makeIcon(color, lightsOn));
        tray.setToolTip(ok
                            ? QStringLiteral("MSI Gaming Center — Color: %1").arg(c.name())
                            : out);
    };

    QObject::connect(actOn, &QAction::triggered, [&] { setLights(true); });
    QObject::connect(actOff, &QAction::triggered, [&] { setLights(false); });
    QObject::connect(actColor, &QAction::triggered, changeColor);
    QObject::connect(actQuit, &QAction::triggered, &app, &QApplication::quit);

    // Left-click on the tray icon toggles the lights.
    QObject::connect(&tray, &QSystemTrayIcon::activated, [&](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger) {
            setLights(!lightsOn);
        }
    });

    tray.setContextMenu(&menu);
    actOn->setEnabled(!lightsOn);
    actOff->setEnabled(lightsOn);

    return app.exec();
}

// SPDX-License-Identifier: MIT
#include <QApplication>
#include <QCheckBox>
#include <QCoreApplication>
#include <QFile>
#include <QFileSystemWatcher>
#include <QGroupBox>
#include <QMessageBox>
#include <QLabel>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScopedPointer>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include "../fancurvewidget.h"
#include "../fantab.h"
#include "../ledtab.h"
#include "../mainwindow.h"
#include "../settingstab.h"
#include "../startup.h"
#include "../toggleswitch.h"
#include "../../sudohelper.h"

namespace {

// Local fake CLI + sudo: records every invocation and reports success without
// touching hardware or credentials. Status reads deliberately return no
// parseable bus line, so LedTab uses the shared-settings fallback.
class LedCliStub {
public:
    explicit LedCliStub(bool ok = true, const QString &statusLine = QString()) {
        m_dir.reset(new QTemporaryDir);
        m_log = m_dir->filePath(QStringLiteral("calls.log"));

        QString result = ok ? QStringLiteral("echo 'superio led set ok'\nexit 0\n")
                            : QStringLiteral("echo 'simulated apply failure' >&2\nexit 1\n");
        if (ok && !statusLine.isEmpty()) {
            result.prepend(QStringLiteral("echo '%1'\n").arg(statusLine));
        }

        const QString cli = m_dir->filePath(QStringLiteral("msi-gc"));
        writeScript(cli, QStringLiteral(
            "#!/bin/sh\n"
            "echo \"$*\" >> '%1'\n"
            "%2").arg(m_log, result));

        const QString sudo = m_dir->filePath(QStringLiteral("sudo"));
        writeScript(sudo, QStringLiteral(
            "#!/bin/sh\n"
            "echo \"sudo $*\" >> '%1'\n"
            "%2").arg(m_log, result));

        m_oldBin = qgetenv("MSI_GC_BIN");
        m_oldAuth = qgetenv("MSI_GC_DEV_AUTH");
        m_oldPath = qgetenv("PATH");
        qputenv("MSI_GC_BIN", cli.toUtf8());
        qputenv("MSI_GC_DEV_AUTH", "/dev/null");
        qputenv("PATH", (m_dir->path() + QLatin1Char(':') + QString::fromLocal8Bit(m_oldPath)).toUtf8());
    }

    ~LedCliStub() {
        qputenv("MSI_GC_BIN", m_oldBin);
        qputenv("MSI_GC_DEV_AUTH", m_oldAuth);
        qputenv("PATH", m_oldPath);
    }

    QString calls() const {
        QFile f(m_log);
        if (!f.open(QIODevice::ReadOnly)) return QString();
        return QString::fromUtf8(f.readAll());
    }

private:
    static void writeScript(const QString &path, const QString &body) {
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(body.toUtf8());
            f.close();
            f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        }
    }

    QScopedPointer<QTemporaryDir> m_dir;
    QString m_log;
    QByteArray m_oldBin;
    QByteArray m_oldAuth;
    QByteArray m_oldPath;
};

// Fake dev-auth script and sudo. Counts how often the cached password is
// fetched from the script; two CLI writes must need only one --get call.
class DevAuthStub {
public:
    DevAuthStub() {
        m_dir.reset(new QTemporaryDir);
        m_log = m_dir->filePath(QStringLiteral("auth.log"));
        const QString script = m_dir->filePath(QStringLiteral("dev-auth.sh"));
        writeScript(script, QStringLiteral(
            "#!/bin/sh\n"
            "echo \"$*\" >> '%1'\n"
            "if [ \"$1\" = \"--get\" ]; then echo pass123; fi\n"
            "exit 0\n").arg(m_log));
        const QString sudo = m_dir->filePath(QStringLiteral("sudo"));
        writeScript(sudo, QStringLiteral(
            "#!/bin/sh\n"
            "echo \"sudo $*\" >> '%1'\n"
            "exit 0\n").arg(m_log));

        m_oldAuth = qgetenv("MSI_GC_DEV_AUTH");
        m_oldPath = qgetenv("PATH");
        m_oldTrace = qgetenv("MSI_GC_TRACE");
        qputenv("MSI_GC_DEV_AUTH", script.toUtf8());
        qputenv("PATH", (m_dir->path() + QLatin1Char(':') + QString::fromLocal8Bit(m_oldPath)).toUtf8());
        qputenv("MSI_GC_TRACE", "/dev/null");
    }

    ~DevAuthStub() {
        qputenv("MSI_GC_DEV_AUTH", m_oldAuth);
        qputenv("PATH", m_oldPath);
        if (m_oldTrace.isEmpty()) qunsetenv("MSI_GC_TRACE");
        else qputenv("MSI_GC_TRACE", m_oldTrace);
    }

    int getCount() const {
        QFile f(m_log);
        if (!f.open(QIODevice::ReadOnly)) return 0;
        return QString::fromUtf8(f.readAll()).count(QStringLiteral("--get"));
    }

private:
    static void writeScript(const QString &path, const QString &body) {
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) {
            f.write(body.toUtf8());
            f.close();
            f.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
        }
    }

    QScopedPointer<QTemporaryDir> m_dir;
    QString m_log;
    QByteArray m_oldAuth;
    QByteArray m_oldPath;
    QByteArray m_oldTrace;
};

// Mutable credential store: external --setup writes a new password under the
// same script path. Fake sudo rejects anything but the current expected one.
class MutableAuthStub {
public:
    MutableAuthStub() {
        m_dir.reset(new QTemporaryDir);
        m_log = m_dir->filePath(QStringLiteral("auth.log"));
        m_passwordFile = m_dir->filePath(QStringLiteral("password"));
        m_expectedFile = m_dir->filePath(QStringLiteral("expected"));
        const QString script = m_dir->filePath(QStringLiteral("dev-auth.sh"));
        writeFile(script, QStringLiteral(
            "#!/bin/sh\n"
            "echo \"$*\" >> '%1'\n"
            "if [ \"$1\" = \"--get\" ]; then cat '%2'; fi\n"
            "if [ \"$1\" = \"--clear\" ]; then echo clear-called >> '%1'; fi\n"
            "exit 0\n").arg(m_log, m_passwordFile));
        const QString sudo = m_dir->filePath(QStringLiteral("sudo"));
        writeFile(sudo, QStringLiteral(
            "#!/bin/sh\n"
            "read -r pass || true\n"
            "echo \"sudo:$pass:$*\" >> '%1'\n"
            "expected=$(cat '%2')\n"
            "if [ \"$pass\" = \"$expected\" ]; then echo 'ok'; exit 0; fi\n"
            "echo 'sudo: incorrect password' >&2\n"
            "exit 1\n").arg(m_log, m_expectedFile));
        setPermissions(script);
        setPermissions(sudo);

        m_oldAuth = qgetenv("MSI_GC_DEV_AUTH");
        m_oldPath = qgetenv("PATH");
        m_oldTrace = qgetenv("MSI_GC_TRACE");
        qputenv("MSI_GC_DEV_AUTH", script.toUtf8());
        qputenv("PATH", (m_dir->path() + QLatin1Char(':') + QString::fromLocal8Bit(m_oldPath)).toUtf8());
        qputenv("MSI_GC_TRACE", "/dev/null");
        setStoredPassword(QStringLiteral("pass1"));
        setExpectedPassword(QStringLiteral("pass1"));
    }

    ~MutableAuthStub() {
        qputenv("MSI_GC_DEV_AUTH", m_oldAuth);
        qputenv("PATH", m_oldPath);
        if (m_oldTrace.isEmpty()) qunsetenv("MSI_GC_TRACE");
        else qputenv("MSI_GC_TRACE", m_oldTrace);
    }

    void setStoredPassword(const QString &value) { writeFile(m_passwordFile, value + QLatin1Char('\n')); }
    void setExpectedPassword(const QString &value) { writeFile(m_expectedFile, value + QLatin1Char('\n')); }

    QString log() const {
        QFile f(m_log);
        if (!f.open(QIODevice::ReadOnly)) return QString();
        return QString::fromUtf8(f.readAll());
    }

private:
    static void writeFile(const QString &path, const QString &body) {
        QFile f(path);
        if (f.open(QIODevice::WriteOnly)) f.write(body.toUtf8());
    }
    static void setPermissions(const QString &path) {
        QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    }

    QScopedPointer<QTemporaryDir> m_dir;
    QString m_log;
    QString m_passwordFile;
    QString m_expectedFile;
    QByteArray m_oldAuth;
    QByteArray m_oldPath;
    QByteArray m_oldTrace;
};

} // namespace

class TestGui : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        m_oldConfigHome = qgetenv("XDG_CONFIG_HOME");
        m_configDir.reset(new QTemporaryDir);
        QVERIFY(m_configDir->isValid());
        qputenv("XDG_CONFIG_HOME", m_configDir->path().toUtf8());
    }

    void cleanupTestCase() {
        if (m_oldConfigHome.isEmpty()) qunsetenv("XDG_CONFIG_HOME");
        else qputenv("XDG_CONFIG_HOME", m_oldConfigHome);
    }

    void testConfigMigration() {
        QSettings legacy(QStringLiteral("msi-gc-linux"),
                         QStringLiteral("MSI Gaming Center (Linux)"));
        legacy.setValue(QStringLiteral("logs/enabled"), true);
        legacy.setValue(QStringLiteral("start/applyFan"), false);
        legacy.setValue(QStringLiteral("led/fav/count"), 1);
        legacy.setValue(QStringLiteral("led/fav/0/name"), QStringLiteral("Favorite 1"));
        legacy.setValue(QStringLiteral("led/fav/0/color"), QStringLiteral("#ffff00"));
        legacy.setValue(QStringLiteral("led/lastRgb"), QStringLiteral("#ff0000"));
        legacy.sync();

        msigcMigrateLegacySettings();

        QSettings unified = msigcAppSettings();
        QVERIFY(unified.value(QStringLiteral("logs/enabled")).toBool());
        QVERIFY(!unified.value(QStringLiteral("start/applyFan")).toBool());
        QCOMPARE(unified.value(QStringLiteral("led/fav/count")).toInt(), 1);
        QCOMPARE(unified.value(QStringLiteral("led/fav/0/name")).toString(),
                 QStringLiteral("Favorite 1"));
        QCOMPARE(unified.value(QStringLiteral("led/fav/0/color")).toString(),
                 QStringLiteral("#ffff00"));
        QCOMPARE(unified.value(QStringLiteral("led/lastRgb")).toString(),
                 QStringLiteral("#ff0000"));
        QCOMPARE(unified.value(QStringLiteral("general/configVersion")).toInt(), 1);

        unified.setValue(QStringLiteral("start/applyFan"), true);
        unified.sync();
        msigcMigrateLegacySettings();
        QVERIFY(msigcAppSettings().value(QStringLiteral("start/applyFan")).toBool());
        QVERIFY(QFile::exists(legacy.fileName()));
    }

    void testHiddenStartFlag() {
        QVERIFY(msigcStartHiddenRequested({QStringLiteral("msi-gc-gui"),
                                           QStringLiteral("--start-hidden")}));
        QVERIFY(!msigcStartHiddenRequested({QStringLiteral("msi-gc-gui")}));
        QVERIFY(!msigcStartHiddenRequested({QStringLiteral("msi-gc-gui"),
                                            QStringLiteral("--smoke")}));
    }

    void testStartupSocketName() {
        const QString name = msigcStartupSocketName();
        QVERIFY(!name.isEmpty());
#ifdef Q_OS_UNIX
        QVERIFY(name.startsWith(QStringLiteral("msi-gc-gui-")));
#else
        QCOMPARE(name, QStringLiteral("msi-gc-gui"));
#endif
    }

    void testNotifyRunningInstance() {
        const QString name = msigcStartupSocketName() + QStringLiteral("-test");
        QLocalServer server;
        QLocalServer::removeServer(name);
        QVERIFY(server.listen(name));
        QSignalSpy connections(&server, &QLocalServer::newConnection);
        QVERIFY(connections.isValid());

        QVERIFY(msigcNotifyRunningInstance(name));
        QTRY_COMPARE(connections.count(), 1);
        while (QLocalSocket *client = server.nextPendingConnection()) {
            client->deleteLater();
        }
        QVERIFY(!msigcNotifyRunningInstance(name + QStringLiteral("-absent")));
    }

    void testWindowRevealDecision() {
        QVERIFY(msigcIsApplyFailure(QStringLiteral("error: denied")));
        QVERIFY(!msigcIsApplyFailure(QStringLiteral("apply ok")));
        QVERIFY(!msigcShouldRevealWindow(true, {QStringLiteral("apply ok")}));
        QVERIFY(msigcShouldRevealWindow(true, {QStringLiteral("error: denied")}));
        QVERIFY(msigcShouldRevealWindow(false, {QStringLiteral("apply ok")}));
    }

    void testUnifiedConfigKeys() {
        {
            QSettings s = msigcAppSettings();
            s.setValue(QStringLiteral("logs/enabled"), true);
            s.setValue(QStringLiteral("start/applyFan"), false);
            s.sync();
        }
        SettingsTab tab;
        QCheckBox *logs = nullptr;
        for (QCheckBox *box : tab.findChildren<QCheckBox *>()) {
            if (box->text().contains(QStringLiteral("Enable logs"))) logs = box;
        }
        QVERIFY(logs != nullptr);
        QVERIFY(logs->isChecked());
        auto *fanBox = tab.findChild<QCheckBox *>(QStringLiteral("applyFanOnStart"));
        QVERIFY(fanBox != nullptr);
        QVERIFY(!fanBox->isChecked());

        MainWindow w;
        QVERIFY(w.fanTab()->findChild<QPlainTextEdit *>() != nullptr);
    }

    void testStartupApplyFailureLogging() {
        const QByteArray oldCache = qgetenv("XDG_CACHE_HOME");
        const QString cacheDir = m_configDir->path() + QStringLiteral("/cache");
        qputenv("XDG_CACHE_HOME", cacheDir.toUtf8());
        const QString logPath = cacheDir + QStringLiteral("/msi-gc/startup-apply.log");
        QFile::remove(logPath);

        QVERIFY(msigcLogStartupApplyFailure(QStringLiteral("error: denied")));
        QVERIFY(QFile::exists(logPath));
        QFile log(logPath);
        QVERIFY(log.open(QIODevice::ReadOnly));
        QVERIFY(log.readAll().contains("error: denied"));

        if (oldCache.isEmpty()) qunsetenv("XDG_CACHE_HOME");
        else qputenv("XDG_CACHE_HOME", oldCache);
    }

    // --- ToggleSwitch Tests ---
    void testToggleSwitchDefaults() {
        ToggleSwitch sw;
        QVERIFY(sw.isCheckable());
        QVERIFY(!sw.isChecked());
        QCOMPARE(sw.sizeHint(), QSize(40, 20));
    }

    void testToggleSwitchSignals() {
        ToggleSwitch sw;
        QSignalSpy spy(&sw, &QAbstractButton::toggled);
        QVERIFY(spy.isValid());

        sw.setChecked(true);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.takeFirst().at(0).toBool(), true);

        sw.setChecked(false);
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.takeFirst().at(0).toBool(), false);

        // Blocking signals
        bool blocked = sw.blockSignals(true);
        sw.setChecked(true);
        QCOMPARE(spy.count(), 0);
        sw.blockSignals(blocked);
    }

    // --- FanCurveWidget Tests ---
    void testFanCurveDefaults() {
        FanCurveWidget w;
        const auto &pts = w.points();
        QVERIFY(!pts.isEmpty());
        // Verify points are monotonically non-decreasing in temp and duty
        for (int i = 1; i < pts.size(); ++i) {
            QVERIFY(pts[i].temp >= pts[i - 1].temp);
            QVERIFY(pts[i].temp >= 0 && pts[i].temp <= 100);
            QVERIFY(pts[i].duty >= 0 && pts[i].duty <= 100);
        }
    }

    void testFanCurvePresets() {
        FanCurveWidget w;

        // Full speed preset
        w.setPresetFullSpeed();
        for (const auto &pt : w.points()) {
            QCOMPARE(pt.duty, 100);
        }

        // Silent preset
        w.setPresetSilent();
        const auto silentPts = w.points();
        QVERIFY(!silentPts.isEmpty());
        QVERIFY(silentPts.first().duty <= 30);

        // Performance preset
        w.setPresetPerformance();
        const auto perfPts = w.points();
        QVERIFY(!perfPts.isEmpty());
        QVERIFY(perfPts.first().duty >= silentPts.first().duty);

        // Balanced preset
        w.setPresetBalanced();
        QVERIFY(!w.points().isEmpty());

        // OEM presets
        w.setPresetOemGaming();
        QVERIFY(!w.points().isEmpty());
        w.setPresetOemSilent();
        QVERIFY(!w.points().isEmpty());
    }

    void testFanCurveInterpolation() {
        FanCurveWidget w;
        QVector<CurvePoint> testPoints = {
            {20, 10},
            {40, 30},
            {60, 50},
            {80, 80},
            {100, 100}
        };
        w.setPoints(testPoints);

        // Boundary clamping
        QCOMPARE(w.dutyForTemp(10), 10);
        QCOMPARE(w.dutyForTemp(110), 100);

        // Exact points
        QCOMPARE(w.dutyForTemp(20), 10);
        QCOMPARE(w.dutyForTemp(40), 30);
        QCOMPARE(w.dutyForTemp(60), 50);

        // Linear interpolation midpoints
        QCOMPARE(w.dutyForTemp(30), 20); // (10 + 30) / 2
        QCOMPARE(w.dutyForTemp(50), 40); // (30 + 50) / 2
        QCOMPARE(w.dutyForTemp(70), 65); // (50 + 80) / 2
    }

    void testPointsStringRoundtrip() {
        FanCurveWidget w;
        QString original = QStringLiteral("20:10,40:30,60:50,80:80,100:100");
        QVERIFY(w.fromPointsString(original));
        QCOMPARE(w.toPointsString(), original);

        // Invalid string rejection
        QVERIFY(!w.fromPointsString(QStringLiteral("invalid:string")));
        QVERIFY(!w.fromPointsString(QStringLiteral("")));
    }

    void testLiveTempClampAndHide() {
        FanCurveWidget w;
        w.setLiveTemp(-1);
        QCOMPARE(w.liveTemp(), -1);
        w.setLiveTemp(200);
        QCOMPARE(w.liveTemp(), 100);
        w.setLiveTemp(42);
        QCOMPARE(w.liveTemp(), 42);
    }

    void testCurveLineDoubleClickAddsPoint() {
        FanCurveWidget w;
        w.resize(480, 280);
        w.setPoints({{30, 20}, {70, 70}});

        QTest::mouseDClick(&w, Qt::LeftButton, Qt::NoModifier, QPoint(253, 145));

        QCOMPARE(w.points().size(), 3);
        QCOMPARE(w.points().at(1).temp, 50);
        QCOMPARE(w.points().at(1).duty, 45);
    }

    void testDoubleClickNearExistingPointAddsPoint() {
        FanCurveWidget w;
        w.resize(480, 280);
        w.setPoints({{30, 20}, {70, 70}});

        QTest::mouseDClick(&w, Qt::LeftButton, Qt::NoModifier, QPoint(180, 200));

        QCOMPARE(w.points().size(), 3);
        QCOMPARE(w.points().at(1).temp, 33);
        QCOMPARE(w.points().at(1).duty, 20);
    }

    void testSingleClickDoesNotAddPoint() {
        FanCurveWidget w;
        w.resize(480, 280);
        w.setPoints({{30, 20}, {70, 70}});

        QTest::mouseClick(&w, Qt::LeftButton, Qt::NoModifier, QPoint(253, 145));

        QCOMPARE(w.points().size(), 2);
    }

    void testDoubleClickAwayFromCurveDoesNotAddPoint() {
        FanCurveWidget w;
        w.resize(480, 280);
        w.setPoints({{30, 20}, {70, 70}});

        QTest::mouseDClick(&w, Qt::LeftButton, Qt::NoModifier, QPoint(240, 40));

        QCOMPARE(w.points().size(), 2);
    }

    void testLineDoubleClickRespectsPointLimit() {
        FanCurveWidget w;
        w.resize(480, 280);
        w.setPresetBalanced();

        bool infoShown = false;
        QTimer::singleShot(0, [&infoShown]() {
            QWidget *modal = QApplication::activeModalWidget();
            if (modal) {
                infoShown = true;
                modal->close();
            }
        });

        QTest::mouseDClick(&w, Qt::LeftButton, Qt::NoModifier, QPoint(284, 150));

        QCOMPARE(w.points().size(), 7);
        QVERIFY(infoShown);
    }

    void testCurveChangeStartsApplyTimer() {
        FanTab tab;
        auto *timer = tab.findChild<QTimer *>();
        QVERIFY(timer);
        QVERIFY(!timer->isActive());

        tab.curveWidget()->setPresetSilent();

        QVERIFY(timer->isActive());
        QCOMPARE(timer->interval(), 200);
        timer->stop();
    }

    void testCurveHitTestDistance() {
        class CurveHitProbe : public FanCurveWidget {
        public:
            using FanCurveWidget::curveHitTest;
            using FanCurveWidget::toWidgetPos;
        };

        CurveHitProbe w;
        w.resize(480, 280);
        w.setPoints({{30, 20}, {70, 70}});

        QCOMPARE(w.curveHitTest(w.toWidgetPos(50, 45)), 0);
        QCOMPARE(w.curveHitTest(QPointF(240, 40)), -1);
    }

    void testCpuTempFromSensorsJson() {
        const QByteArray withPackage = R"([
            {"name":"acpitz","temps":[{"label":"temp1","celsius":28.0}]},
            {"name":"nvme","temps":[{"label":"Composite","celsius":45.85}]},
            {"name":"coretemp","temps":[{"label":"Core 0","celsius":60.0},
                                        {"label":"Core 1","celsius":62.0},
                                        {"label":"Package id 0","celsius":61.0}]}
        ])";
        QCOMPARE(FanTab::cpuTempFromSensorsJson(withPackage), 61);

        const QByteArray coresOnly = R"([
            {"name":"coretemp","temps":[{"label":"Core 0","celsius":60.0},
                                        {"label":"Core 1","celsius":62.0}]}
        ])";
        QCOMPARE(FanTab::cpuTempFromSensorsJson(coresOnly), 62);
        QCOMPARE(FanTab::cpuTempFromSensorsJson(QByteArray("not json")), -1);
    }

    void testFanFromTachJson() {
        const QByteArray tach = R"([
            {"channel":0,"count":800,"rpm":0,"pwm":0,"duty_percent":0},
            {"channel":1,"count":839,"rpm":1609,"pwm":51,"duty_percent":20}
        ])";
        QCOMPARE(FanTab::fanFromTachJson(tach), qMakePair(1609, 20));
        QCOMPARE(FanTab::fanFromTachJson(QByteArray("not json")), qMakePair(-1, -1));
    }

    void testPrivilegedInvocationIsNonInteractive() {
        const QByteArray oldBin = qgetenv("MSI_GC_BIN");
        const QByteArray oldAuth = qgetenv("MSI_GC_DEV_AUTH");
        qputenv("MSI_GC_BIN", "/usr/bin/true");
        qputenv("MSI_GC_DEV_AUTH", "/bin/true");

        QString program;
        QStringList args;
        QString stdinData;
        FanTab::privilegedInvocation({QStringLiteral("fan"), QStringLiteral("tach"), QStringLiteral("--json")},
                                     program, args, stdinData);

        QCOMPARE(program, QStringLiteral("sudo"));
        QVERIFY(args.contains(QStringLiteral("-n")));
        QVERIFY(!args.contains(QStringLiteral("-S")));
        QVERIFY(stdinData.isEmpty());
        QVERIFY(args.contains(QStringLiteral("fan")));
        QVERIFY(args.contains(QStringLiteral("--json")));

        qputenv("MSI_GC_BIN", oldBin);
        qputenv("MSI_GC_DEV_AUTH", oldAuth);
    }

    void testAuthorizationErrorIsDetected() {
        QVERIFY(FanTab::isAuthorizationError(QStringLiteral("error: authorization required (run ./run.sh --auth-setup)")));
        QVERIFY(FanTab::isAuthorizationError(QStringLiteral("sudo: a password is required")));
        QVERIFY(FanTab::isAuthorizationError(QStringLiteral("fan tach failed: refused: /dev/port needs root")));
        QVERIFY(!FanTab::isAuthorizationError(QStringLiteral("fan tach (bank 1, read-only):")));
    }

    void testAddAndRemovePoints() {
        FanCurveWidget w;
        QVector<CurvePoint> testPoints = {
            {30, 20},
            {70, 70}
        };
        w.setPoints(testPoints);
        QCOMPARE(w.points().size(), 2);

        // Add a point in between
        w.addPointAt(50, 45);
        QCOMPARE(w.points().size(), 3);
        QCOMPARE(w.points().at(1).temp, 50);
        QCOMPARE(w.points().at(1).duty, 45);

        // Remove point near 50
        w.removePointNear(50);
        QCOMPARE(w.points().size(), 2);
        QCOMPARE(w.points().at(0).temp, 30);
        QCOMPARE(w.points().at(1).temp, 70);
    }

    // --- LedTab Tests ---
    void testLedSwatchMatchesHex() {
        LedTab tab;
        auto *swatch = tab.findChild<QLabel *>(QStringLiteral("ledSwatch"));
        auto *hex = tab.findChild<QLabel *>(QStringLiteral("ledHex"));
        QVERIFY(swatch != nullptr);
        QVERIFY(hex != nullptr);
        QVERIFY(swatch->styleSheet().contains(hex->text(), Qt::CaseInsensitive));
    }

    void testLedDiagnosticsCreatedOnlyWhenLogsEnabled() {
        LedTab tab;
        QVERIFY(tab.findChild<QGroupBox *>(QStringLiteral("diagnostics")) == nullptr);
        QVERIFY(tab.findChild<QPlainTextEdit *>() == nullptr);

        tab.setLogsVisible(true);
        auto *diag = tab.findChild<QGroupBox *>(QStringLiteral("diagnostics"));
        QVERIFY(diag != nullptr);
        QVERIFY(!diag->isHidden());

        auto *view = diag->findChild<QPlainTextEdit *>();
        QVERIFY(view != nullptr);
        QVERIFY(view->maximumHeight() > 0);
        QVERIFY(view->maximumHeight() <= 120);

        tab.setLogsVisible(false);
        QVERIFY(diag->isHidden());
    }

    void testLedLogViewBoundsStoredLines() {
        LedCliStub stub;
        LedTab tab;
        tab.setLogsVisible(true);
        auto *view = tab.findChild<QPlainTextEdit *>();
        QVERIFY(view != nullptr);
        for (int i = 0; i < 300; ++i) view->appendPlainText(QString::number(i));
        QVERIFY2(view->document()->blockCount() <= 200,
                 qPrintable(QStringLiteral("blocks=%1").arg(view->document()->blockCount())));
    }

    void testLedRefreshWorksWithLogsDisabled() {
        LedCliStub stub;
        LedTab tab;
        QVERIFY(tab.findChild<QPlainTextEdit *>() == nullptr);
        tab.refresh();
        QVERIFY(tab.findChild<QPlainTextEdit *>() == nullptr);
    }

    void testLedEffectButtonsContract() {
        LedTab tab;
        for (int mode = 0; mode < 3; ++mode) {
            QPushButton *btn = tab.effectButton(mode);
            QVERIFY(btn != nullptr);
            QVERIFY(btn->isCheckable());
        }
        tab.setEffectMode(1);
        QCOMPARE(tab.currentMode(), 1);
        QVERIFY(tab.effectButton(1)->isChecked());
    }

    void testLedPowerToggleCancelsPendingApply() {
        const bool oldRgbOn = msigcLedRgbOn(true);
        msigcSetLedRgbOn(true);
        {
            LedCliStub stub;
            LedTab tab;

            tab.effectButton(1)->click(); // Rainbow starts the 200 ms debounce
            tab.rgbToggle()->click();     // power off must cancel the pending write

            QTest::qWait(350);
            const QString calls = stub.calls();
            QVERIFY(calls.contains(QStringLiteral("led off")));
            QVERIFY(!calls.contains(QStringLiteral("led set")));
        }
        msigcSetLedRgbOn(oldRgbOn);
    }

    void testLedExternalSyncRefreshesDedupKey() {
        const QString oldRgb = msigcLedLastRgb();
        const int oldMode = msigcLedLastMode();
        msigcSetLedLast(QStringLiteral("#400000"), 0);
        {
            LedCliStub stub;
            LedTab tab;
            QTest::qWait(50); // let the constructor's file-watcher sync settle

            QPushButton *red = nullptr;
            for (QPushButton *btn : tab.findChildren<QPushButton *>()) {
                if (btn->accessibleName() == QStringLiteral("Red")) {
                    red = btn;
                    break;
                }
            }
            QVERIFY(red != nullptr);

            red->click();
            QTest::qWait(350);
            QVERIFY(stub.calls().contains(QStringLiteral("--rgb=ff0000")));

            msigcSetLedLast(QStringLiteral("#00ff00"), 0); // external actor
            tab.syncFromExternalState();
            auto *hex = tab.findChild<QLabel *>(QStringLiteral("ledHex"));
            QCOMPARE(hex->text(), QStringLiteral("#00ff00"));
            QTest::qWait(50);

            const int before = stub.calls().count(QStringLiteral("led set"));
            red->click();
            QTest::qWait(350);
            QCOMPARE(stub.calls().count(QStringLiteral("led set")), before + 1);
        }
        msigcSetLedLast(oldRgb, oldMode);
    }

    void testLedStatusSyncDoesNotLoopOnOwnWrites() {
        const QString oldRgb = msigcLedLastRgb();
        const int oldMode = msigcLedLastMode();
        const bool oldRgbOn = msigcLedRgbOn();
        const bool oldHddOn = msigcLedHddOn();
        {
            LedCliStub stub(true, QStringLiteral(
                "bus=superio rgb_on=true mode=0 rgb=400000 hdd_on=false reg0=0xaa reg22=0x00"));
            LedTab tab;
            QTest::qWait(1000);
            const int calls = stub.calls().count(QStringLiteral("led status"));
            QVERIFY2(calls <= 3, qPrintable(QStringLiteral("status calls=%1").arg(calls)));
        }
        msigcSetLedLast(oldRgb, oldMode);
        msigcSetLedRgbOn(oldRgbOn);
        msigcSetLedHddOn(oldHddOn);
    }

    void testLedExternalConfigChangeReachesTabThroughWatcher() {
        const QString oldRgb = msigcLedLastRgb();
        const int oldMode = msigcLedLastMode();
        msigcSetLedLast(QStringLiteral("#400000"), 0);
        {
            LedCliStub stub; // fallback status reads shared settings
            LedTab tab;
            QTest::qWait(100);
            msigcSetLedLast(QStringLiteral("#00ff00"), 0);
            QTest::qWait(300);
            auto *hex = tab.findChild<QLabel *>(QStringLiteral("ledHex"));
            QVERIFY(hex != nullptr);
            QCOMPARE(hex->text(), QStringLiteral("#00ff00"));
        }
        msigcSetLedLast(oldRgb, oldMode);
    }

    // --- SudoHelper Tests ---
    void testNormalizeLedRgb() {
        QCOMPARE(msigcNormalizeLedRgb(QStringLiteral("#112233")), QStringLiteral("#112233"));
        QCOMPARE(msigcNormalizeLedRgb(QStringLiteral("112233")), QStringLiteral("#112233"));
        QCOMPARE(msigcNormalizeLedRgb(QStringLiteral("#AABBCC")), QStringLiteral("#aabbcc"));
        QCOMPARE(msigcNormalizeLedRgb(QStringLiteral("AABBCC")), QStringLiteral("#aabbcc"));
        QCOMPARE(msigcNormalizeLedRgb(QStringLiteral("  #ff00ff  ")), QStringLiteral("#ff00ff"));

        // Invalid hex
        QVERIFY(msigcNormalizeLedRgb(QStringLiteral("")).isEmpty());
        QVERIFY(msigcNormalizeLedRgb(QStringLiteral("#123")).isEmpty());
        QVERIFY(msigcNormalizeLedRgb(QStringLiteral("#GGGGGG")).isEmpty());
        QVERIFY(msigcNormalizeLedRgb(QStringLiteral("1234567")).isEmpty());
    }

    void testSharedLedSettingsRoundtrip() {
        const QString origRgb = msigcLedLastRgb();
        const int origMode = msigcLedLastMode();
        const bool origRgbOn = msigcLedRgbOn();
        const bool origHddOn = msigcLedHddOn();

        msigcSetLedLast(QStringLiteral("#334455"), 2);
        QCOMPARE(msigcLedLastRgb(), QStringLiteral("#334455"));
        QCOMPARE(msigcLedLastMode(), 2);

        msigcSetLedRgbOn(false);
        QVERIFY(!msigcLedRgbOn(true));
        msigcSetLedRgbOn(true);
        QVERIFY(msigcLedRgbOn(false));

        msigcSetLedHddOn(false);
        QVERIFY(!msigcLedHddOn(true));
        msigcSetLedHddOn(true);
        QVERIFY(msigcLedHddOn(false));

        // Restore original
        msigcSetLedLast(origRgb, origMode);
        msigcSetLedRgbOn(origRgbOn);
        msigcSetLedHddOn(origHddOn);
    }

    void testUnchangedLedSettingsDoNotRewriteSharedConfig() {
        const bool oldRgbOn = msigcLedRgbOn();
        msigcSetLedRgbOn(true);
        QFileSystemWatcher watcher;
        watcher.addPath(msigcSharedLedConfigPath());
        QSignalSpy spy(&watcher, &QFileSystemWatcher::fileChanged);
        msigcSetLedRgbOn(true);
        QTest::qWait(200);
        QCOMPARE(spy.count(), 0);
        msigcSetLedRgbOn(oldRgbOn);
    }

    void testCachedPasswordIsReadOncePerSession() {
        DevAuthStub auth;
        const QByteArray oldBin = qgetenv("MSI_GC_BIN");
        qputenv("MSI_GC_BIN", "/bin/true");
        msigcRunSudoCli({QStringLiteral("led"), QStringLiteral("status")});
        msigcRunSudoCli({QStringLiteral("led"), QStringLiteral("status")});
        if (oldBin.isEmpty()) qunsetenv("MSI_GC_BIN");
        else qputenv("MSI_GC_BIN", oldBin);
        QCOMPARE(auth.getCount(), 1);
    }

    void testStalePasswordRefreshesAfterCredentialChange() {
        MutableAuthStub auth;
        const QByteArray oldBin = qgetenv("MSI_GC_BIN");
        qputenv("MSI_GC_BIN", "/bin/true");
        const QStringList args{QStringLiteral("led"), QStringLiteral("status")};

        const QString first = msigcRunSudoCli(args);
        auth.setStoredPassword(QStringLiteral("pass2"));
        auth.setExpectedPassword(QStringLiteral("pass2"));
        const QString second = msigcRunSudoCli(args);

        if (oldBin.isEmpty()) qunsetenv("MSI_GC_BIN");
        else qputenv("MSI_GC_BIN", oldBin);

        QVERIFY2(first.startsWith(QStringLiteral("ok")), qPrintable(first));
        QVERIFY2(second.startsWith(QStringLiteral("ok")), qPrintable(second));
        QVERIFY2(auth.log().contains(QStringLiteral("sudo:pass2:")), qPrintable(auth.log()));
        QVERIFY2(!auth.log().contains(QStringLiteral("clear-called")), qPrintable(auth.log()));
    }

    void testEmptyCredentialIsNotCached() {
        MutableAuthStub auth;
        auth.setStoredPassword(QString());
        QCOMPARE(msigcGetCachedPassword(), QString());
        auth.setStoredPassword(QStringLiteral("pass3"));
        QCOMPARE(msigcGetCachedPassword(), QStringLiteral("pass3"));
    }

    void testFanCurveSettingsRoundtrip() {
        const QString orig = msigcFanLastPoints();
        const QString curve = QStringLiteral("0:10,45:30,70:55,95:90");
        msigcSetFanLastPoints(curve);
        QCOMPARE(msigcFanLastPoints(), curve);

        msigcSetFanLastPoints(QStringLiteral("50:20,40:30")); // not ascending
        QCOMPARE(msigcFanLastPoints(), curve);
        msigcSetFanLastPoints(QStringLiteral("0:101,50:50")); // duty out of range
        QCOMPARE(msigcFanLastPoints(), curve);
        msigcSetFanLastPoints(QStringLiteral("0:10")); // single point
        QCOMPARE(msigcFanLastPoints(), curve);

        QSettings shared = msigcSharedLedSettings();
        shared.setValue(QStringLiteral("fan/lastPoints"), QStringLiteral("garbage"));
        shared.sync();
        QCOMPARE(msigcFanLastPoints(QStringLiteral("fallback")), QStringLiteral("fallback"));

        msigcSetFanLastPoints(orig); // empty string removes the key
    }

    void testFanTabRestoresSavedCurveWithoutApply() {
        const QString orig = msigcFanLastPoints();
        msigcSetFanLastPoints(QStringLiteral("0:10,50:50,95:90"));
        {
            LedCliStub stub;
            FanTab tab;
            QCOMPARE(tab.curveWidget()->toPointsString(), QStringLiteral("0:10,50:50,95:90"));
            QTest::qWait(350); // restore must not arm the 200 ms auto-apply
            QVERIFY(!stub.calls().contains(QStringLiteral("fan apply")));
        }
        msigcSetFanLastPoints(orig);
    }

    void testFanTabSavesCurveWhenApplyFails() {
        const QString orig = msigcFanLastPoints();
        msigcSetFanLastPoints(QString());
        {
            LedCliStub stub(false); // CLI exits 1, so the apply fails
            FanTab tab;
            tab.curveWidget()->setPresetSilent();
            QTRY_VERIFY_WITH_TIMEOUT(
                stub.calls().contains(QStringLiteral("fan apply")), 3000);
            auto *applyProc = tab.findChild<QProcess *>();
            QTRY_VERIFY_WITH_TIMEOUT(
                applyProc && applyProc->state() == QProcess::NotRunning, 3000);
            QCOMPARE(msigcFanLastPoints(),
                     QStringLiteral("0:0,40:0,55:15,65:25,75:45,85:65,95:100"));
            QVERIFY(stub.calls().contains(QStringLiteral("fan apply")));
        }
        msigcSetFanLastPoints(orig);
    }

    void testFanLogViewCreatedOnlyWhenEnabled() {
        LedCliStub stub;
        FanTab tab;
        QVERIFY(tab.findChild<QPlainTextEdit *>() == nullptr);

        tab.setLogsVisible(true);
        auto *view = tab.findChild<QPlainTextEdit *>();
        QVERIFY(view != nullptr);
        QVERIFY(!view->isHidden());
        QVERIFY(view->maximumHeight() > 0 && view->maximumHeight() <= 120);

        tab.setLogsVisible(false);
        QVERIFY(view->isHidden());
    }

    void testFanLogViewBoundsStoredLines() {
        LedCliStub stub;
        FanTab tab;
        tab.setLogsVisible(true);
        auto *view = tab.findChild<QPlainTextEdit *>();
        QVERIFY(view != nullptr);
        for (int i = 0; i < 300; ++i) view->appendPlainText(QString::number(i));
        QVERIFY2(view->document()->blockCount() <= 200,
                 qPrintable(QStringLiteral("blocks=%1").arg(view->document()->blockCount())));
    }

    void testFanActionsWorkWithLogsDisabled() {
        LedCliStub stub;
        FanTab tab;
        QVERIFY(tab.findChild<QPlainTextEdit *>() == nullptr);
        tab.refresh();
        tab.preview();
        tab.tach();
        QVERIFY(tab.findChild<QPlainTextEdit *>() == nullptr);
    }

    void testFanTabFlushPersistsBeforeDebounce() {
        const QString orig = msigcFanLastPoints();
        msigcSetFanLastPoints(QString());
        {
            LedCliStub stub;
            FanTab tab;
            // Quit with no edit must not invent a curve.
            QVERIFY(QMetaObject::invokeMethod(QCoreApplication::instance(),
                                              "aboutToQuit", Qt::DirectConnection));
            QVERIFY(msigcFanLastPoints().isEmpty());

            tab.curveWidget()->setPresetFullSpeed();
            QVERIFY(QMetaObject::invokeMethod(QCoreApplication::instance(),
                                              "aboutToQuit", Qt::DirectConnection));
            QCOMPARE(msigcFanLastPoints(),
                     QStringLiteral("0:100,20:100,40:100,60:100,75:100,85:100,95:100"));
        }
        msigcSetFanLastPoints(orig);
    }

    void testFanReplaySettingDefaultAndToggle() {
        QSettings s = msigcAppSettings();
        const QVariant orig = s.value(QStringLiteral("start/applyFan"));
        s.remove(QStringLiteral("start/applyFan"));
        {
            SettingsTab tab;
            auto *cb = tab.findChild<QCheckBox *>(QStringLiteral("applyFanOnStart"));
            QVERIFY(cb != nullptr);
            QVERIFY(cb->isChecked()); // default on
            cb->setChecked(false);
            QVERIFY(!s.value(QStringLiteral("start/applyFan"), true).toBool());
            cb->setChecked(true);
            QVERIFY(s.value(QStringLiteral("start/applyFan"), false).toBool());
        }
        if (orig.isValid()) s.setValue(QStringLiteral("start/applyFan"), orig);
        else s.remove(QStringLiteral("start/applyFan"));
    }

    void testMainWindowCreatesLedAndSettingsLazily() {
        MainWindow w;
        auto *tabs = w.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QCOMPARE(tabs->count(), 3);
        QCOMPARE(tabs->tabText(0), QStringLiteral("Fans"));
        QCOMPARE(tabs->tabText(1), QStringLiteral("LED"));
        QCOMPARE(tabs->tabText(2), QStringLiteral("Settings"));
        QVERIFY(w.findChild<LedTab *>() == nullptr);
        QVERIFY(w.findChild<SettingsTab *>() == nullptr);
        QVERIFY(w.fanTab() != nullptr);

        tabs->setCurrentIndex(1);
        LedTab *led = w.findChild<LedTab *>();
        QVERIFY(led != nullptr);
        QCOMPARE(tabs->widget(1), led);
        QCOMPARE(tabs->tabText(1), QStringLiteral("LED"));
        QCOMPARE(tabs->count(), 3);
        QVERIFY(w.findChild<SettingsTab *>() == nullptr);

        tabs->setCurrentIndex(2);
        SettingsTab *settings = w.findChild<SettingsTab *>();
        QVERIFY(settings != nullptr);
        QCOMPARE(tabs->widget(2), settings);
        QCOMPARE(tabs->tabText(2), QStringLiteral("Settings"));
        QCOMPARE(tabs->count(), 3);
        QCOMPARE(w.ledTab(), led);
        QCOMPARE(w.settingsTab(), settings);
    }

    void testMainWindowAccessorsCreateTabsOnDemand() {
        MainWindow w;
        auto *tabs = w.findChild<QTabWidget *>();
        QVERIFY(tabs != nullptr);
        QVERIFY(w.findChild<LedTab *>() == nullptr);
        LedTab *led = w.ledTab();
        QVERIFY(led != nullptr);
        QCOMPARE(w.findChild<LedTab *>(), led);
        QCOMPARE(tabs->widget(1), led);

        QVERIFY(w.findChild<SettingsTab *>() == nullptr);
        SettingsTab *settings = w.settingsTab();
        QVERIFY(settings != nullptr);
        QCOMPARE(w.findChild<SettingsTab *>(), settings);
        QCOMPARE(tabs->widget(2), settings);
        QCOMPARE(tabs->count(), 3);
    }

    void testMainWindowLogToggleReachesLazyLedTab() {
        QSettings s = msigcAppSettings();
        const QVariant orig = s.value(QStringLiteral("logs/enabled"));
        s.setValue(QStringLiteral("logs/enabled"), false);
        {
            MainWindow w;
            auto *tabs = w.findChild<QTabWidget *>();
            QVERIFY(tabs != nullptr);
            QVERIFY(w.fanTab()->findChild<QPlainTextEdit *>() == nullptr);

            tabs->setCurrentIndex(2);
            auto *settings = w.findChild<SettingsTab *>();
            QVERIFY(settings != nullptr);
            settings->setShowLogs(true);
            auto *fanView = w.fanTab()->findChild<QPlainTextEdit *>();
            QVERIFY(fanView != nullptr);
            QVERIFY(!fanView->isHidden());
            QVERIFY(w.findChild<LedTab *>() == nullptr);

            tabs->setCurrentIndex(1);
            auto *led = w.findChild<LedTab *>();
            QVERIFY(led != nullptr);
            auto *diagnostics = led->findChild<QGroupBox *>(QStringLiteral("diagnostics"));
            QVERIFY(diagnostics != nullptr);
            QVERIFY(!diagnostics->isHidden());
        }
        if (orig.isValid()) s.setValue(QStringLiteral("logs/enabled"), orig);
        else s.remove(QStringLiteral("logs/enabled"));
    }

    void testFanProcessesAreCreatedLazily() {
        FanTab tab;
        QVERIFY(tab.findChildren<QProcess *>().isEmpty());
    }

private:
    QScopedPointer<QTemporaryDir> m_configDir;
    QByteArray m_oldConfigHome;
};

QTEST_MAIN(TestGui)
#include "tst_gui.moc"

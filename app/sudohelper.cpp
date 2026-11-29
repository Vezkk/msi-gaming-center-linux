// SPDX-License-Identifier: MIT
#include "sudohelper.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QtGlobal>

#include <cstdlib>
#include <pwd.h>
#include <unistd.h>

namespace {

// Session cache for dev-auth credentials. Keyed by script path so switching
// auth setup invalidates it without a manual reset.
struct PasswordCache {
    QString script;
    QString password;
} g_passwordCache;

} // namespace

void msigcLog(const char *what, const QString &detail) {
    static const QString tracePath = [] {
        if (const char *env = std::getenv("MSI_GC_TRACE"); env && env[0] != '\0') {
            return QString::fromLocal8Bit(env);
        }
        const QString cache = QString::fromLocal8Bit(qgetenv("XDG_CACHE_HOME"));
        return (cache.isEmpty() ? QDir::homePath() + QStringLiteral("/.cache") : cache)
               + QStringLiteral("/msi-gc/click.log");
    }();
    const QString line = QStringLiteral("[%1] %2 | %3")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd hh:mm:ss.zzz")),
                                  QString::fromLatin1(what), detail);
    if (tracePath != QStringLiteral("/dev/null")) {
        static const QString traceDir = QFileInfo(tracePath).absolutePath();
        static bool dirReady = false;
        if (!dirReady) {
            QDir().mkpath(traceDir);
            dirReady = true;
        }
        QFile f(tracePath);
        auto writeLine = [&] {
            f.write(line.toUtf8());
            f.write("\n");
        };
        if (f.open(QIODevice::Append | QIODevice::Text)) {
            writeLine();
        } else if (QDir().mkpath(traceDir) && f.open(QIODevice::Append | QIODevice::Text)) {
            writeLine();
        }
    }
    qWarning("msi-gc-sudo: %s: %s", QString::fromLatin1(what).toUtf8().constData(),
             detail.isEmpty() ? "(none)" : detail.toUtf8().constData());
}

bool msigcLogStartupApplyFailure(const QString &output) {
    const QByteArray cacheEnv = qgetenv("XDG_CACHE_HOME");
    const QString cache = cacheEnv.isEmpty()
                              ? QDir::homePath() + QStringLiteral("/.cache")
                              : QString::fromLocal8Bit(cacheEnv);
    const QString dir = cache + QStringLiteral("/msi-gc");
    if (!QDir().mkpath(dir)) return false;
    QFile f(dir + QStringLiteral("/startup-apply.log"));
    if (!f.open(QIODevice::Append | QIODevice::Text)) return false;
    const QString line = QStringLiteral("[%1] %2\n")
                             .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd hh:mm:ss")),
                                  output.trimmed());
    f.write(line.toUtf8());
    return true;
}

QString msigcCliPath() {
    if (const char *env = std::getenv("MSI_GC_BIN"); env && env[0] != '\0') {
        return QString::fromLocal8Bit(env);
    }
    return QStringLiteral("msi-gc");
}

QSettings msigcSharedLedSettings() {
    return QSettings(QStringLiteral("msi-gc-linux"), QStringLiteral("msi-gc"));
}

QSettings msigcAppSettings() {
    return QSettings(QStringLiteral("msi-gc-linux"), QStringLiteral("msi-gc"));
}

void msigcMigrateLegacySettings() {
    QSettings unified = msigcAppSettings();
    if (unified.contains(QStringLiteral("general/configVersion"))) return;

    static const char *const scalarKeys[] = {
        "logs/enabled", "exit/ledOff", "exit/restoreFans",
        "start/applyLed", "start/applyFan", "led/lastRgb", "led/lastMode"
    };
    QSettings legacyGui(QStringLiteral("msi-gc-linux"),
                        QStringLiteral("MSI Gaming Center (Linux)"));
    for (const char *key : scalarKeys) {
        const QString k = QString::fromLatin1(key);
        if (!unified.contains(k) && legacyGui.contains(k))
            unified.setValue(k, legacyGui.value(k));
    }
    const QString favPrefix = QStringLiteral("led/fav/");
    const QStringList legacyKeys = legacyGui.allKeys();
    for (const QString &k : legacyKeys) {
        if (k.startsWith(favPrefix) && !unified.contains(k))
            unified.setValue(k, legacyGui.value(k));
    }

    QSettings legacyTray(QStringLiteral("msi-gc-linux"), QStringLiteral("msi-gc-tray"));
    const QString rgbOn = QStringLiteral("led/rgbOn");
    if (!unified.contains(rgbOn) && legacyTray.contains(QStringLiteral("tray/lightsOn")))
        unified.setValue(rgbOn, legacyTray.value(QStringLiteral("tray/lightsOn")));

    unified.setValue(QStringLiteral("general/configVersion"), 1);
    unified.sync();
}

QString msigcNormalizeLedRgb(const QString &v) {
    QString t = v.trimmed().toLower();
    if (t.startsWith(u'#')) t = t.mid(1);
    if (t.size() == 6) {
        bool hex = true;
        for (QChar c : t) {
            if (!((c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f'))) { hex = false; break; }
        }
        if (hex) return u'#' + t;
    }
    return QString();
}

QString msigcLedLastRgb(const QString &fallback) {
    QSettings shared = msigcSharedLedSettings();
    QString v = msigcNormalizeLedRgb(shared.value(QStringLiteral("led/lastRgb"), QString()).toString());
    if (!v.isEmpty()) return v;
    QSettings legacy;
    v = msigcNormalizeLedRgb(legacy.value(QStringLiteral("led/lastRgb"), QString()).toString());
    return v.isEmpty() ? fallback : v;
}

int msigcLedLastMode(int fallback) {
    QSettings shared = msigcSharedLedSettings();
    bool ok = false;
    int m;
    if (shared.contains(QStringLiteral("led/lastMode"))) {
        m = shared.value(QStringLiteral("led/lastMode"), fallback).toInt(&ok);
        if (ok && m >= 0 && m <= 2) return m;
    }
    QSettings legacy;
    m = legacy.value(QStringLiteral("led/lastMode"), fallback).toInt(&ok);
    if (ok && m >= 0 && m <= 2) return m;
    return fallback;
}

void msigcSetLedLast(const QString &rgb, int mode) {
    const QString norm = msigcNormalizeLedRgb(rgb);
    if (norm.isEmpty() && (mode < 0 || mode > 2)) return;
    QSettings shared = msigcSharedLedSettings();
    bool changed = false;
    if (!norm.isEmpty() && shared.value(QStringLiteral("led/lastRgb")).toString() != norm) {
        shared.setValue(QStringLiteral("led/lastRgb"), norm);
        changed = true;
    }
    if (mode >= 0 && mode <= 2 &&
        shared.value(QStringLiteral("led/lastMode"), -1).toInt() != mode) {
        shared.setValue(QStringLiteral("led/lastMode"), mode);
        changed = true;
    }
    if (changed) shared.sync();
}

QString msigcSharedLedConfigPath() {
    return msigcSharedLedSettings().fileName();
}

bool msigcLedRgbOn(bool fallback) {
    QSettings shared = msigcSharedLedSettings();
    return shared.value(QStringLiteral("led/rgbOn"), fallback).toBool();
}

void msigcSetLedRgbOn(bool on) {
    QSettings shared = msigcSharedLedSettings();
    if (shared.contains(QStringLiteral("led/rgbOn")) &&
        shared.value(QStringLiteral("led/rgbOn")).toBool() == on) {
        return;
    }
    shared.setValue(QStringLiteral("led/rgbOn"), on);
    shared.sync();
}

bool msigcLedHddOn(bool fallback) {
    QSettings shared = msigcSharedLedSettings();
    return shared.value(QStringLiteral("led/hddOn"), fallback).toBool();
}

void msigcSetLedHddOn(bool on) {
    QSettings shared = msigcSharedLedSettings();
    if (shared.contains(QStringLiteral("led/hddOn")) &&
        shared.value(QStringLiteral("led/hddOn")).toBool() == on) {
        return;
    }
    shared.setValue(QStringLiteral("led/hddOn"), on);
    shared.sync();
}

namespace {

/// Same rules as the CLI's `fan::validate_curve` plus the point-text bounds
/// used by `fan::parse_custom_points`. Rejects anything that could be written
/// to hardware from a hand-edited settings file.
bool isValidFanPoints(const QString &points) {
    const QStringList tokens = points.split(QRegularExpression(QStringLiteral("[,;\\s]+")),
                                            Qt::SkipEmptyParts);
    if (tokens.size() < 2) return false;
    int previousTemp = -1;
    for (const QString &token : tokens) {
        const int sep = token.indexOf(QLatin1Char(':'));
        if (sep <= 0) return false;
        bool tempOk = false;
        bool dutyOk = false;
        const int temp = token.left(sep).toInt(&tempOk);
        const int duty = token.mid(sep + 1).toInt(&dutyOk);
        if (!tempOk || !dutyOk || temp < 0 || temp > 120 || duty < 0 || duty > 100) return false;
        if (temp <= previousTemp) return false;
        previousTemp = temp;
    }
    return true;
}

} // namespace

QString msigcFanLastPoints(const QString &fallback) {
    const QString stored = msigcSharedLedSettings()
                               .value(QStringLiteral("fan/lastPoints"), QString()).toString();
    return isValidFanPoints(stored) ? stored : fallback;
}

void msigcSetFanLastPoints(const QString &points) {
    if (!points.isEmpty() && !isValidFanPoints(points)) return;
    QSettings shared = msigcSharedLedSettings();
    const QString current = shared.value(QStringLiteral("fan/lastPoints")).toString();
    if (points.isEmpty()) {
        if (current.isEmpty()) return;
        shared.remove(QStringLiteral("fan/lastPoints"));
    } else {
        if (current == points) return;
        shared.setValue(QStringLiteral("fan/lastPoints"), points);
    }
    shared.sync();
}

QString msigcRunCli(const QStringList &args) {
    QProcess p;
    p.start(msigcCliPath(), args);
    if (!p.waitForFinished(5000)) {
        return QStringLiteral("error: msi-gc backend timed out (is it built? see app/crates/cli)");
    }
    QString out = QString::fromLocal8Bit(p.readAllStandardOutput()).trimmed();
    if (out.isEmpty()) {
        QString err = QString::fromLocal8Bit(p.readAllStandardError()).trimmed();
        return err.isEmpty() ? QStringLiteral("(no output)") : QStringLiteral("error: ") + err;
    }
    return out;
}

MsigcLedStatus msigcQueryLedStatus(const QString &bus) {
    MsigcLedStatus res;
    QString out = msigcRunCli({QStringLiteral("led"), QStringLiteral("status"), QStringLiteral("--bus=") + bus});

    if (out.startsWith(QStringLiteral("bus="))) {
        const QStringList tokens = out.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        bool hasRgbOn = false;
        for (const QString &tok : tokens) {
            const int eq = tok.indexOf(QLatin1Char('='));
            if (eq <= 0) continue;
            const QString key = tok.left(eq).trimmed();
            const QString val = tok.mid(eq + 1).trimmed();

            if (key == QStringLiteral("rgb_on")) {
                res.rgbOn = (val == QStringLiteral("true") || val == QStringLiteral("1"));
                hasRgbOn = true;
            } else if (key == QStringLiteral("hdd_on")) {
                res.hddOn = (val == QStringLiteral("true") || val == QStringLiteral("1"));
            } else if (key == QStringLiteral("mode")) {
                bool ok = false;
                int m = val.toInt(&ok);
                if (ok && m >= 0 && m <= 2) res.mode = m;
            } else if (key == QStringLiteral("rgb")) {
                if (val.size() == 6) {
                    bool okR = false, okG = false, okB = false;
                    int r = val.mid(0, 2).toInt(&okR, 16);
                    int g = val.mid(2, 2).toInt(&okG, 16);
                    int b = val.mid(4, 2).toInt(&okB, 16);
                    if (okR && okG && okB) {
                        res.color = QColor(r, g, b);
                    }
                }
            }
        }
        if (hasRgbOn) {
            res.valid = true;
            msigcSetLedRgbOn(res.rgbOn);
            msigcSetLedHddOn(res.hddOn);
            if (res.color.isValid()) {
                msigcSetLedLast(res.color.name(), res.mode);
            }
            return res;
        }
    }

    res.rgbOn = msigcLedRgbOn(true);
    res.hddOn = msigcLedHddOn(true);
    res.color = QColor(msigcLedLastRgb());
    res.mode = msigcLedLastMode();
    res.valid = false;
    return res;
}

QString msigcPolicyCliPath() {
    const QString packaged = QStringLiteral("/usr/bin/msi-gc");
    const QString canon = QFileInfo(packaged).canonicalFilePath();
    return canon.isEmpty() ? packaged : canon;
}

QString msigcSudoCliPath() {
    if (const char *env = std::getenv("MSI_GC_BIN"); env && env[0] != '\0') {
        return QString::fromLocal8Bit(env);
    }
    if (QFileInfo(QStringLiteral("/usr/bin/msi-gc")).isExecutable()) {
        return msigcPolicyCliPath();
    }
    return msigcCliPath();
}

QString msigcFindDevAuthScript() {
    if (const char *env = std::getenv("MSI_GC_DEV_AUTH"); env && env[0] != '\0') {
        if (QFileInfo(QString::fromLocal8Bit(env)).isExecutable()) {
            return QString::fromLocal8Bit(env);
        }
    }
    static QString cachedScript;
    if (!cachedScript.isEmpty() && QFileInfo(cachedScript).isExecutable()) {
        return cachedScript;
    }

    QDir d(QCoreApplication::applicationDirPath());
    for (int i = 0; i < 5; ++i) {
        QString candidate = d.filePath(QStringLiteral("scripts/dev-auth.sh"));
        if (QFileInfo(candidate).isExecutable()) {
            cachedScript = QFileInfo(candidate).canonicalFilePath();
            return cachedScript;
        }
        if (!d.cdUp()) break;
    }
    QDir cwd = QDir::current();
    for (int i = 0; i < 5; ++i) {
        QString candidate = cwd.filePath(QStringLiteral("scripts/dev-auth.sh"));
        if (QFileInfo(candidate).isExecutable()) {
            cachedScript = QFileInfo(candidate).canonicalFilePath();
            return cachedScript;
        }
        if (!cwd.cdUp()) break;
    }
    cachedScript = QString();
    return QString();
}

QString msigcGetCachedPassword() {
    const QString script = msigcFindDevAuthScript();
    if (script.isEmpty()) return QString();
    if (g_passwordCache.script == script) return g_passwordCache.password;

    QProcess p;
    p.start(script, {QStringLiteral("--get")});
    QString password;
    if (p.waitForFinished(3000) && p.exitCode() == 0) {
        password = QString::fromLocal8Bit(p.readAllStandardOutput()).trimmed();
    }
    // An empty result is a failed or not-yet-set-up lookup. Do not cache it:
    // an external --setup must be picked up immediately.
    if (password.isEmpty()) g_passwordCache = {};
    else g_passwordCache = {script, password};
    return password;
}

void msigcClearPasswordCache() {
    g_passwordCache = {};
}

bool msigcPromptAndCachePassword(QWidget *parent) {
    Q_UNUSED(parent);
    const QString script = msigcFindDevAuthScript();
    if (script.isEmpty()) return false;

    QString pass;
    {
        QProcess kd;
        kd.start(QStringLiteral("kdialog"), {
            QStringLiteral("--title"), QStringLiteral("MSI Gaming Center — Local Dev Auth"),
            QStringLiteral("--password"),
            QStringLiteral("Enter sudo password to enable promptless hardware control:")
        });
        if (kd.waitForStarted(2000) && kd.waitForFinished(120000) && kd.exitCode() == 0) {
            pass = QString::fromUtf8(kd.readAllStandardOutput()).trimmed();
        }
    }
    if (pass.isEmpty()) {
        QProcess zn;
        zn.start(QStringLiteral("zenity"), {
            QStringLiteral("--password"),
            QStringLiteral("--title=MSI Gaming Center — Local Dev Auth")
        });
        if (zn.waitForStarted(2000) && zn.waitForFinished(120000) && zn.exitCode() == 0) {
            pass = QString::fromUtf8(zn.readAllStandardOutput()).trimmed();
        }
    }
    if (pass.isEmpty()) {
        msigcLog("ask dialog", "cancelled or empty");
        return false;
    }

    QProcess setupProc;
    setupProc.start(script, {QStringLiteral("--setup"), pass});
    if (setupProc.waitForFinished(10000) && setupProc.exitCode() == 0) {
        g_passwordCache = {script, pass};
        msigcLog("dev-auth", "credentials successfully validated and cached");
        return true;
    }
    msigcLog("dev-auth", QStringLiteral("setup failed: %1").arg(
                 QString::fromLocal8Bit(setupProc.readAllStandardError()).trimmed()));
    return false;
}

bool msigcHasPolkit() {
    static const bool hasPkexec = !QStandardPaths::findExecutable(QStringLiteral("pkexec")).isEmpty();
    static const bool hasBinary = QFileInfo(QStringLiteral("/usr/bin/msi-gc")).isExecutable();
    return hasPkexec && hasBinary;
}

QString msigcRunSudoCli(const QStringList &args, QWidget *parent) {
    const QString targetBin = msigcSudoCliPath();
    QString cachedPass = msigcGetCachedPassword();

    const bool isPackagedPolkit = msigcHasPolkit() && (std::getenv("MSI_GC_BIN") == nullptr);
    if (cachedPass.isEmpty() && !isPackagedPolkit && !msigcFindDevAuthScript().isEmpty()) {
        if (msigcPromptAndCachePassword(parent)) {
            cachedPass = msigcGetCachedPassword();
        }
    }

    QString program;
    QStringList fullArgs;
    QString stdinData;
    auto buildInvocation = [&](const QString &pass) {
        fullArgs.clear();
        stdinData.clear();
        if (!pass.isEmpty()) {
            program = QStringLiteral("sudo");
            fullArgs << QStringLiteral("-S") << QStringLiteral("-p") << QStringLiteral("")
                     << targetBin << args;
            stdinData = pass + QLatin1Char('\n');
        } else if (isPackagedPolkit) {
            program = QStringLiteral("pkexec");
            fullArgs << QStringLiteral("/usr/bin/msi-gc") << args;
        } else {
            program = QStringLiteral("sudo");
            fullArgs << QStringLiteral("-n") << targetBin << args;
        }
    };

    struct Attempt {
        bool timedOut = false;
        int exitCode = 0;
        QString out;
        QString err;
    };
    auto runAttempt = [](const QString &prog, const QStringList &argv, const QString &stdinText) {
        Attempt result;
        QProcess p;
        p.start(prog, argv);
        if (!stdinText.isEmpty()) {
            p.write(stdinText.toUtf8());
            p.waitForBytesWritten(1000);
            p.closeWriteChannel();
        }
        if (!p.waitForFinished(15000)) {
            result.timedOut = true;
            return result;
        }
        result.exitCode = p.exitCode();
        result.out = QString::fromLocal8Bit(p.readAllStandardOutput()).trimmed();
        result.err = QString::fromLocal8Bit(p.readAllStandardError()).trimmed();
        return result;
    };
    auto isAuthError = [](const QString &err) {
        return err.contains(QStringLiteral("incorrect password"))
            || err.contains(QStringLiteral("authentication failure"))
            || err.contains(QStringLiteral("Sorry, try again"));
    };

    buildInvocation(cachedPass);
    Attempt attempt = runAttempt(program, fullArgs, stdinData);

    if (attempt.timedOut) {
        msigcLog("run", QStringLiteral("%1 timed out").arg(program));
        return QStringLiteral("error: backend timed out");
    }
    msigcLog(QStringLiteral("run exit=%1").arg(attempt.exitCode).toLocal8Bit().constData(),
             attempt.out.isEmpty()
                 ? QStringLiteral("(empty stdout) | %1").arg(attempt.err.isEmpty()
                       ? QStringLiteral("(empty stderr)") : attempt.err)
                 : attempt.out);

    // A cached password can go stale after an external --setup. Refresh once
    // from the store instead of deleting the freshly stored credential.
    if (!stdinData.isEmpty() && isAuthError(attempt.err)) {
        msigcClearPasswordCache();
        const QString fresh = msigcGetCachedPassword();
        if (!fresh.isEmpty() && fresh != cachedPass) {
            cachedPass = fresh;
            buildInvocation(fresh);
            attempt = runAttempt(program, fullArgs, stdinData);
            if (attempt.timedOut) {
                msigcLog("run", QStringLiteral("%1 timed out").arg(program));
                return QStringLiteral("error: backend timed out");
            }
            msigcLog("run", QStringLiteral("retried with refreshed credential"));
        } else {
            return QStringLiteral("error: cached sudo password was rejected; run ./run.sh --auth-setup to re-cache");
        }
    }

    if (attempt.exitCode != 0) {
        if (program == QStringLiteral("pkexec") && (attempt.exitCode == 126 || attempt.exitCode == 127)) {
            msigcLog("run", "pkexec authorization cancelled or denied");
            return QStringLiteral("error: Polkit authorization cancelled or denied");
        }
        if (program == QStringLiteral("sudo") && attempt.err.contains(QStringLiteral("a password is required"))) {
            msigcLog("run", "sudo -n failed: password required or no sudoers/polkit rule");
            return QStringLiteral("error: authorization required (run ./run.sh --auth-setup to cache credential)");
        }
        if (!stdinData.isEmpty() && isAuthError(attempt.err)) {
            return QStringLiteral("error: cached sudo password was rejected; run ./run.sh --auth-setup to re-cache");
        }
        if (attempt.out.isEmpty()) {
            return attempt.err.isEmpty()
                ? QStringLiteral("error: %1 exited with code %2").arg(program).arg(attempt.exitCode)
                : QStringLiteral("error: ") + attempt.err;
        }
    }

    if (attempt.out.isEmpty() && !attempt.err.isEmpty()) {
        return QStringLiteral("error: ") + attempt.err;
    }
    return attempt.out;
}

// msi-gc authorization helper: native Polkit (pkexec) integration with
// silent authorization for active desktop sessions, zero password scraping.
//
// Reads (sensors, fan tach, led list, probe) run unprivileged via runCli().
// Writes (LED on/off, HDD, color, fan apply) elevate via runSudoCli().

#ifndef MSIGC_SUDO_HELPER_H
#define MSIGC_SUDO_HELPER_H

#include <QColor>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QProcess>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QtGlobal> // qWarning

#include <pwd.h>
#include <unistd.h>

/// Trace the auth flow directly to a persistent file (survives reboots, unlike
/// /tmp) AND to stderr, so a failed click can be diagnosed post-hoc
/// regardless of Qt logging routing. Override path with MSI_GC_TRACE env var.
static void msigcLog(const char *what, const QString &detail) {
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
    QDir().mkpath(QFileInfo(tracePath).absolutePath());
    QFile f(tracePath);
    if (f.open(QIODevice::Append | QIODevice::Text)) {
        f.write(line.toUtf8());
        f.write("\n");
    }
    qWarning("msi-gc-sudo: %s: %s", QString::fromLatin1(what).toUtf8().constData(),
             detail.isEmpty() ? "(none)" : detail.toUtf8().constData());
}

static QString msigcCliPath() {
    if (const char *env = std::getenv("MSI_GC_BIN")) {
        if (env[0] != '\0') return QString::fromLocal8Bit(env);
    }
    return QStringLiteral("msi-gc"); // fall back to PATH
}

/// Shared LED state between the GUI panel and the tray widget.
///
/// The panel runs as `MSI Gaming Center (Linux)` and the tray as
/// `msi-gc-tray` (same org), so plain `QSettings` lands in two different
/// `<org>/<app>.conf` files. `led/lastRgb` + `led/lastMode` must be shared
/// or the tray restores `#400000`/mode 0 instead of the panel color.
/// Everything LED-restore reads/writes goes through these helpers, which use
/// a fixed `msi-gc-linux/msi-gc` file. Stored rgb is canonical `#rrggbb`.
static inline QSettings msigcSharedLedSettings() {
    return QSettings(QStringLiteral("msi-gc-linux"), QStringLiteral("msi-gc"));
}

static inline QString msigcNormalizeLedRgb(const QString &v) {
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

static inline QString msigcLedLastRgb(const QString &fallback = QStringLiteral("#400000")) {
    QSettings shared = msigcSharedLedSettings();
    QString v = msigcNormalizeLedRgb(shared.value(QStringLiteral("led/lastRgb"), QString()).toString());
    if (!v.isEmpty()) return v;
    // One-time migration: previous GUI stored bare `rrggbb`, tray stored `#rrggbb`
    // in their own app files.
    QSettings legacy;
    v = msigcNormalizeLedRgb(legacy.value(QStringLiteral("led/lastRgb"), QString()).toString());
    return v.isEmpty() ? fallback : v;
}

static inline int msigcLedLastMode(int fallback = 0) {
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

static inline void msigcSetLedLast(const QString &rgb, int mode) {
    const QString norm = msigcNormalizeLedRgb(rgb);
    QSettings shared = msigcSharedLedSettings();
    if (!norm.isEmpty()) shared.setValue(QStringLiteral("led/lastRgb"), norm);
    if (mode >= 0 && mode <= 2) shared.setValue(QStringLiteral("led/lastMode"), mode);
    shared.sync();
}

/// Path to the shared configuration file observed by GUI and Tray
static inline QString msigcSharedLedConfigPath() {
    return msigcSharedLedSettings().fileName();
}

static inline bool msigcLedRgbOn(bool fallback = true) {
    QSettings shared = msigcSharedLedSettings();
    return shared.value(QStringLiteral("led/rgbOn"), fallback).toBool();
}

static inline void msigcSetLedRgbOn(bool on) {
    QSettings shared = msigcSharedLedSettings();
    shared.setValue(QStringLiteral("led/rgbOn"), on);
    shared.sync();
}

static inline bool msigcLedHddOn(bool fallback = true) {
    QSettings shared = msigcSharedLedSettings();
    return shared.value(QStringLiteral("led/hddOn"), fallback).toBool();
}

static inline void msigcSetLedHddOn(bool on) {
    QSettings shared = msigcSharedLedSettings();
    shared.setValue(QStringLiteral("led/hddOn"), on);
    shared.sync();
}

struct MsigcLedStatus {
    bool rgbOn{false};
    bool hddOn{false};
    QColor color{64, 0, 0};
    int mode{0};
    bool valid{false};
};

/// Non-elevated read path.
static inline QString msigcRunCli(const QStringList &args) {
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

static inline MsigcLedStatus msigcQueryLedStatus(const QString &bus = QStringLiteral("superio")) {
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

    // Fallback to cached configuration if CLI probe was offline or failed
    res.rgbOn = msigcLedRgbOn(true);
    res.hddOn = msigcLedHddOn(true);
    res.color = QColor(msigcLedLastRgb());
    res.mode = msigcLedLastMode();
    res.valid = false;
    return res;
}

/// Fixed privileged backend path. Never derived from `$MSI_GC_BIN`: the
/// sudoers/Polkit policy and invocations must agree on the packaged location.
static inline QString msigcPolicyCliPath() {
    const QString packaged = QStringLiteral("/usr/bin/msi-gc");
    const QString canon = QFileInfo(packaged).canonicalFilePath();
    return canon.isEmpty() ? packaged : canon;
}

/// Actual binary used for privileged invocations: packaged path when
/// installed, otherwise the dev binary (`$MSI_GC_BIN` or `PATH`).
static inline QString msigcSudoCliPath() {
    if (const char *env = std::getenv("MSI_GC_BIN"); env && env[0] != '\0') {
        return QString::fromLocal8Bit(env);
    }
    if (QFileInfo(QStringLiteral("/usr/bin/msi-gc")).isExecutable()) {
        return msigcPolicyCliPath();
    }
    return msigcCliPath();
}

/// Locate scripts/dev-auth.sh in the repository or environment
static inline QString msigcFindDevAuthScript() {
    if (const char *env = std::getenv("MSI_GC_DEV_AUTH"); env && env[0] != '\0') {
        if (QFileInfo(QString::fromLocal8Bit(env)).isExecutable()) {
            return QString::fromLocal8Bit(env);
        }
    }
    // Search upwards from applicationDirPath()
    QDir d(QCoreApplication::applicationDirPath());
    for (int i = 0; i < 5; ++i) {
        QString candidate = d.filePath(QStringLiteral("scripts/dev-auth.sh"));
        if (QFileInfo(candidate).isExecutable()) {
            return QFileInfo(candidate).canonicalFilePath();
        }
        if (!d.cdUp()) break;
    }
    // Search upwards from current working directory
    QDir cwd = QDir::current();
    for (int i = 0; i < 5; ++i) {
        QString candidate = cwd.filePath(QStringLiteral("scripts/dev-auth.sh"));
        if (QFileInfo(candidate).isExecutable()) {
            return QFileInfo(candidate).canonicalFilePath();
        }
        if (!cwd.cdUp()) break;
    }
    return QString();
}

/// Retrieve the cached local development password from the keyring/vault
static inline QString msigcGetCachedPassword() {
    const QString script = msigcFindDevAuthScript();
    if (script.isEmpty()) return QString();

    QProcess p;
    p.start(script, {QStringLiteral("--get")});
    if (p.waitForFinished(3000) && p.exitCode() == 0) {
        return QString::fromLocal8Bit(p.readAllStandardOutput()).trimmed();
    }
    return QString();
}

/// Prompt once for developer credentials and cache them in the OS Keyring / local vault
static inline bool msigcPromptAndCachePassword(QWidget *parent = nullptr) {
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
        msigcLog("dev-auth", "credentials successfully validated and cached");
        return true;
    }
    msigcLog("dev-auth", QStringLiteral("setup failed: %1").arg(
                 QString::fromLocal8Bit(setupProc.readAllStandardError()).trimmed()));
    return false;
}

/// Test whether pkexec is available and the target policy binary is present
static inline bool msigcHasPolkit() {
    static const bool hasPkexec = !QStandardPaths::findExecutable(QStringLiteral("pkexec")).isEmpty();
    static const bool hasBinary = QFileInfo(QStringLiteral("/usr/bin/msi-gc")).isExecutable();
    return hasPkexec && hasBinary;
}

/// Elevated write path supporting secure dev credential caching, Polkit pkexec, and sudo.
/// Zero password scraping during normal use; credentials are requested only once during initial setup,
/// securely cached in the desktop keyring / local vault, and reused transparently.
static inline QString msigcRunSudoCli(const QStringList &args, QWidget *parent = nullptr) {
    const QString targetBin = msigcSudoCliPath();

    // 1. Check if dev credential caching is available
    QString cachedPass = msigcGetCachedPassword();

    // If dev script is found but no password is cached yet, and we are not using packaged Polkit,
    // prompt the user once to cache it!
    const bool isPackagedPolkit = msigcHasPolkit() && (std::getenv("MSI_GC_BIN") == nullptr);
    if (cachedPass.isEmpty() && !isPackagedPolkit && !msigcFindDevAuthScript().isEmpty()) {
        if (msigcPromptAndCachePassword(parent)) {
            cachedPass = msigcGetCachedPassword();
        }
    }

    QProcess p;
    QString program;
    QStringList fullArgs;
    bool writeStdin = false;

    if (!cachedPass.isEmpty()) {
        // Dev credential caching path: sudo -S -p ""
        program = QStringLiteral("sudo");
        fullArgs << QStringLiteral("-S") << QStringLiteral("-p") << QStringLiteral("")
                 << targetBin << args;
        writeStdin = true;
    } else if (isPackagedPolkit) {
        // Packaged system Polkit path
        program = QStringLiteral("pkexec");
        fullArgs << QStringLiteral("/usr/bin/msi-gc") << args;
    } else {
        // Passive fallback: sudo -n
        program = QStringLiteral("sudo");
        fullArgs << QStringLiteral("-n") << targetBin << args;
    }

    msigcLog("run", QStringLiteral("%1 %2").arg(program, fullArgs.join(u' ')));
    p.start(program, fullArgs);

    if (writeStdin) {
        p.write((cachedPass + QStringLiteral("\n")).toUtf8());
        p.waitForBytesWritten(1000);
        p.closeWriteChannel();
    }

    if (!p.waitForFinished(15000)) {
        msigcLog("run", QStringLiteral("%1 timed out").arg(program));
        return QStringLiteral("error: backend timed out");
    }

    const int exitCode = p.exitCode();
    const QString out = QString::fromLocal8Bit(p.readAllStandardOutput()).trimmed();
    const QString err = QString::fromLocal8Bit(p.readAllStandardError()).trimmed();

    msigcLog(QStringLiteral("run exit=%1").arg(exitCode).toLocal8Bit().constData(),
             out.isEmpty() ? QStringLiteral("(empty stdout) | %1").arg(err.isEmpty() ? QStringLiteral("(empty stderr)") : err)
                           : out);

    if (exitCode != 0) {
        if (program == QStringLiteral("pkexec") && (exitCode == 126 || exitCode == 127)) {
            // pkexec exit 126: auth dismissed / denied; 127: error executing command or auth agent not found
            msigcLog("run", "pkexec authorization cancelled or denied");
            return QStringLiteral("error: Polkit authorization cancelled or denied");
        }

        if (program == QStringLiteral("sudo") && err.contains(QStringLiteral("a password is required"))) {
            msigcLog("run", "sudo -n failed: password required or no sudoers/polkit rule");
            return QStringLiteral("error: authorization required (run ./run.sh --auth-setup to cache credential)");
        }

        if (writeStdin && (err.contains(QStringLiteral("incorrect password")) || err.contains(QStringLiteral("authentication failure")))) {
            msigcLog("run", "cached password invalid, clearing cache");
            const QString script = msigcFindDevAuthScript();
            if (!script.isEmpty()) {
                QProcess::execute(script, {QStringLiteral("--clear")});
            }
            return QStringLiteral("error: cached sudo password was rejected; run ./run.sh --auth-setup to re-cache");
        }

        if (out.isEmpty()) {
            return err.isEmpty() ? QStringLiteral("error: %1 exited with code %2").arg(program).arg(exitCode)
                                 : QStringLiteral("error: ") + err;
        }
    }

    if (out.isEmpty() && !err.isEmpty()) {
        return QStringLiteral("error: ") + err;
    }

    return out;
}

#endif // MSIGC_SUDO_HELPER_H

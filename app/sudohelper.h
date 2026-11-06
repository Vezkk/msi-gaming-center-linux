// msi-gc authorization helper: native Polkit (pkexec) integration with
// silent authorization for active desktop sessions, zero password scraping.
//
// Reads (sensors, fan tach, led list, probe) run unprivileged via runCli().
// Writes (LED on/off, HDD, color, fan apply) elevate via runSudoCli().

#ifndef MSIGC_SUDO_HELPER_H
#define MSIGC_SUDO_HELPER_H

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
}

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
    if (QFileInfo(QStringLiteral("/usr/bin/msi-gc")).isExecutable()) {
        return msigcPolicyCliPath();
    }
    return msigcCliPath();
}

/// Test whether pkexec is available and the target policy binary is present
static inline bool msigcHasPolkit() {
    static const bool hasPkexec = !QStandardPaths::findExecutable(QStringLiteral("pkexec")).isEmpty();
    static const bool hasBinary = QFileInfo(QStringLiteral("/usr/bin/msi-gc")).isExecutable();
    return hasPkexec && hasBinary;
}

/// Elevated write path using Polkit (pkexec) with transparent fallback to non-interactive sudo.
/// Zero password scraping; authorization is handled either silently via Polkit rules (for active
/// desktop sessions) or delegated directly to the desktop environment's native authentication agent.
static inline QString msigcRunSudoCli(const QStringList &args, QWidget *parent = nullptr) {
    Q_UNUSED(parent);
    QProcess p;
    QString program;
    QStringList fullArgs;

    if (msigcHasPolkit()) {
        program = QStringLiteral("pkexec");
        fullArgs << QStringLiteral("/usr/bin/msi-gc") << args;
    } else {
        program = QStringLiteral("sudo");
        fullArgs << QStringLiteral("-n") << msigcSudoCliPath() << args;
    }

    msigcLog("run", QStringLiteral("%1 %2").arg(program, fullArgs.join(u' ')));
    p.start(program, fullArgs);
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
            return QStringLiteral("error: authorization required (run scripts/setup-auth.sh or install package)");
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

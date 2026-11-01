// msi-gc sudo helper: interactive password prompt once per session, then
// `sudo -n` works without asking again (sudo timestamp caching).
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
#include <QString>
#include <QStringList>
#include <QtGlobal> // qWarning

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
static QString msigcRunCli(const QStringList &args) {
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

/// Ask for a password with a native GUI dialog. Tries kdialog (KDE) then
/// zenity (GTK). Returns QString() when cancelled or unavailable.
static QString msigcAskPassword() {
    {
        QProcess kd;
        kd.start(QStringLiteral("kdialog"), QStringList{
            QStringLiteral("--title"), QStringLiteral("MSI Gaming Center — sudo password"),
            QStringLiteral("--password"),
            QStringLiteral("Enter your sudo password to enable hardware writes (LED, HDD, fan):")});
        if (kd.waitForStarted(3000)) {
            const bool finished = kd.waitForFinished(120000);
            msigcLog(QStringLiteral("kdialog finished=%1 exit=%2")
                         .arg(finished).arg(kd.exitCode()).toLocal8Bit().constData(),
                     QString::fromLocal8Bit(kd.readAllStandardError()).trimmed());
            if (finished && kd.exitCode() == 0) {
                const QString pass = QString::fromUtf8(kd.readAllStandardOutput()).trimmed();
                if (!pass.isEmpty()) return pass;
            }
        } else {
            msigcLog("kdialog", QStringLiteral("could not start: %1").arg(int(kd.error())));
        }
    }
    {
        QProcess zn;
        zn.start(QStringLiteral("zenity"), QStringList{
            QStringLiteral("--password"),
            QStringLiteral("--title=MSI Gaming Center — sudo password")});
        if (zn.waitForStarted(3000)) {
            const bool finished = zn.waitForFinished(120000);
            msigcLog(QStringLiteral("zenity finished=%1 exit=%2")
                         .arg(finished).arg(zn.exitCode()).toLocal8Bit().constData(),
                     QString::fromLocal8Bit(zn.readAllStandardError()).trimmed());
            if (finished && zn.exitCode() == 0) {
                const QString pass = QString::fromUtf8(zn.readAllStandardOutput()).trimmed();
                if (!pass.isEmpty()) return pass;
            }
        } else {
            msigcLog("zenity", QStringLiteral("could not start: %1").arg(int(zn.error())));
        }
    }
    return QString();
}

/// Obtain sudo credentials. `sudo -n true` is the sole source of truth for
/// whether sudo will let us through: its own timestamp cache expires after
/// ~5 minutes idle, and a NOPASSWD sudoers rule makes the probe always
/// succeed. When the probe fails, show a GUI password dialog and run
/// `sudo -S -v` to refresh the timestamp.
static bool msigcAuthenticateSudo(QWidget *parent = nullptr) {
    Q_UNUSED(parent);
    // Auth check first: `sudo -n true` proves a fresh timestamp without
    // depending on the backend binary being installed. A per-binary NOPASSWD
    // rule (`/etc/sudoers.d/msi-gc`) does not cover `true`, so also probe the
    // exact write shape (`sudo -n <cli> led list`, a harmless enumeration).
    // Either success means elevated calls will go through without a prompt.
    {
        QProcess probe;
        probe.start(QStringLiteral("sudo"), QStringList{QStringLiteral("-n"), QStringLiteral("true")});
        if (probe.waitForFinished(3000) && probe.exitCode() == 0) {
            return true; // fresh sudo timestamp
        }
    }
    {
        QProcess probe;
        probe.start(QStringLiteral("sudo"),
                    QStringList{QStringLiteral("-n"), msigcCliPath(), QStringLiteral("led"), QStringLiteral("list")});
        if (probe.waitForFinished(3000) && probe.exitCode() == 0) {
            return true; // NOPASSWD rule for the backend binary
        }
    }
    msigcLog("probe", "sudo -n true failed, password prompt needed");
    const QString pass = msigcAskPassword();
    if (pass.isEmpty()) {
        msigcLog("ask dialog", "cancelled or empty");
        return false;
    }
    msigcLog("ask dialog", "got password, verifying with sudo -S -v");
    QProcess verify;
    verify.start(QStringLiteral("sudo"), QStringList{QStringLiteral("-S"), QStringLiteral("-v")});
    verify.write((pass + QStringLiteral("\n")).toUtf8());
    verify.waitForBytesWritten(1000);
    verify.closeWriteChannel();
    if (!verify.waitForFinished(15000)) {
        msigcLog("sudo -S -v", "timed out");
        return false;
    }
    msigcLog(QStringLiteral("sudo -S -v exit=%1").arg(verify.exitCode()).toLocal8Bit().constData(),
             QString::fromLocal8Bit(verify.readAllStandardError()).trimmed());
    return verify.exitCode() == 0;
}

/// Elevated write path. Authenticates (password dialog if needed), then runs
/// `sudo -n msi-gc …`. Shows a critical message box if authentication fails.
/// Retries once if the sudo timestamp lapses between the probe and the run.
/// Returns the CLI output text.
static QString msigcRunSudoCliOnce(const QStringList &args, QWidget *parent);

static QString msigcRunSudoCli(const QStringList &args, QWidget *parent = nullptr) {
    QString out = msigcRunSudoCliOnce(args, parent);
    if (out.startsWith(QStringLiteral("error:")) && out.contains(QStringLiteral("a password is required"))) {
        msigcLog("run", "timestamp lapsed mid-flight, re-authenticating once");
        out = msigcRunSudoCliOnce(args, parent);
    }
    return out;
}

static QString msigcRunSudoCliOnce(const QStringList &args, QWidget *parent) {
    if (!msigcAuthenticateSudo(parent)) {
        msigcLog("run", "authentication unavailable, refusing write");
        QMessageBox::critical(parent, QStringLiteral("MSI Gaming Center — sudo required"),
            QStringLiteral(
                "Hardware writes (LED, HDD, fan) need root. Either:\n"
                "  1. Install /etc/sudoers.d/msi-gc with NOPASSWD for %1, or\n"
                "  2. Enter your sudo password when prompted.\n\n"
                "Authentication was cancelled or failed.").arg(msigcCliPath()));
        return QStringLiteral("error: sudo authentication required");
    }
    QStringList full = {QStringLiteral("-n"), msigcCliPath()};
    full += args;
    msigcLog("run", QStringLiteral("sudo %1").arg(full.join(u' ')));
    QProcess p;
    p.start(QStringLiteral("sudo"), full);
    if (!p.waitForFinished(15000)) {
        msigcLog("run", "sudo msi-gc timed out");
        return QStringLiteral("error: sudo msi-gc backend timed out");
    }
    QString out = QString::fromLocal8Bit(p.readAllStandardOutput()).trimmed();
    msigcLog(QStringLiteral("run exit=%1").arg(p.exitCode()).toLocal8Bit().constData(),
             out.isEmpty() ? QStringLiteral("(empty stdout) | ") + QString::fromLocal8Bit(p.readAllStandardError()).trimmed()
                           : out);
    if (out.isEmpty()) {
        QString err = QString::fromLocal8Bit(p.readAllStandardError()).trimmed();
        return err.isEmpty() ? QStringLiteral("(no output)") : QStringLiteral("error: ") + err;
    }
    return out;
}

#endif // MSIGC_SUDO_HELPER_H

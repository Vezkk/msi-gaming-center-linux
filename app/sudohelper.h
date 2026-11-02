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

/// Fixed privileged backend path. Never derived from `$MSI_GC_BIN`: the
/// sudoers `Cmnd` and every `sudo -n` invocation must agree on the packaged
/// location, otherwise an env-controlled path would gain NOPASSWD root.
static QString msigcPolicyCliPath() {
    const QString packaged = QStringLiteral("/usr/bin/msi-gc");
    const QString canon = QFileInfo(packaged).canonicalFilePath();
    return canon.isEmpty() ? packaged : canon;
}

/// Actual binary used for `sudo -n` invocations: packaged path when
/// installed, otherwise the dev binary (`$MSI_GC_BIN` or `PATH`). The
/// sudoers rule always targets `msigcPolicyCliPath()`; the dev fallback
/// simply runs under timestamp auth until the package is installed.
static QString msigcSudoCliPath() {
    if (QFileInfo(QStringLiteral("/usr/bin/msi-gc")).isExecutable()) {
        return msigcPolicyCliPath();
    }
    return msigcCliPath();
}

/// Real login user for sudoers policy. Never `$USER`/`$LOGNAME` (env
/// injection: `USER=$'a\nb ALL=(root) NOPASSWD: ALL'` would inject sudoers
/// lines that still pass `visudo -cf`). Uses `getpwuid(getuid())` and
/// strict `^[a-z_][a-z0-9_-]{0,31}$` validation; empty on mismatch.
static QString msigcCurrentUser() {
    struct passwd *pw = ::getpwuid(::getuid());
    if (pw == nullptr || pw->pw_name == nullptr || pw->pw_name[0] == '\0') {
        return QString();
    }
    const QString u = QString::fromLocal8Bit(pw->pw_name).trimmed();
    if (u.size() < 1 || u.size() > 32) {
        return QString();
    }
    const QChar first = u.at(0);
    const bool firstOk = (first >= u'a' && first <= u'z') || first == u'_';
    if (!firstOk) {
        return QString();
    }
    for (const QChar c : u) {
        const bool ok = (c >= u'a' && c <= u'z') || (c >= u'0' && c <= u'9')
                        || c == u'_' || c == u'-';
        if (!ok) {
            return QString();
        }
    }
    return u;
}

/// One-time permanent bootstrap: install `/etc/sudoers.d/10-msi-gc-user`
/// (0440, `visudo -cf` validated) so future `sudo -n` calls succeed across
/// reboots without another password prompt.
///
/// Writes to a temp file first, validates the temp, then atomically
/// installs it — the packaged `/etc/sudoers.d/msi-gc` (`%wheel`/`%sudo`)
/// is never deleted or overwritten, so a validation failure cannot DoS
/// other users. Best-effort: callers fall back to timestamp auth on false.
///
/// Must be called with a fresh sudo timestamp (right after a successful
/// `sudo -S -v`), so the writes below can use `sudo -n` and never mix the
/// password and file content on the same stdin.
static bool msigcInstallSudoersRule() {
    const QString user = msigcCurrentUser();
    if (user.isEmpty()) {
        msigcLog("sudoers", "cannot determine current user (getpwuid/validation failed), refusing to write sudoers");
        return false;
    }
    const QString policy = msigcPolicyCliPath();
    const QString content = QStringLiteral(
        "# MSI Gaming Center Linux — one-time sudo bootstrap (GUI).\n"
        "# Allows passwordless `sudo -n /usr/bin/msi-gc` for hardware writes.\n"
        "# Packaged group rule lives in /etc/sudoers.d/msi-gc; this per-user\n"
        "# drop-in covers users not in wheel/sudo.\n"
        "%1 ALL=(root) NOPASSWD: %2\n").arg(user, policy);
    const QString tmp = QStringLiteral("/etc/sudoers.d/.msi-gc.tmp");
    const QString dest = QStringLiteral("/etc/sudoers.d/10-msi-gc-user");

    {
        QProcess tee;
        tee.start(QStringLiteral("sudo"),
                  QStringList{QStringLiteral("-n"), QStringLiteral("tee"), tmp});
        if (!tee.waitForStarted(3000)) {
            msigcLog("sudoers", "sudo -n tee could not start (policy may only allow /usr/bin/msi-gc)");
            return false;
        }
        tee.write(content.toUtf8());
        tee.closeWriteChannel();
        if (!tee.waitForFinished(5000) || tee.exitCode() != 0) {
            msigcLog("sudoers", QStringLiteral("tee tmp failed (policy may disallow tee, keeping timestamp auth): %1").arg(QString::fromLocal8Bit(tee.readAllStandardError()).trimmed()));
            return false;
        }
    }
    {
        QProcess chmod;
        chmod.start(QStringLiteral("sudo"),
                    QStringList{QStringLiteral("-n"), QStringLiteral("chmod"), QStringLiteral("0440"), tmp});
        if (!chmod.waitForFinished(5000) || chmod.exitCode() != 0) {
            msigcLog("sudoers", "chmod 0440 tmp failed");
            QProcess rm;
            rm.start(QStringLiteral("sudo"),
                     QStringList{QStringLiteral("-n"), QStringLiteral("rm"), QStringLiteral("-f"), tmp});
            rm.waitForFinished(5000);
            return false;
        }
    }
    {
        QProcess visudo;
        visudo.start(QStringLiteral("sudo"),
                     QStringList{QStringLiteral("-n"), QStringLiteral("visudo"), QStringLiteral("-cf"), tmp});
        if (!visudo.waitForFinished(5000) || visudo.exitCode() != 0) {
            msigcLog("sudoers", QStringLiteral("visudo -cf tmp failed, leaving live rules untouched: %1").arg(QString::fromLocal8Bit(visudo.readAllStandardError()).trimmed()));
            QProcess rm;
            rm.start(QStringLiteral("sudo"),
                     QStringList{QStringLiteral("-n"), QStringLiteral("rm"), QStringLiteral("-f"), tmp});
            rm.waitForFinished(5000);
            return false;
        }
    }
    {
        QProcess install;
        install.start(QStringLiteral("sudo"),
                      QStringList{QStringLiteral("-n"), QStringLiteral("install"), QStringLiteral("-m0440"), tmp, dest});
        if (!install.waitForFinished(5000) || install.exitCode() != 0) {
            msigcLog("sudoers", QStringLiteral("install drop-in failed: %1").arg(QString::fromLocal8Bit(install.readAllStandardError()).trimmed()));
            QProcess rm;
            rm.start(QStringLiteral("sudo"),
                     QStringList{QStringLiteral("-n"), QStringLiteral("rm"), QStringLiteral("-f"), tmp});
            rm.waitForFinished(5000);
            return false;
        }
    }
    {
        // Best-effort tmp cleanup; live rules are already installed.
        QProcess rm;
        rm.start(QStringLiteral("sudo"),
                 QStringList{QStringLiteral("-n"), QStringLiteral("rm"), QStringLiteral("-f"), tmp});
        rm.waitForFinished(5000);
    }
    msigcLog("sudoers", QStringLiteral("installed %1 for %2 -> %3").arg(dest, user, policy));
    return true;
}

/// Obtain sudo credentials. `sudo -n true` is the sole source of truth for
/// whether sudo will let us through: its own timestamp cache expires after
/// ~5 minutes idle, and a NOPASSWD sudoers rule makes the backend probe
/// always succeed. When both probes fail, show a GUI password dialog, run
/// `sudo -S -v` once to validate the password, then install a permanent
/// per-user drop-in (`/etc/sudoers.d/10-msi-gc-user`) so future `sudo -n`
/// calls succeed indefinitely across reboots.
static bool msigcAuthenticateSudo(QWidget *parent = nullptr) {
    Q_UNUSED(parent);
    // Auth check first: `sudo -n true` proves a fresh timestamp without
    // depending on the backend binary being installed. A per-binary NOPASSWD
    // rule (`/etc/sudoers.d/msi-gc` + `10-msi-gc-user`) does not cover `true`,
    // so also probe the exact write shape (`sudo -n <cli> led list`, a
    // harmless enumeration). Either success means elevated calls will go
    // through without a prompt. The probe uses the same binary the run path
    // will invoke (packaged when installed, dev fallback otherwise); the
    // sudoers rule itself is always the fixed policy path.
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
                    QStringList{QStringLiteral("-n"), msigcSudoCliPath(), QStringLiteral("led"), QStringLiteral("list")});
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
    if (verify.exitCode() != 0) {
        return false;
    }
    // Password is valid and the sudo timestamp is now fresh: bootstrap the
    // permanent rule. Best-effort — even if the install fails, this session
    // still works via the timestamp; the next launch will retry.
    if (!msigcInstallSudoersRule()) {
        msigcLog("sudoers", "bootstrap failed, falling back to timestamp auth");
    }
    return true;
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
                "Authentication was cancelled or failed.").arg(msigcSudoCliPath()));
        return QStringLiteral("error: sudo authentication required");
    }
    // Privileged invocation prefers the fixed policy path so the sudoers
    // Cmnd matches; in dev checkouts without /usr/bin/msi-gc it falls back
    // to $MSI_GC_BIN/PATH under timestamp auth.
    QStringList full = {QStringLiteral("-n"), msigcSudoCliPath()};
    full += args;
    msigcLog("run", QStringLiteral("sudo %1").arg(full.join(u' ')));
    QProcess p;
    p.start(QStringLiteral("sudo"), full);
    if (!p.waitForFinished(15000)) {
        msigcLog("run", "sudo msi-gc timed out");
        return QStringLiteral("error: sudo msi-gc backend timed out");
    }
    // Read each pipe once: a second readAll*() returns empty (buffer
    // consumed), which previously masked stderr as "(no output)".
    const int exitCode = p.exitCode();
    const QString out = QString::fromLocal8Bit(p.readAllStandardOutput()).trimmed();
    const QString err = QString::fromLocal8Bit(p.readAllStandardError()).trimmed();
    msigcLog(QStringLiteral("run exit=%1").arg(exitCode).toLocal8Bit().constData(),
             out.isEmpty() ? QStringLiteral("(empty stdout) | %1").arg(err.isEmpty() ? QStringLiteral("(empty stderr)") : err)
                           : out);
    if (out.isEmpty()) {
        if (err.isEmpty()) {
            return QStringLiteral("error: sudo %1 exited %2 with no output (backend missing or crashed?)")
                .arg(full.join(u' ')).arg(exitCode);
        }
        return QStringLiteral("error: ") + err;
    }
    return out;
}

#endif // MSIGC_SUDO_HELPER_H

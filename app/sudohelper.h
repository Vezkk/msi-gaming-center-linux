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

/// Cached across the session: once the user has entered their password and
/// `sudo -S -v` succeeded, `sudo -n` works without prompting until the sudo
/// timestamp expires.
static bool g_msigcSudoAuthenticated = false;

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

/// Obtain sudo credentials. Tries passwordless `sudo -n` first; if that fails
/// shows a GUI password dialog and runs `sudo -S -v` to cache a fresh
/// timestamp. Returns true when elevated calls will succeed.
static bool msigcAuthenticateSudo(QWidget *parent = nullptr) {
    Q_UNUSED(parent);
    if (g_msigcSudoAuthenticated) {
        return true;
    }
    // Passwordless path (e.g. /etc/sudoers.d/msi-gc installed).
    QProcess probe;
    probe.start(QStringLiteral("sudo"), QStringList{QStringLiteral("-n"), QStringLiteral("true")});
    const bool probeFinished = probe.waitForFinished(3000);
    msigcLog(QStringLiteral("probe sudo -n true finished=%1 exit=%2")
                 .arg(probeFinished).arg(probe.exitCode()).toLocal8Bit().constData(),
             QString::fromLocal8Bit(probe.readAllStandardError()).trimmed());
    if (probeFinished && probe.exitCode() == 0) {
        g_msigcSudoAuthenticated = true;
        return true;
    }
    const QString pass = msigcAskPassword();
    if (pass.isEmpty()) {
        msigcLog("ask dialog", "cancelled or empty");
        return false;
    }
    msigcLog("ask dialog", "got password, verifying with sudo -S -v");
    // Verify (and cache) with sudo -S -v.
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
    if (verify.exitCode() == 0) {
        g_msigcSudoAuthenticated = true;
        return true;
    }
    return false;
}

/// Elevated write path. Authenticates once (password dialog if needed), then
/// runs `sudo -n msi-gc …`. Shows a critical message box if authentication
/// fails. Returns the CLI output text.
static QString msigcRunSudoCli(const QStringList &args, QWidget *parent = nullptr) {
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
    msigcLog(QStringLiteral("run exit=%1").arg(p.exitCode()).toLocal8Bit().constData(),
             QString::fromLocal8Bit(p.readAllStandardError()).trimmed());
    QString out = QString::fromLocal8Bit(p.readAllStandardOutput()).trimmed();
    if (out.isEmpty()) {
        QString err = QString::fromLocal8Bit(p.readAllStandardError()).trimmed();
        return err.isEmpty() ? QStringLiteral("(no output)") : QStringLiteral("error: ") + err;
    }
    return out;
}

#endif // MSIGC_SUDO_HELPER_H

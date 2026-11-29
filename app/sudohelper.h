// SPDX-License-Identifier: MIT
// msi-gc authorization helper: native Polkit (pkexec) integration with
// silent authorization for active desktop sessions, zero password scraping.
//
// Reads (sensors, fan tach, led list, probe) run unprivileged via runCli().
// Writes (LED on/off, HDD, color, fan apply) elevate via runSudoCli().

#ifndef MSIGC_SUDO_HELPER_H
#define MSIGC_SUDO_HELPER_H

#include <QColor>
#include <QSettings>
#include <QString>
#include <QStringList>

class QWidget;

struct MsigcLedStatus {
    bool rgbOn{false};
    bool hddOn{false};
    QColor color{64, 0, 0};
    int mode{0};
    bool valid{false};
};

void msigcLog(const char *what, const QString &detail);
/// Append a failed unattended startup apply to the startup log. Returns false
/// only when the log cannot be opened.
bool msigcLogStartupApplyFailure(const QString &output);
QString msigcCliPath();

/// Unified user settings: org `msi-gc-linux`, app `msi-gc`.
QSettings msigcAppSettings();
/// One-time copy of legacy GUI/tray keys into the unified store. Idempotent.
void msigcMigrateLegacySettings();

QSettings msigcSharedLedSettings();
QString msigcNormalizeLedRgb(const QString &v);
QString msigcLedLastRgb(const QString &fallback = QStringLiteral("#400000"));
int msigcLedLastMode(int fallback = 0);
void msigcSetLedLast(const QString &rgb, int mode);
QString msigcSharedLedConfigPath();
bool msigcLedRgbOn(bool fallback = true);
void msigcSetLedRgbOn(bool on);
bool msigcLedHddOn(bool fallback = true);
void msigcSetLedHddOn(bool on);

QString msigcFanLastPoints(const QString &fallback = QString());
void msigcSetFanLastPoints(const QString &points);

QString msigcRunCli(const QStringList &args);
MsigcLedStatus msigcQueryLedStatus(const QString &bus = QStringLiteral("superio"));

QString msigcPolicyCliPath();
QString msigcSudoCliPath();
QString msigcFindDevAuthScript();
QString msigcGetCachedPassword();
void msigcClearPasswordCache();
bool msigcPromptAndCachePassword(QWidget *parent = nullptr);
bool msigcHasPolkit();
QString msigcRunSudoCli(const QStringList &args, QWidget *parent = nullptr);

#endif // MSIGC_SUDO_HELPER_H

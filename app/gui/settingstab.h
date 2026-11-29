// SPDX-License-Identifier: MIT
#ifndef MSIGC_SETTINGSTAB_H
#define MSIGC_SETTINGSTAB_H

#include <QWidget>

class QCheckBox;

/// Settings tab: log visibility, startup/exit behavior automation
/// (wired to the CLI), and a read-only security and paths info block.
class SettingsTab : public QWidget {
    Q_OBJECT
public:
    explicit SettingsTab(QWidget *parent = nullptr);

    bool isLogsEnabled() const;

signals:
    void logsToggled(bool on);

public slots:
    void setShowLogs(bool on);

private:
    QCheckBox *m_showLogs = nullptr;
    QCheckBox *m_ledOffOnExit = nullptr;
    QCheckBox *m_restoreFans = nullptr;
    QCheckBox *m_applyOnStart = nullptr;
    QCheckBox *m_applyFanOnStart = nullptr;
};

#endif // MSIGC_SETTINGSTAB_H

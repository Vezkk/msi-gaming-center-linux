// SPDX-License-Identifier: MIT
#ifndef MSIGC_MAINWINDOW_H
#define MSIGC_MAINWINDOW_H

#include <QMainWindow>

class QTabWidget;
class QString;
class QWidget;
class FanTab;
class LedTab;
class SettingsTab;

/// Main application window for MSI Gaming Center (Linux).
/// Houses the Fan, LED, and Settings tabs and coordinates log visibility.
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);

    FanTab *fanTab() const { return m_fans; }
    LedTab *ledTab();
    SettingsTab *settingsTab();

private slots:
    void onTabChanged(int index);
    void onLogsToggled(bool on);

private:
    void ensureLedTab();
    void ensureSettingsTab();
    void replaceTab(int index, QWidget *widget, const QString &label);

    QTabWidget *m_tabs = nullptr;
    FanTab *m_fans = nullptr;
    LedTab *m_led = nullptr;
    SettingsTab *m_settings = nullptr;
    bool m_logsEnabled = false;
};

#endif // MSIGC_MAINWINDOW_H

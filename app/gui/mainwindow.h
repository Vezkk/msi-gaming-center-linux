#ifndef MSIGC_MAINWINDOW_H
#define MSIGC_MAINWINDOW_H

#include <QMainWindow>

class QTabWidget;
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
    LedTab *ledTab() const { return m_led; }
    SettingsTab *settingsTab() const { return m_settings; }

private:
    QTabWidget *m_tabs = nullptr;
    FanTab *m_fans = nullptr;
    LedTab *m_led = nullptr;
    SettingsTab *m_settings = nullptr;
};

#endif // MSIGC_MAINWINDOW_H

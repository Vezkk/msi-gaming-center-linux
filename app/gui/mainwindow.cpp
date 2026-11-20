#include "mainwindow.h"
#include "fantab.h"
#include "ledtab.h"
#include "settingstab.h"

#include <QSettings>
#include <QTabWidget>

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("MSI Gaming Center (Linux) — v1"));

    m_tabs = new QTabWidget(this);

    QSettings store;
    const bool showLogs = store.value(QStringLiteral("logs/enabled"), false).toBool();

    m_fans = new FanTab(this);
    m_tabs->addTab(m_fans, tr("Fans"));

    m_led = new LedTab(this);
    m_tabs->addTab(m_led, tr("LED"));

    m_settings = new SettingsTab(this);
    m_tabs->addTab(m_settings, tr("Settings"));

    m_fans->setLogsVisible(showLogs);
    m_led->setLogsVisible(showLogs);

    connect(m_settings, &SettingsTab::logsToggled, m_fans, &FanTab::setLogsVisible);
    connect(m_settings, &SettingsTab::logsToggled, m_led, &LedTab::setLogsVisible);

    setCentralWidget(m_tabs);
    resize(720, 520);
}

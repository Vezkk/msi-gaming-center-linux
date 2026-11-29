// SPDX-License-Identifier: MIT
#include "mainwindow.h"
#include "fantab.h"
#include "ledtab.h"
#include "settingstab.h"

#include "../sudohelper.h"

#include <QSettings>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QWidget>

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent) {
    setWindowTitle(QStringLiteral("MSI Gaming Center Linux"));

    m_tabs = new QTabWidget(this);

    QSettings store = msigcAppSettings();
    m_logsEnabled = store.value(QStringLiteral("logs/enabled"), false).toBool();

    // Fans is the landing tab and restores the saved curve at construction;
    // LED and Settings are created on first use to reduce startup memory.
    m_fans = new FanTab(this);
    m_fans->setLogsVisible(m_logsEnabled);
    m_tabs->addTab(m_fans, tr("Fans"));
    m_tabs->addTab(new QWidget(this), tr("LED"));
    m_tabs->addTab(new QWidget(this), tr("Settings"));

    connect(m_tabs, &QTabWidget::currentChanged, this, &MainWindow::onTabChanged);

    setCentralWidget(m_tabs);
    resize(720, 520);
}

LedTab *MainWindow::ledTab() {
    ensureLedTab();
    return m_led;
}

SettingsTab *MainWindow::settingsTab() {
    ensureSettingsTab();
    return m_settings;
}

void MainWindow::onTabChanged(int index) {
    if (index == 1) ensureLedTab();
    else if (index == 2) ensureSettingsTab();
}

void MainWindow::onLogsToggled(bool on) {
    m_logsEnabled = on;
    if (m_fans) m_fans->setLogsVisible(on);
    if (m_led) m_led->setLogsVisible(on);
}

void MainWindow::ensureLedTab() {
    if (m_led) return;
    auto *led = new LedTab(this);
    led->setLogsVisible(m_logsEnabled);
    m_led = led; // set before replaceTab, which changes the current index
    replaceTab(1, led, tr("LED"));
}

void MainWindow::ensureSettingsTab() {
    if (m_settings) return;
    auto *settings = new SettingsTab(this);
    m_settings = settings;
    replaceTab(2, settings, tr("Settings"));
    connect(m_settings, &SettingsTab::logsToggled, this, &MainWindow::onLogsToggled);
}

void MainWindow::replaceTab(int index, QWidget *widget, const QString &label) {
    QWidget *placeholder = m_tabs->widget(index);
    // removeTab/insertTab move the current index; suppress currentChanged so
    // replacing one placeholder cannot construct the other tab.
    const bool wasCurrent = m_tabs->currentIndex() == index;
    const QSignalBlocker blocker(m_tabs);
    m_tabs->removeTab(index);
    m_tabs->insertTab(index, widget, label);
    if (wasCurrent) m_tabs->setCurrentIndex(index);
    delete placeholder;
}

// SPDX-License-Identifier: MIT
#ifndef MSIGC_LEDTAB_H
#define MSIGC_LEDTAB_H

#include <QColor>
#include <QFileSystemWatcher>
#include <QTimer>
#include <QWidget>

class QComboBox;
class QGridLayout;
class QGroupBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class ToggleSwitch;

/// LED control panel: power toggles, live color indicator, quick colors and
/// favorites. Every change applies automatically in real time — there is no
/// manual Apply button. The log view stays hidden until Settings -> Enable
/// logs turns it on.
class LedTab : public QWidget {
    Q_OBJECT
public:
    explicit LedTab(QWidget *parent = nullptr);

    ToggleSwitch *rgbToggle() const { return m_rgbToggle; }
    QLabel *rgbStateLabel() const { return m_rgbState; }
    ToggleSwitch *hddToggle() const { return m_hddToggle; }
    QLabel *hddStateLabel() const { return m_hddState; }

    int currentMode() const;
    QPushButton *effectButton(int mode) const;
    void setEffectMode(int mode);

    static void updateToggleStyle(ToggleSwitch *sw, QLabel *state, bool on);
    static void revertToggle(ToggleSwitch *sw, QLabel *state, bool attemptedOn);

    static int runToggleSelfTest();
    static int runEffectButtonsSelfTest();
    static int runStateSyncSelfTest();

public slots:
    void syncFromExternalState();
    void refresh();
    void setLogsVisible(bool on);

private slots:
    void colorChanged();
    void onEffectButtonClicked(int mode);
    void doAutoApply();
    void pickColor();
    void toggleRgb(bool on);
    void toggleHdd(bool on);
    void favoriteClicked(int index);
    void favoriteContextMenu(int index, const QPoint &pos);

private:
    static QPushButton *makeColorButton(const QString &text, const QColor &c,
                                        const QString &hint = QString());
    static QString buttonStyle(bool checkable, bool chip);
    QString applyNow(const QColor &c, int mode, bool force = false);
    void changeColor(const QColor &c, int mode);
    void setColor(const QColor &c);

    void setFavorite(int index);
    void editFavorite(int index);
    void clearFavorite(int index);
    void loadFavorites();
    void saveFavorites();
    void refreshFavorites();
    bool editFavoriteDialog(int index);

    QString rgbHex() const;
    void updateSwatch();
    void setStatus(const QString &text, bool error = false);
    void ensureDiagnostics();

    struct Fav {
        QString name;
        QColor color;
        bool used = false;
    };

    QPlainTextEdit *m_view = nullptr;
    QGroupBox *m_diagnostics = nullptr;
    QComboBox *m_bus = nullptr;
    QPushButton *m_effectBtns[3] = {nullptr, nullptr, nullptr};
    QColor m_color{64, 0, 0};
    QLabel *m_swatch = nullptr;
    QLabel *m_hexLabel = nullptr;
    QLabel *m_statusLabel = nullptr;
    ToggleSwitch *m_rgbToggle = nullptr;
    ToggleSwitch *m_hddToggle = nullptr;
    QLabel *m_rgbState = nullptr;
    QLabel *m_hddState = nullptr;
    QPushButton *m_refreshBtn = nullptr;
    QPushButton *m_favBtns[10] = {nullptr};
    QGridLayout *m_favGrid = nullptr;
    Fav m_favs[10] = {};
    QTimer m_applyTimer;
    QString m_lastAppliedKey;
    QFileSystemWatcher m_stateWatcher;
};

#endif // MSIGC_LEDTAB_H

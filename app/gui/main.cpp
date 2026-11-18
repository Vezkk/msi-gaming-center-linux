// msi-gc-gui: Qt6 control-panel shell for the MSI Gaming Center Linux port.
// Tabs shell out to the `msi-gc` Rust CLI (see ../crates/cli).
// Reads are free; writes (LED Apply, LED on/off, HDD LED, Fan Apply) shell out
// with --allow-writes and the backend still enforces its own WriteGate
// (root + MSI model match), so they fail closed with a clear message.
// Log style: every tab's CLI output area is HIDDEN unless the user enables
// "Enable logs" in the Settings tab; then the log appears under the buttons.

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QColor>
#include <QColorDialog>
#include <QEnterEvent>
#include <QFocusEvent>
#include <QFontMetrics>
#include <QComboBox>
#include <QDebug>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileSystemWatcher>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPaintEvent>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPoint>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <cmath>
#include <cstdlib>
#include <unistd.h>

#include "../sudohelper.h"

static void setSetting(const QString &key, const QVariant &value) {
    QSettings s;
    s.setValue(key, value);
}

class SettingsTab;

/// KDE Desktop-style sliding switch (same look as the circled "Enter UEFI
/// firmware settings" toggle in System Settings): 2:1 indicator, track with
/// height/6 margins, semi-transparent highlight overlay when on, Button-themed
/// handle. Geometry and colors mirror
/// org/kde/desktop/private/SwitchIndicator.qml so it tracks the palette
/// (dark/light) instead of using a fixed green.
class ToggleSwitch : public QAbstractButton {
    Q_OBJECT
public:
    explicit ToggleSwitch(QWidget *parent = nullptr) : QAbstractButton(parent) {
        setCheckable(true);
        setChecked(false);
        setFixedSize(40, 20);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
    }
    QSize sizeHint() const override { return QSize(40, 20); }

protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const bool on = isChecked();
        if (!isEnabled()) {
            p.setOpacity(0.6);
        }
        const QPalette &pal = palette();
        const QColor bg = pal.button().color(); // Kirigami Button background
        const QColor fg = pal.buttonText().color(); // Kirigami Button text
        const QColor hl = pal.highlight().color(); // Kirigami highlight
        const bool hover = underMouse() || hasFocus();

        auto blend = [](const QColor &a, const QColor &b, qreal t) {
            return QColor::fromRgbF(a.redF() * (1.0 - t) + b.redF() * t,
                                    a.greenF() * (1.0 - t) + b.greenF() * t,
                                    a.blueF() * (1.0 - t) + b.blueF() * t,
                                    1.0);
        };

        // Track: full width, top/bottom margins of height/6 (like QML inactive).
        const qreal margin = std::floor(height() / 6.0);
        const QRectF trackRect(0.0, margin, width(), height() - 2.0 * margin);
        const qreal radius = trackRect.height() / 2.0;
        // QML: tint(text, alpha(bg, 0.9)) ~= 90% bg + 10% text.
        const QColor trackBase = blend(bg, fg, 0.1);
        // QML off border: interpolation(bg, text, frameContrast ~0.3); on: highlight.
        const QColor trackBorder = on ? hl : blend(bg, fg, 0.3);

        p.setPen(QPen(trackBorder, 1.0));
        p.setBrush(trackBase);
        p.drawRoundedRect(trackRect.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);

        // Handle geometry: diameter = full height, sliding edge to edge.
        const qreal knobD = height();
        const qreal knobX = on ? (width() - knobD) : 0.0;
        const qreal handleRight = knobX + knobD;

        // Active overlay: highlight at 50% from track left to handle right.
        if (on) {
            QColor active = hl;
            active.setAlphaF(0.5);
            p.setPen(Qt::NoPen);
            p.setBrush(active);
            const QRectF overlay(trackRect.left(), trackRect.top(),
                                 handleRight - trackRect.left(), trackRect.height());
            p.drawRoundedRect(overlay, radius, radius);
            // Re-stroke the border on top so the highlight edge stays crisp.
            p.setPen(QPen(trackBorder, 1.0));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(trackRect.adjusted(0.5, 0.5, -0.5, -0.5), radius, radius);
        }

        // Handle: Button background, grey border (highlight-tinted on hover/focus).
        const QColor handleBg = bg;
        const QColor handleBorder = hover ? hl : blend(bg, fg, 0.3);
        p.setPen(QPen(handleBorder, 1.0));
        p.setBrush(handleBg);
        p.drawEllipse(QRectF(knobX + 0.5, 0.5, knobD - 1.0, knobD - 1.0));
    }
    void checkStateSet() override {
        QAbstractButton::checkStateSet();
        update();
    }
    void enterEvent(QEnterEvent *e) override {
        QAbstractButton::enterEvent(e);
        update();
    }
    void leaveEvent(QEvent *e) override {
        QAbstractButton::leaveEvent(e);
        update();
    }
    void focusInEvent(QFocusEvent *e) override {
        QAbstractButton::focusInEvent(e);
        update();
    }
    void focusOutEvent(QFocusEvent *e) override {
        QAbstractButton::focusOutEvent(e);
        update();
    }
};

/// LED control panel: power toggles, live color indicator, quick colors and
/// favorites. Every change applies automatically in real time — there is no
/// manual Apply button. The log view stays hidden until Settings -> Enable
/// logs turns it on (it then appears under these buttons).
class LedTab : public QWidget {
    Q_OBJECT
public:
    explicit LedTab(QWidget *parent = nullptr) : QWidget(parent) {
        auto *layout = new QVBoxLayout(this);
        layout->setSpacing(8);

        // ---- Power toggles (Firmware-style switches) ----
        auto *lightsGroup = new QGroupBox(tr("Lights"), this);
        auto *lightsLayout = new QVBoxLayout(lightsGroup);
        auto *rgbPowerRow = new QHBoxLayout();
        auto *rgbLabel = new QLabel(tr("&RGB Lights:"), this);
        rgbPowerRow->addWidget(rgbLabel);
        m_rgbToggle = new ToggleSwitch(this);
        m_rgbToggle->setText(tr("RGB Lights"));
        m_rgbToggle->setAccessibleName(tr("RGB Lights"));
        m_rgbToggle->setToolTip(tr("Turn RGB lights on/off"));
        rgbLabel->setBuddy(m_rgbToggle);
        rgbPowerRow->addWidget(m_rgbToggle);
        m_rgbState = new QLabel(tr("Off"), this);
        rgbPowerRow->addWidget(m_rgbState);
        rgbPowerRow->addStretch();
        lightsLayout->addLayout(rgbPowerRow);
        auto *hddPowerRow = new QHBoxLayout();
        auto *hddLabel = new QLabel(tr("&HDD Activity:"), this);
        hddPowerRow->addWidget(hddLabel);
        m_hddToggle = new ToggleSwitch(this);
        m_hddToggle->setText(tr("HDD Activity"));
        m_hddToggle->setAccessibleName(tr("HDD Activity"));
        m_hddToggle->setToolTip(tr("Turn HDD activity LED on/off"));
        hddLabel->setBuddy(m_hddToggle);
        hddPowerRow->addWidget(m_hddToggle);
        m_hddState = new QLabel(tr("Off"), this);
        hddPowerRow->addWidget(m_hddState);
        hddPowerRow->addStretch();
        lightsLayout->addLayout(hddPowerRow);
        // Fix state-label width to the wider of On/Off so toggling never
        // reflows the row (translations included).
        {
            const QFontMetrics fm(m_rgbState->font());
            const int w = qMax(fm.horizontalAdvance(tr("On")), fm.horizontalAdvance(tr("Off"))) + 8;
            m_rgbState->setFixedWidth(w);
            m_hddState->setFixedWidth(w);
        }
        layout->addWidget(lightsGroup);
        updateToggleStyle(m_rgbToggle, m_rgbState, false);
        updateToggleStyle(m_hddToggle, m_hddState, false);

        // ---- Active color indicator ----
        auto *activeRow = new QHBoxLayout();
        activeRow->addWidget(new QLabel(tr("Active color:"), this));
        m_swatch = new QLabel(this);
        m_swatch->setFixedSize(34, 22);
        m_swatch->setFrameShape(QLabel::Box);
        m_hexLabel = new QLabel(QStringLiteral("#400000"), this);
        m_hexLabel->setMinimumWidth(70);
        auto *pickBtn = new QPushButton(tr("Pick color…"), this);
        activeRow->addWidget(m_swatch);
        activeRow->addWidget(m_hexLabel);
        activeRow->addWidget(pickBtn);
        activeRow->addStretch();
        layout->addLayout(activeRow);

        // ---- Bus / mode (secondary) ----
        auto *modeRow = new QHBoxLayout();
        modeRow->addWidget(new QLabel(tr("Bus:"), this));
        m_bus = new QComboBox(this);
        m_bus->addItem(QStringLiteral("superio")); // this PC's Super-IO path
        m_bus->addItem(QStringLiteral("hid"));     // MCU LED-bar boards
        modeRow->addWidget(m_bus);
        modeRow->addSpacing(8);
        modeRow->addWidget(new QLabel(tr("Effects:"), this));

        static const struct {
            const char *label;
            const char *tooltip;
        } effectDefs[3] = {
            {"Static", "Static solid color (mode 0)"},
            {"Rainbow", "Rainbow cycle effect (mode 1)"},
            {"Breathing", "Breathing pulse effect (mode 2)"}
        };

        for (int i = 0; i < 3; ++i) {
            auto *btn = new QPushButton(tr(effectDefs[i].label), this);
            btn->setCheckable(true);
            btn->setCursor(Qt::PointingHandCursor);
            btn->setToolTip(tr(effectDefs[i].tooltip));
            btn->setAccessibleName(tr(effectDefs[i].label));
            btn->setStyleSheet(QStringLiteral(
                "QPushButton {"
                "  padding: 3px 10px;"
                "  border: 1px solid palette(mid);"
                "  border-radius: 4px;"
                "  background-color: palette(button);"
                "  color: palette(button-text);"
                "}"
                "QPushButton:hover {"
                "  border-color: palette(highlight);"
                "}"
                "QPushButton:checked {"
                "  background-color: palette(highlight);"
                "  color: palette(highlighted-text);"
                "  font-weight: bold;"
                "  border-color: palette(highlight);"
                "}"
            ));
            m_effectBtns[i] = btn;
            modeRow->addWidget(btn);
            connect(btn, &QPushButton::clicked, this, [this, i]() { onEffectButtonClicked(i); });
        }
        modeRow->addStretch();
        layout->addLayout(modeRow);

        // ---- RGB spinboxes ----
        auto *rgbRow = new QHBoxLayout();
        rgbRow->addWidget(new QLabel(tr("RGB:"), this));
        static const char *const names[3] = {"R:", "G:", "B:"};
        for (int i = 0; i < 3; ++i) {
            m_rgb[i] = new QSpinBox(this);
            m_rgb[i]->setRange(0, 255);
            m_rgb[i]->setPrefix(QString::fromLatin1(names[i]));
            // Sensible default: dim red (single-zone, low-brightness first try).
            m_rgb[i]->setValue(i == 0 ? 64 : 0);
            rgbRow->addWidget(m_rgb[i]);
            connect(m_rgb[i], &QSpinBox::valueChanged, this, &LedTab::colorChanged);
        }
        rgbRow->addStretch();
        layout->addLayout(rgbRow);

        // ---- Quick colors ----
        auto *qcGroup = new QGroupBox(tr("Quick colors (click to apply)"), this);
        auto *qc = new QGridLayout(qcGroup);
        static const struct { const char *name; int r, g, b; } quick[] = {
            {"Red", 255, 0, 0}, {"Green", 0, 255, 0}, {"Blue", 0, 0, 255},
            {"White", 255, 255, 255}, {"Yellow", 255, 255, 0},
            {"Cyan", 0, 255, 255}, {"Magenta", 255, 0, 255},
            {"Orange", 255, 165, 0}, {"Purple", 128, 0, 128}, {"Pink", 255, 192, 203}
        };
        const int cols = 5;
        const int quickCount = sizeof(quick) / sizeof(quick[0]);
        for (int i = 0; i < quickCount; ++i) {
            QColor c(quick[i].r, quick[i].g, quick[i].b);
            auto *btn = makeColorButton(quick[i].name, c);
            connect(btn, &QPushButton::clicked, this, [this, c] { applyNow(c, 0); });
            qc->addWidget(btn, i / cols, i % cols);
        }
        layout->addWidget(qcGroup);

        // ---- Favorites ----
        auto *favGroup = new QGroupBox(tr("Favorites (left-click apply, right-click edit)"), this);
        m_favGrid = new QGridLayout(favGroup);
        m_favGrid->setSpacing(6);
        for (int i = 0; i < 10; ++i) {
            m_favs[i].used = false;
            m_favBtns[i] = makeColorButton(QStringLiteral("Empty %1").arg(i + 1), QColor(70, 70, 70));
            m_favBtns[i]->setProperty("favIndex", i);
            connect(m_favBtns[i], &QPushButton::clicked, this, [this, i] { favoriteClicked(i); });
            m_favBtns[i]->setContextMenuPolicy(Qt::CustomContextMenu);
            connect(m_favBtns[i], &QWidget::customContextMenuRequested, this,
                    [this, i](const QPoint &pos) { favoriteContextMenu(i, pos); });
            m_favGrid->addWidget(m_favBtns[i], i / cols, i % cols);
        }
        layout->addWidget(favGroup);

        // ---- Always-visible status line ----
        m_statusLabel = new QLabel(tr("Ready"), this);
        m_statusLabel->setStyleSheet(QStringLiteral("color: palette(text); font-size: 12px;"));
        m_statusLabel->setWordWrap(true);
        layout->addWidget(m_statusLabel);

        // ---- Refresh + log ----
        m_refreshBtn = new QPushButton(tr("Refresh"), this);
        m_view = new QPlainTextEdit(this);
        m_view->setReadOnly(true);
        m_view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        layout->addWidget(m_refreshBtn);
        layout->addWidget(m_view);

        connect(m_refreshBtn, &QPushButton::clicked, this, &LedTab::refresh);
        connect(pickBtn, &QPushButton::clicked, this, &LedTab::pickColor);
        connect(m_rgbToggle, &QAbstractButton::toggled, this, &LedTab::toggleRgb);
        connect(m_hddToggle, &QAbstractButton::toggled, this, &LedTab::toggleHdd);

        m_applyTimer.setSingleShot(true);
        connect(&m_applyTimer, &QTimer::timeout, this, &LedTab::doAutoApply);

        loadFavorites();
        refreshFavorites();

        // Watch shared LED config file and its directory for external changes
        const QString confPath = msigcSharedLedConfigPath();
        const QFileInfo fi(confPath);
        QDir().mkpath(fi.absolutePath());
        if (QFile::exists(confPath)) {
            m_stateWatcher.addPath(confPath);
        }
        m_stateWatcher.addPath(fi.absolutePath());

        auto rewatchAndSync = [this, confPath](const QString &) {
            if (!m_stateWatcher.files().contains(confPath) && QFile::exists(confPath)) {
                m_stateWatcher.addPath(confPath);
            }
            syncFromExternalState();
        };
        connect(&m_stateWatcher, &QFileSystemWatcher::fileChanged, this, rewatchAndSync);
        connect(&m_stateWatcher, &QFileSystemWatcher::directoryChanged, this, rewatchAndSync);

        syncFromExternalState();
    }
public slots:
    void syncFromExternalState() {
        const MsigcLedStatus status = msigcQueryLedStatus(m_bus ? m_bus->currentText() : QStringLiteral("superio"));
        updateToggleStyle(m_rgbToggle, m_rgbState, status.rgbOn);
        updateToggleStyle(m_hddToggle, m_hddState, status.hddOn);
        if (status.color.isValid() && status.color != QColor(0, 0, 0)) {
            for (int i = 0; i < 3; ++i) {
                if (m_rgb[i]) {
                    const bool blocked = m_rgb[i]->blockSignals(true);
                    m_rgb[i]->setValue(i == 0 ? status.color.red() : (i == 1 ? status.color.green() : status.color.blue()));
                    m_rgb[i]->blockSignals(blocked);
                }
            }
            updateSwatch();
        } else {
            const QColor last = QColor(msigcLedLastRgb());
            if (last.isValid()) {
                for (int i = 0; i < 3; ++i) {
                    if (m_rgb[i]) {
                        const bool blocked = m_rgb[i]->blockSignals(true);
                        m_rgb[i]->setValue(i == 0 ? last.red() : (i == 1 ? last.green() : last.blue()));
                        m_rgb[i]->blockSignals(blocked);
                    }
                }
                updateSwatch();
            }
        }
        if (status.mode >= 0 && status.mode <= 2) {
            setEffectMode(status.mode);
        }
    }
    void refresh() { m_view->setPlainText(msigcRunCli({QStringLiteral("led"), QStringLiteral("list")})); setStatus(tr("Refreshed")); }
    void setLogsVisible(bool on) {
        m_view->setVisible(on);
        m_refreshBtn->setEnabled(on);
        if (on) refresh();
    }
public:
    ToggleSwitch *rgbToggle() const { return m_rgbToggle; }
    QLabel *rgbStateLabel() const { return m_rgbState; }
    ToggleSwitch *hddToggle() const { return m_hddToggle; }
    QLabel *hddStateLabel() const { return m_hddState; }
    int currentMode() const {
        if (m_effectBtns[1] && m_effectBtns[1]->isChecked()) return 1;
        if (m_effectBtns[2] && m_effectBtns[2]->isChecked()) return 2;
        return 0;
    }
    QPushButton *effectButton(int mode) const {
        if (mode >= 0 && mode < 3) return m_effectBtns[mode];
        return nullptr;
    }
    void setEffectMode(int mode) {
        for (int i = 0; i < 3; ++i) {
            if (m_effectBtns[i]) {
                const bool blocked = m_effectBtns[i]->blockSignals(true);
                m_effectBtns[i]->setChecked(i == mode);
                m_effectBtns[i]->blockSignals(blocked);
            }
        }
    }
private slots:
    /// User tweaked a spinbox or an effect button: debounce, then apply live.
    void colorChanged() { m_applyTimer.start(200); }
    void onEffectButtonClicked(int mode) {
        if (mode < 0 || mode > 2) return;
        QPushButton *btn = m_effectBtns[mode];
        if (!btn) return;

        static const char *const effectNames[] = {"Static", "Rainbow", "Breathing"};
        const bool enabled = btn->isChecked();
        if (enabled) {
            for (int i = 0; i < 3; ++i) {
                if (i != mode && m_effectBtns[i]) {
                    const bool blocked = m_effectBtns[i]->blockSignals(true);
                    m_effectBtns[i]->setChecked(false);
                    m_effectBtns[i]->blockSignals(blocked);
                }
            }
            setStatus(tr("%1 effect enabled").arg(QString::fromLatin1(effectNames[mode])), false);
        } else {
            if (mode == 0) {
                // Static mode is the baseline and cannot be toggled off
                const bool blocked = btn->blockSignals(true);
                btn->setChecked(true);
                btn->blockSignals(blocked);
                return;
            }
            if (m_effectBtns[0]) {
                const bool blocked = m_effectBtns[0]->blockSignals(true);
                m_effectBtns[0]->setChecked(true);
                m_effectBtns[0]->blockSignals(blocked);
            }
            setStatus(tr("%1 effect disabled").arg(QString::fromLatin1(effectNames[mode])), false);
        }
        colorChanged();
    }
    void doAutoApply() {
        QColor c(m_rgb[0]->value(), m_rgb[1]->value(), m_rgb[2]->value());
        applyNow(c, currentMode());
    }
    void pickColor() {
        const QColor current(m_rgb[0]->value(), m_rgb[1]->value(), m_rgb[2]->value());
        const QColor c = QColorDialog::getColor(current, this, tr("Pick LED color"));
        if (!c.isValid()) {
            return; // cancelled — keep current values
        }
        applyNow(c, currentMode());
    }
    void toggleRgb(bool on) {
        msigcLog("toggleRgb", on ? "clicked ON" : "clicked OFF");
        QString out;
        const bool superio = (m_bus->currentText() == QStringLiteral("superio"));
        if (on) {
            // Vendor "on" is a restore: re-apply the color+mode the panel
            // shows (the engine parks on off; bit 3 alone is not the gate).
            const QColor c(m_rgb[0]->value(), m_rgb[1]->value(), m_rgb[2]->value());
            out = applyNow(c, currentMode(), /*force=*/true);
        } else if (superio) {
            out = msigcRunSudoCli({QStringLiteral("led"), QStringLiteral("off"),
                                   QStringLiteral("--bus=superio"), QStringLiteral("--allow-writes")}, this);
        } else {
            // HID boards have no `led off`: black via the same bus/mode path
            // as `applyNow` so on/off stay on one backend — but without
            // touching the panel spinboxes/persist, so ON restores the color.
            QStringList a = {QStringLiteral("led"), QStringLiteral("set"),
                             QStringLiteral("--bus=hid"),
                             QStringLiteral("--rgb=000000"),
                             QStringLiteral("--allow-writes")};
            out = msigcRunSudoCli(a, this);
        }
        const bool ok = out.startsWith(QStringLiteral("superio led"))
            || out.startsWith(QStringLiteral("led report sent"));
        if (ok) {
            updateToggleStyle(m_rgbToggle, m_rgbState, on);
            msigcSetLedRgbOn(on);
            setStatus(on ? tr("RGB lights on") : tr("RGB lights off"), false);
        } else {
            revertToggle(m_rgbToggle, m_rgbState, on); // revert: command failed
            if (!on && out != QStringLiteral("(no change)")) {
                QMessageBox::warning(this, tr("MSI Gaming Center — write failed"), out);
            }
            setStatus(out, true);
        }
        m_view->setPlainText(out);
    }
    void toggleHdd(bool on) {
        msigcLog("toggleHdd", on ? "clicked ON" : "clicked OFF");
        const QString out = msigcRunSudoCli({QStringLiteral("led"), QStringLiteral("hdd"),
                                        on ? QStringLiteral("--on") : QStringLiteral("--off"),
                                        QStringLiteral("--allow-writes")}, this);
        const bool ok = out.startsWith(QStringLiteral("hdd led"));
        if (ok) {
            updateToggleStyle(m_hddToggle, m_hddState, on);
            msigcSetLedHddOn(on);
            setStatus(tr("HDD activity %1").arg(on ? tr("on") : tr("off")), false);
        } else {
            revertToggle(m_hddToggle, m_hddState, on);
            QMessageBox::warning(this, tr("MSI Gaming Center — write failed"), out);
            setStatus(out, true);
        }
        m_view->setPlainText(out);
    }
    void favoriteClicked(int index) {
        if (!m_favs[index].used) {
            setFavorite(index);
            return;
        }
        applyNow(m_favs[index].color, currentMode());
    }
    void favoriteContextMenu(int index, const QPoint &pos) {
        QMenu menu(this);
        if (m_favs[index].used) {
            menu.addAction(tr("Apply"), this, [this, index] { favoriteClicked(index); });
            menu.addAction(tr("Edit…"), this, [this, index] { editFavorite(index); });
            menu.addAction(tr("Clear"), this, [this, index] { clearFavorite(index); });
        } else {
            menu.addAction(tr("Save current color as “%1”").arg(index + 1), this,
                           [this, index] { setFavorite(index); });
        }
        menu.exec(m_favBtns[index]->mapToGlobal(pos));
    }
    void setFavorite(int index) { editFavoriteDialog(index); refreshFavorites(); saveFavorites(); }
    void editFavorite(int index) { editFavoriteDialog(index); refreshFavorites(); saveFavorites(); }
    void clearFavorite(int index) {
        m_favs[index].used = false;
        refreshFavorites();
        saveFavorites();
    }
public:
    static void updateToggleStyle(ToggleSwitch *sw, QLabel *state, bool on) {
        Q_ASSERT(sw && state);
        if (!sw || !state) {
            return;
        }
        const bool blocked = sw->blockSignals(true);
        sw->setChecked(on);
        sw->blockSignals(blocked);
        sw->update();
        state->setText(on ? QCoreApplication::translate("LedTab", "On")
                          : QCoreApplication::translate("LedTab", "Off"));
    }
    static void revertToggle(ToggleSwitch *sw, QLabel *state, bool attemptedOn) {
        Q_ASSERT(sw && state);
        if (!sw || !state) {
            return;
        }
        // Attempt failed: move the switch back without re-emitting toggled.
        updateToggleStyle(sw, state, !attemptedOn);
    }
    /// Offscreen regression test for the revert contract and the switch
    /// geometry/paint. Run headless with:
    ///   QT_QPA_PLATFORM=offscreen msi-gc-gui --selftest
    /// Returns 0 on success.
    static int runToggleSelfTest() {
        const QString onText = QCoreApplication::translate("LedTab", "On");
        const QString offText = QCoreApplication::translate("LedTab", "Off");
        auto renderSwitch = [](bool checked, bool enabled) {
            ToggleSwitch sw;
            sw.setChecked(checked);
            sw.setEnabled(enabled);
            sw.resize(sw.sizeHint());
            sw.show();
            QImage img(sw.size(), QImage::Format_ARGB32);
            img.fill(Qt::transparent);
            sw.render(&img);
            return img;
        };
        auto imagesDiffer = [](const QImage &a, const QImage &b) {
            if (a.size() != b.size()) {
                return true;
            }
            int diff = 0;
            for (int y = 0; y < a.height(); ++y) {
                const auto *la = reinterpret_cast<const QRgb *>(a.constScanLine(y));
                const auto *lb = reinterpret_cast<const QRgb *>(b.constScanLine(y));
                for (int x = 0; x < a.width(); ++x) {
                    if (la[x] != lb[x] && ++diff > 10) {
                        return true;
                    }
                }
            }
            return false;
        };
        // Geometry: 2:1 indicator, handle diameter == height, track margins
        // height/6 (mirrors org/kde/desktop/private/SwitchIndicator.qml).
        {
            ToggleSwitch sw;
            if (sw.sizeHint() != QSize(40, 20) || sw.size() != QSize(40, 20)) {
                qWarning() << "selftest: ToggleSwitch geometry changed";
                return 1;
            }
        }
        // Paint: on/off/disabled must render distinctly offscreen.
        if (!imagesDiffer(renderSwitch(false, true), renderSwitch(true, true))
            || !imagesDiffer(renderSwitch(false, true), renderSwitch(false, false))) {
            qWarning() << "selftest: ToggleSwitch paint indistinguishable across states";
            return 1;
        }
        // Revert contract, ON-attempt direction: user false->true emits once,
        // failed write must restore true->false silently with label Off.
        {
            ToggleSwitch sw;
            QLabel state;
            int toggledCount = 0;
            QObject::connect(&sw, &QAbstractButton::toggled, &sw,
                             [&toggledCount](bool) { ++toggledCount; });
            updateToggleStyle(&sw, &state, false);
            if (toggledCount != 0 || sw.isChecked() || state.text() != offText) {
                qWarning() << "selftest: updateToggleStyle(off) failed";
                return 1;
            }
            sw.setChecked(true); // simulated user click
            if (toggledCount != 1 || !sw.isChecked()) {
                qWarning() << "selftest: expected one user toggled(true)";
                return 1;
            }
            revertToggle(&sw, &state, true);
            if (toggledCount != 1 || sw.isChecked() || state.text() != offText) {
                qWarning() << "selftest: revertToggle(true) re-emitted or out of sync";
                return 1;
            }
        }
        // Mirror direction: user true->false emits once, failed write must
        // restore false->true silently with label On.
        {
            ToggleSwitch sw;
            QLabel state;
            int toggledCount = 0;
            QObject::connect(&sw, &QAbstractButton::toggled, &sw,
                             [&toggledCount](bool) { ++toggledCount; });
            updateToggleStyle(&sw, &state, true);
            if (toggledCount != 0 || !sw.isChecked() || state.text() != onText) {
                qWarning() << "selftest: updateToggleStyle(on) failed";
                return 1;
            }
            sw.setChecked(false); // simulated user click
            if (toggledCount != 1 || sw.isChecked()) {
                qWarning() << "selftest: expected one user toggled(false)";
                return 1;
            }
            revertToggle(&sw, &state, false);
            if (toggledCount != 1 || !sw.isChecked() || state.text() != onText) {
                qWarning() << "selftest: revertToggle(false) re-emitted or out of sync";
                return 1;
            }
        }
        return 0;
    }

    /// Offscreen regression test for the effect toggle buttons:
    /// verify that buttons are interactive checkable buttons, direct enable,
    /// direct disable (reverting to mode 0), and direct switching between modes.
    static int runEffectButtonsSelfTest() {
        LedTab tab;
        for (int i = 0; i < 3; ++i) {
            auto *btn = tab.effectButton(i);
            if (!btn) {
                qWarning() << "selftest: effectButton" << i << "is null";
                return 1;
            }
            if (!btn->isCheckable()) {
                qWarning() << "selftest: effectButton" << i << "is not checkable";
                return 1;
            }
        }

        // Programmatic setEffectMode contract
        tab.setEffectMode(0);
        if (tab.currentMode() != 0 || !tab.effectButton(0)->isChecked()
            || tab.effectButton(1)->isChecked() || tab.effectButton(2)->isChecked()) {
            qWarning() << "selftest: setEffectMode(0) failed";
            return 1;
        }

        tab.setEffectMode(1);
        if (tab.currentMode() != 1 || tab.effectButton(0)->isChecked()
            || !tab.effectButton(1)->isChecked() || tab.effectButton(2)->isChecked()) {
            qWarning() << "selftest: setEffectMode(1) failed";
            return 1;
        }

        tab.setEffectMode(2);
        if (tab.currentMode() != 2 || tab.effectButton(0)->isChecked()
            || tab.effectButton(1)->isChecked() || !tab.effectButton(2)->isChecked()) {
            qWarning() << "selftest: setEffectMode(2) failed";
            return 1;
        }

        // Interactive click enabling Rainbow
        tab.setEffectMode(0);
        tab.effectButton(1)->click();
        if (tab.currentMode() != 1 || !tab.effectButton(1)->isChecked()
            || tab.effectButton(0)->isChecked() || tab.effectButton(2)->isChecked()) {
            qWarning() << "selftest: click enable Rainbow failed";
            return 1;
        }

        // Interactive click disabling Rainbow directly (reverts to mode 0)
        tab.effectButton(1)->click();
        if (tab.currentMode() != 0 || tab.effectButton(1)->isChecked()
            || !tab.effectButton(0)->isChecked()) {
            qWarning() << "selftest: click disable Rainbow failed";
            return 1;
        }

        // Interactive click enabling Breathing
        tab.effectButton(2)->click();
        if (tab.currentMode() != 2 || !tab.effectButton(2)->isChecked()
            || tab.effectButton(0)->isChecked() || tab.effectButton(1)->isChecked()) {
            qWarning() << "selftest: click enable Breathing failed";
            return 1;
        }

        // Interactive click disabling Breathing directly (reverts to mode 0)
        tab.effectButton(2)->click();
        if (tab.currentMode() != 0 || tab.effectButton(2)->isChecked()
            || !tab.effectButton(0)->isChecked()) {
            qWarning() << "selftest: click disable Breathing failed";
            return 1;
        }

        // Switching directly between effects
        tab.effectButton(1)->click(); // Rainbow
        if (tab.currentMode() != 1) {
            qWarning() << "selftest: switch to Rainbow failed";
            return 1;
        }
        tab.effectButton(2)->click(); // Switch directly to Breathing
        if (tab.currentMode() != 2 || tab.effectButton(1)->isChecked() || !tab.effectButton(2)->isChecked()) {
            qWarning() << "selftest: direct switch to Breathing failed";
            return 1;
        }
        tab.effectButton(0)->click(); // Switch directly to Static
        if (tab.currentMode() != 0 || !tab.effectButton(0)->isChecked() || tab.effectButton(2)->isChecked()) {
            qWarning() << "selftest: direct switch to Static failed";
            return 1;
        }

        return 0;
    }

    /// Offscreen regression test for LED state tracking & synchronization.
    /// Run headless with:
    ///   QT_QPA_PLATFORM=offscreen msi-gc-gui --selftest
    /// Returns 0 on success.
    static int runStateSyncSelfTest() {
        const QString onText = QCoreApplication::translate("LedTab", "On");
        const QString offText = QCoreApplication::translate("LedTab", "Off");

        // 1. Verify shared config path is resolved
        const QString conf = msigcSharedLedConfigPath();
        if (conf.isEmpty()) {
            qWarning() << "selftest: msigcSharedLedConfigPath is empty";
            return 1;
        }

        // 2. Shared settings roundtrip
        const bool prevRgb = msigcLedRgbOn(true);
        const bool prevHdd = msigcLedHddOn(true);

        msigcSetLedRgbOn(false);
        if (msigcLedRgbOn(true) != false) {
            qWarning() << "selftest: msigcSetLedRgbOn(false) failed";
            return 1;
        }
        msigcSetLedRgbOn(true);
        if (msigcLedRgbOn(false) != true) {
            qWarning() << "selftest: msigcSetLedRgbOn(true) failed";
            return 1;
        }
        msigcSetLedHddOn(false);
        if (msigcLedHddOn(true) != false) {
            qWarning() << "selftest: msigcSetLedHddOn(false) failed";
            return 1;
        }
        msigcSetLedHddOn(true);
        if (msigcLedHddOn(false) != true) {
            qWarning() << "selftest: msigcSetLedHddOn(true) failed";
            return 1;
        }

        // Restore initial settings
        msigcSetLedRgbOn(prevRgb);
        msigcSetLedHddOn(prevHdd);

        // 3. Tab state synchronization without signal recursion
        LedTab tab;
        int rgbSignals = 0;
        int hddSignals = 0;
        QObject::connect(tab.rgbToggle(), &QAbstractButton::toggled, &tab, [&rgbSignals](bool) { ++rgbSignals; });
        QObject::connect(tab.hddToggle(), &QAbstractButton::toggled, &tab, [&hddSignals](bool) { ++hddSignals; });

        // Update toggle style without signals
        updateToggleStyle(tab.rgbToggle(), tab.rgbStateLabel(), false);
        if (tab.rgbToggle()->isChecked() || tab.rgbStateLabel()->text() != offText) {
            qWarning() << "selftest: updateToggleStyle off failed";
            return 1;
        }
        if (rgbSignals != 0) {
            qWarning() << "selftest: signal emitted during updateToggleStyle(false)";
            return 1;
        }

        updateToggleStyle(tab.rgbToggle(), tab.rgbStateLabel(), true);
        if (!tab.rgbToggle()->isChecked() || tab.rgbStateLabel()->text() != onText) {
            qWarning() << "selftest: updateToggleStyle on failed";
            return 1;
        }
        if (rgbSignals != 0) {
            qWarning() << "selftest: signal emitted during updateToggleStyle(true)";
            return 1;
        }

        updateToggleStyle(tab.hddToggle(), tab.hddStateLabel(), false);
        if (tab.hddToggle()->isChecked() || tab.hddStateLabel()->text() != offText) {
            qWarning() << "selftest: updateToggleStyle HDD off failed";
            return 1;
        }
        if (hddSignals != 0) {
            qWarning() << "selftest: signal emitted during updateToggleStyle HDD(false)";
            return 1;
        }

        updateToggleStyle(tab.hddToggle(), tab.hddStateLabel(), true);
        if (!tab.hddToggle()->isChecked() || tab.hddStateLabel()->text() != onText) {
            qWarning() << "selftest: updateToggleStyle HDD on failed";
            return 1;
        }
        if (hddSignals != 0) {
            qWarning() << "selftest: signal emitted during updateToggleStyle HDD(true)";
            return 1;
        }

        // Test syncFromExternalState does not emit any signals
        tab.syncFromExternalState();
        if (rgbSignals != 0 || hddSignals != 0) {
            qWarning() << "selftest: signal recursion in syncFromExternalState! rgbSignals=" << rgbSignals << " hddSignals=" << hddSignals;
            return 1;
        }

        return 0;
    }
private:
    static QPushButton *makeColorButton(const QString &text, const QColor &c) {
        auto *btn = new QPushButton(text);
        QPixmap pm(24, 24);
        pm.fill(c);
        btn->setIcon(QIcon(pm));
        btn->setIconSize(QSize(24, 24));
        btn->setFixedSize(92, 46);
        btn->setToolTip(QStringLiteral("%1 (%2,%3,%4)").arg(text).arg(c.red()).arg(c.green()).arg(c.blue()));
        return btn;
    }
    /// Single entry point for every live color change: updates spinboxes,
    /// swatch, and sends `msi-gc led set` (auto-applied, no manual Apply).
    QString applyNow(const QColor &c, int mode, bool force = false) {
        msigcLog("applyNow", QStringLiteral("%1 mode=%2 force=%3")
                                 .arg(c.name(), QString::number(mode), force ? QStringLiteral("1") : QStringLiteral("0")));
        setEffectMode(mode);
        bool blocked[3];
        for (int i = 0; i < 3; ++i) {
            blocked[i] = m_rgb[i]->blockSignals(true);
            m_rgb[i]->setValue(i == 0 ? c.red() : (i == 1 ? c.green() : c.blue()));
            m_rgb[i]->blockSignals(blocked[i]);
        }
        const QString key = QStringLiteral("%1|%2").arg(rgbHex()).arg(mode);
        if (!force && key == m_lastAppliedKey) return QStringLiteral("(no change)");
        m_lastAppliedKey = key;
        updateSwatch();
        QStringList a = {QStringLiteral("led"), QStringLiteral("set"),
                         QStringLiteral("--bus=") + m_bus->currentText(),
                         QStringLiteral("--rgb=") + rgbHex()};
        if (m_bus->currentText() == QStringLiteral("superio")) {
            a += QStringLiteral("--mode=") + QString::number(mode);
        }
        a += QStringLiteral("--allow-writes");
        const QString out = msigcRunSudoCli(a, this);
        const bool ok = out.startsWith(QStringLiteral("superio led"))
            || out.startsWith(QStringLiteral("led report sent"));
        m_view->setPlainText(out);
        // Persist for restore-on-startup and the tray widget (shared file).
        // Only verified writes update the restore state.
        if (ok) {
            msigcSetLedLast(u'#' + rgbHex(), mode);
            msigcSetLedRgbOn(true);
            updateToggleStyle(m_rgbToggle, m_rgbState, true);
            static const char *const effectNames[] = {"Static", "Rainbow", "Breathing"};
            const QString modeName = (mode >= 0 && mode <= 2) ? QString::fromLatin1(effectNames[mode]) : QString();
            if (mode > 0) {
                setStatus(tr("Color applied (%1 effect active)").arg(modeName), false);
            } else {
                setStatus(tr("Color applied"), false);
            }
        } else {
            QMessageBox::warning(this, tr("MSI Gaming Center — write failed"), out);
            setStatus(out, true);
        }
        return out;
    }
    void loadFavorites() {
        QSettings s;
        int count = s.value(QStringLiteral("led/fav/count"), 0).toInt();
        count = qBound(0, count, 10);
        for (int i = 0; i < count; ++i) {
            m_favs[i].name =
                s.value(QStringLiteral("led/fav/%1/name").arg(i), QStringLiteral("Favorite %1").arg(i + 1)).toString();
            m_favs[i].color = QColor(s.value(QStringLiteral("led/fav/%1/color").arg(i), QStringLiteral("#400000")).toString());
            m_favs[i].used = m_favs[i].color.isValid();
        }
        for (int i = count; i < 10; ++i) m_favs[i].used = false;
    }
    void saveFavorites() {
        QSettings s;
        int count = 0;
        for (int i = 0; i < 10; ++i)
            if (m_favs[i].used) ++count;
        s.setValue(QStringLiteral("led/fav/count"), count);
        for (int i = 0; i < 10; ++i) {
            s.setValue(QStringLiteral("led/fav/%1/name").arg(i), m_favs[i].name);
            s.setValue(QStringLiteral("led/fav/%1/color").arg(i), m_favs[i].color.name());
        }
    }
    void refreshFavorites() {
        for (int i = 0; i < 10; ++i) {
            if (m_favs[i].used) {
                m_favBtns[i]->setText(m_favs[i].name);
                QPixmap pm(24, 24);
                pm.fill(m_favs[i].color);
                m_favBtns[i]->setIcon(QIcon(pm));
                m_favBtns[i]->setToolTip(QStringLiteral("%1 (%2,%3,%4)").arg(m_favs[i].name).arg(m_favs[i].color.red())
                                         .arg(m_favs[i].color.green()).arg(m_favs[i].color.blue()));
            } else {
                m_favBtns[i]->setText(QStringLiteral("Empty %1").arg(i + 1));
                QPixmap pm(24, 24);
                pm.fill(QColor(70, 70, 70));
                m_favBtns[i]->setIcon(QIcon(pm));
                m_favBtns[i]->setToolTip(tr("Right-click to save the current color"));
            }
        }
    }
    bool editFavoriteDialog(int index) {
        QDialog dlg(this);
        dlg.setWindowTitle(tr("Edit favorite"));
        auto *lay = new QVBoxLayout(&dlg);
        auto *name = new QLineEdit(m_favs[index].used ? m_favs[index].name
                                                       : QStringLiteral("Favorite %1").arg(index + 1), &dlg);
        lay->addWidget(new QLabel(tr("Name:"), &dlg));
        lay->addWidget(name);
        auto *colorBtn = new QPushButton(tr("Choose color"), &dlg);
        QColor chosen = m_favs[index].used ? m_favs[index].color : QColor(m_rgb[0]->value(), m_rgb[1]->value(),
                                                                          m_rgb[2]->value());
        colorBtn->setStyleSheet(QStringLiteral("background-color: %1").arg(chosen.name()));
        lay->addWidget(colorBtn);
        connect(colorBtn, &QPushButton::clicked, &dlg, [&] {
            QColor c = QColorDialog::getColor(chosen, &dlg, tr("Pick favorite color"));
            if (c.isValid()) {
                chosen = c;
                colorBtn->setStyleSheet(QStringLiteral("background-color: %1").arg(c.name()));
            }
        });
        auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
        lay->addWidget(bb);
        connect(bb, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
        connect(bb, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
        if (dlg.exec() != QDialog::Accepted) return false;
        m_favs[index].name = name->text().trimmed().isEmpty()
                                 ? QStringLiteral("Favorite %1").arg(index + 1)
                                 : name->text().trimmed();
        m_favs[index].color = chosen;
        m_favs[index].used = true;
        return true;
    }
    QString rgbHex() const {
        return QStringLiteral("%1%2%3")
            .arg(m_rgb[0]->value(), 2, 16, QChar('0'))
            .arg(m_rgb[1]->value(), 2, 16, QChar('0'))
            .arg(m_rgb[2]->value(), 2, 16, QChar('0'));
    }
    void updateSwatch() {
        m_swatch->setStyleSheet(QStringLiteral("background-color: #%1;").arg(rgbHex()));
        m_hexLabel->setText(QStringLiteral("#%1").arg(rgbHex()));
    }
    struct Fav {
        QString name;
        QColor color;
        bool used;
    };
    QPlainTextEdit *m_view = nullptr;
    QComboBox *m_bus = nullptr;
    QPushButton *m_effectBtns[3] = {nullptr, nullptr, nullptr};
    QSpinBox *m_rgb[3] = {nullptr, nullptr, nullptr};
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

    void setStatus(const QString &text, bool error = false) {
        m_statusLabel->setText(text);
        m_statusLabel->setStyleSheet(
            QStringLiteral("color: %1; font-size: 12px;").arg(error ? QStringLiteral("#b00020")
                                                                  : QStringLiteral("palette(text)")));
    }
};

/// Fan tab: knob-mode curves + tach driving `msi-gc fan …`. Log view hidden
/// until enabled in Settings. Apply is backend-gated like LED.
class FanTab : public QWidget {
    Q_OBJECT
public:
    explicit FanTab(QWidget *parent = nullptr) : QWidget(parent) {
        auto *layout = new QVBoxLayout(this);

        auto *btns = new QHBoxLayout();
        btns->addWidget(new QLabel(tr("Curve:"), this));
        m_knob = new QComboBox(this);
        // Knob modes observed in fanconfig.xml for B908 (all Cpu).
        m_knob->addItem(QStringLiteral("Gaming"));
        m_knob->addItem(QStringLiteral("Silent"));
        m_knob->addItem(QStringLiteral("Overclocking"));
        btns->addWidget(m_knob);
        m_refreshBtn = new QPushButton(tr("Refresh"), this);
        auto *tachBtn = new QPushButton(tr("Tach"), this);
        auto *previewBtn = new QPushButton(tr("Preview (dry-run)"), this);
        auto *applyBtn = new QPushButton(tr("Apply"), this);
        btns->addWidget(m_refreshBtn);
        btns->addWidget(tachBtn);
        btns->addWidget(previewBtn);
        btns->addWidget(applyBtn);
        layout->addLayout(btns);

        m_view = new QPlainTextEdit(this);
        m_view->setReadOnly(true);
        m_view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        layout->addWidget(m_view);

        connect(m_refreshBtn, &QPushButton::clicked, this, &FanTab::refresh);
        connect(tachBtn, &QPushButton::clicked, this, &FanTab::tach);
        connect(previewBtn, &QPushButton::clicked, this, &FanTab::preview);
        connect(applyBtn, &QPushButton::clicked, this, &FanTab::apply);
    }
public slots:
    void refresh() { m_view->setPlainText(msigcRunCli({QStringLiteral("fan"), QStringLiteral("status")})); }
    void tach() { m_view->setPlainText(msigcRunSudoCli({QStringLiteral("fan"), QStringLiteral("tach")}, this)); }
    void preview() { m_view->setPlainText(msigcRunCli(applyArgs(true))); }
    void apply() { m_view->setPlainText(msigcRunSudoCli(applyArgs(false), this)); }
    void setLogsVisible(bool on) {
        m_view->setVisible(on);
        m_refreshBtn->setEnabled(on);
        if (on) refresh();
    }
private:
    QStringList applyArgs(bool dryRun) const {
        QStringList a = {QStringLiteral("fan"), QStringLiteral("apply"),
                         QStringLiteral("--knob=") + m_knob->currentText()};
        if (dryRun) a += QStringLiteral("--dry-run");
        else a += QStringLiteral("--allow-writes");
        return a;
    }
    QPlainTextEdit *m_view = nullptr;
    QComboBox *m_knob = nullptr;
    QPushButton *m_refreshBtn = nullptr;
};

/// Settings tab: log visibility, startup/exit automation (wired to the CLI),
/// and a read-only security/paths info block.
class SettingsTab : public QWidget {
    Q_OBJECT
public:
    explicit SettingsTab(QWidget *parent = nullptr) : QWidget(parent) {
        QSettings s;
        auto *layout = new QVBoxLayout(this);

        auto *logGroup = new QGroupBox(tr("Logs"), this);
        auto *lg = new QVBoxLayout(logGroup);
        auto *hint = new QLabel(
            tr("CLI output is hidden by default. With \"Enable logs\" turned on, "
               "each tab shows its `msi-gc` command log under the buttons."),
            logGroup);
        hint->setWordWrap(true);
        lg->addWidget(hint);
        m_showLogs = new QCheckBox(tr("Enable logs"), logGroup);
        lg->addWidget(m_showLogs);
        // Order matters: set state before connecting, or the initial toggle
        // would emit a change for a value the user did not click.
        m_showLogs->setChecked(s.value(QStringLiteral("logs/enabled"), false).toBool());
        connect(m_showLogs, &QCheckBox::toggled, this, &SettingsTab::setShowLogs);
        layout->addWidget(logGroup);

        auto *lifeGroup = new QGroupBox(tr("Startup & exit behavior"), this);
        auto *life = new QVBoxLayout(lifeGroup);
        m_ledOffOnExit = new QCheckBox(
            tr("Turn LEDs off when the app closes"), lifeGroup);
        m_ledOffOnExit->setToolTip(tr("Runs `sudo msi-gc led off --bus=superio` on quit"));
        m_restoreFans = new QCheckBox(
            tr("Restore BIOS fan curves when the app closes"), lifeGroup);
        m_restoreFans->setToolTip(tr(
            "Runs `sudo msi-gc fan restore` on quit; the snapshot is taken from the "
            "BIOS tables when a Fan Apply runs (smartfan-ci1.bin under root's cache)"));
        m_applyOnStart = new QCheckBox(
            tr("Re-apply last LED color/effect at launch"), lifeGroup);
        m_applyOnStart->setToolTip(tr(
            "Stores the color/effect after a successful LED Apply and replays it "
            "the next time the GUI starts"));
        // Set state before connecting (same ordering rule as above).
        m_ledOffOnExit->setChecked(s.value(QStringLiteral("exit/ledOff"), false).toBool());
        m_restoreFans->setChecked(s.value(QStringLiteral("exit/restoreFans"), false).toBool());
        m_applyOnStart->setChecked(s.value(QStringLiteral("start/applyLed"), false).toBool());
        connect(m_ledOffOnExit, &QCheckBox::toggled, this,
                [](bool v) { setSetting(QStringLiteral("exit/ledOff"), v); });
        connect(m_restoreFans, &QCheckBox::toggled, this,
                [](bool v) { setSetting(QStringLiteral("exit/restoreFans"), v); });
        connect(m_applyOnStart, &QCheckBox::toggled, this,
                [](bool v) { setSetting(QStringLiteral("start/applyLed"), v); });
        life->addWidget(m_ledOffOnExit);
        life->addWidget(m_restoreFans);
        life->addWidget(m_applyOnStart);
        layout->addWidget(lifeGroup);

        auto *infoGroup = new QGroupBox(tr("Machine & safety (read-only)"), this);
        auto *info = new QFormLayout(infoGroup);
        auto *cliLabel = new QLabel(msigcCliPath(), infoGroup);
        cliLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
        info->addRow(tr("Backend CLI:"), cliLabel);
        info->addRow(tr("Write gate:"),
                     new QLabel(tr("--allow-writes + root + MSI model match (docs/HARDWARE_RUNBOOK.md)"), infoGroup));
        info->addRow(tr("Authorization:"),
                     new QLabel(QStringLiteral("Polkit (org.msi_gc.control-hardware / pkexec)"), infoGroup));
        info->addRow(tr("Fan snapshot:"),
                     new QLabel(tr("~/.cache/msi-gc/smartfan-ci1.bin (root's cache when run via sudo)"), infoGroup));
        layout->addWidget(infoGroup);
        layout->addStretch();
    }
signals:
    void logsToggled(bool on);
public slots:
    void setShowLogs(bool on) {
        setSetting(QStringLiteral("logs/enabled"), on);
        emit logsToggled(on);
    }
private:
    QCheckBox *m_showLogs = nullptr;
    QCheckBox *m_ledOffOnExit = nullptr;
    QCheckBox *m_restoreFans = nullptr;
    QCheckBox *m_applyOnStart = nullptr;
};

int main(int argc, char **argv) {
    QApplication app(argc, argv);
    app.setApplicationName("MSI Gaming Center (Linux)");
    app.setApplicationVersion("0.2.0");
    app.setOrganizationName("msi-gc-linux");
    msigcLog("startup", "gui starting, trace v6 active");

    const QStringList args = app.arguments();
    const bool smoke = args.contains(QStringLiteral("--smoke"));
    const bool selftest = args.contains(QStringLiteral("--selftest"));

    if (selftest) {
        // Widget-level regression test, no hardware/CLI touched.
        // Run headless: QT_QPA_PLATFORM=offscreen msi-gc-gui --selftest
        const int r = LedTab::runToggleSelfTest();
        if (r != 0) return r;
        const int r2 = LedTab::runEffectButtonsSelfTest();
        if (r2 != 0) return r2;
        return LedTab::runStateSyncSelfTest();
    }

    QMainWindow window;
    window.setWindowTitle("MSI Gaming Center (Linux) — v1");
    auto *tabs = new QTabWidget(&window);

    QSettings store;
    const bool showLogs = store.value(QStringLiteral("logs/enabled"), false).toBool();

    auto *fans = new FanTab();
    tabs->addTab(fans, "Fans");
    auto *led = new LedTab();
    tabs->addTab(led, "LED");
    auto *settings = new SettingsTab();
    tabs->addTab(settings, "Settings");

    fans->setLogsVisible(showLogs);
    led->setLogsVisible(showLogs);
    QObject::connect(settings, &SettingsTab::logsToggled, fans, &FanTab::setLogsVisible);
    QObject::connect(settings, &SettingsTab::logsToggled, led, &LedTab::setLogsVisible);

    window.setCentralWidget(tabs);
    window.resize(720, 520);

    if (smoke) {
        // Construction-only smoke test (used with QT_QPA_PLATFORM=offscreen).
        QTimer::singleShot(0, &app, &QApplication::quit);
        if (app.exec() != 0) qWarning() << "smoke run failed";
        return 0;
    }

    // Opt-in: replay the last verified LED state from shared Settings.
    if (store.value(QStringLiteral("start/applyLed"), false).toBool()) {
        const QString lastRgb = msigcLedLastRgb(QString());
        if (!lastRgb.isEmpty()) {
            msigcRunSudoCli({QStringLiteral("led"), QStringLiteral("set"),
                        QStringLiteral("--bus=superio"),
                        QStringLiteral("--rgb=") + lastRgb,
                        QStringLiteral("--mode=") + QString::number(msigcLedLastMode(0)),
                        QStringLiteral("--allow-writes")});
        }
    }

    // Exit automation (each opt-in via Settings).
    QObject::connect(&app, &QApplication::aboutToQuit, [] {
        QSettings s;
        if (s.value(QStringLiteral("exit/ledOff"), false).toBool()) {
            msigcRunSudoCli({QStringLiteral("led"), QStringLiteral("off"),
                        QStringLiteral("--bus=superio"), QStringLiteral("--allow-writes")});
        }
        if (s.value(QStringLiteral("exit/restoreFans"), false).toBool()) {
            msigcRunSudoCli({QStringLiteral("fan"), QStringLiteral("restore"),
                        QStringLiteral("--allow-writes")});
        }
    });

    window.show();
    return app.exec();
}

#include "main.moc"

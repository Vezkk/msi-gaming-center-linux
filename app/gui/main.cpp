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
#include <QClipboard>
#include <QColor>
#include <QColorDialog>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDebug>
#include <QDialog>
#include <QDialogButtonBox>
#include <QEnterEvent>
#include <QFileDialog>
#include <QFileSystemWatcher>
#include <QFocusEvent>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPoint>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QTimer>
#include <QToolTip>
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

struct CurvePoint {
    int temp = 0;   // 0 - 100 °C
    int duty = 0;   // 0 - 100 %
};

/// Interactive fan curve chart widget modeled after official PC cooling utilities.
/// Supports smooth point dragging with strict monotonicity, bounds clamping,
/// dynamic readout tooltips, presets, and live simulated temperature preview.
class FanCurveWidget : public QWidget {
    Q_OBJECT
public:
    explicit FanCurveWidget(QWidget *parent = nullptr) : QWidget(parent) {
        setMinimumSize(480, 280);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        resetToDefault();
    }

    void resetToDefault() {
        setPresetBalanced();
    }

    void setPresetSilent() {
        m_points = { {0, 0}, {40, 0}, {55, 15}, {65, 25}, {75, 45}, {85, 65}, {95, 100} };
        m_selectedIndex = -1;
        update();
        emit curveChanged();
        emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
    }

    void setPresetBalanced() {
        m_points = { {0, 20}, {35, 25}, {50, 35}, {65, 50}, {75, 65}, {85, 85}, {95, 100} };
        m_selectedIndex = -1;
        update();
        emit curveChanged();
        emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
    }

    void setPresetPerformance() {
        m_points = { {0, 30}, {35, 40}, {50, 55}, {65, 70}, {75, 85}, {85, 100}, {95, 100} };
        m_selectedIndex = -1;
        update();
        emit curveChanged();
        emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
    }

    void setPresetFullSpeed() {
        m_points = { {0, 100}, {20, 100}, {40, 100}, {60, 100}, {75, 100}, {85, 100}, {95, 100} };
        m_selectedIndex = -1;
        update();
        emit curveChanged();
        emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
    }

    void setPresetOemGaming() {
        m_points = { {50, 20}, {66, 40}, {82, 45}, {84, 60}, {88, 70}, {90, 75}, {95, 100} };
        m_selectedIndex = -1;
        update();
        emit curveChanged();
        emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
    }

    void setPresetOemSilent() {
        m_points = { {0, 20}, {40, 20}, {55, 20}, {65, 20}, {75, 28}, {80, 35}, {95, 35} };
        m_selectedIndex = -1;
        update();
        emit curveChanged();
        emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
    }

    const QVector<CurvePoint>& points() const { return m_points; }

    void setPoints(const QVector<CurvePoint>& pts) {
        if (pts.size() < 2) return;
        m_points = pts;
        std::sort(m_points.begin(), m_points.end(), [](const CurvePoint &a, const CurvePoint &b) {
            return a.temp < b.temp;
        });
        m_selectedIndex = -1;
        update();
        emit curveChanged();
        emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
    }

    QString toPointsString() const {
        QStringList parts;
        for (const auto &p : m_points) {
            parts << QStringLiteral("%1:%2").arg(p.temp).arg(p.duty);
        }
        return parts.join(QLatin1Char(','));
    }

    bool fromPointsString(const QString &str) {
        QVector<CurvePoint> pts;
        const QStringList tokens = str.split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts);
        for (const QString &tok : tokens) {
            const int idx = tok.indexOf(QLatin1Char(':'));
            if (idx <= 0) continue;
            bool ok1 = false, ok2 = false;
            int t = tok.left(idx).toInt(&ok1);
            int d = tok.mid(idx + 1).toInt(&ok2);
            if (ok1 && ok2 && t >= 0 && t <= 120 && d >= 0 && d <= 100) {
                pts.append({t, d});
            }
        }
        if (pts.size() >= 2) {
            setPoints(pts);
            return true;
        }
        return false;
    }

    QByteArray toJson() const {
        QJsonObject root;
        root[QStringLiteral("knob_mode")] = QStringLiteral("Custom");
        root[QStringLiteral("name_type")] = QStringLiteral("Cpu");
        QJsonArray arr;
        for (const auto &p : m_points) {
            QJsonObject pt;
            pt[QStringLiteral("temperature")] = p.temp;
            pt[QStringLiteral("duty")] = p.duty;
            arr.append(pt);
        }
        root[QStringLiteral("points")] = arr;
        return QJsonDocument(root).toJson(QJsonDocument::Indented);
    }

    bool fromJson(const QByteArray &data) {
        QJsonParseError err;
        QJsonDocument doc = QJsonDocument::fromJson(data, &err);
        if (err.error != QJsonParseError::NoError || !doc.isObject()) return false;
        QJsonObject root = doc.object();
        QJsonArray arr = root[QStringLiteral("points")].toArray();
        if (arr.size() < 2) return false;
        QVector<CurvePoint> pts;
        for (const auto &val : arr) {
            QJsonObject o = val.toObject();
            int t = o[QStringLiteral("temperature")].toInt();
            int d = o[QStringLiteral("duty")].toInt();
            pts.append({qBound(0, t, 120), qBound(0, d, 100)});
        }
        setPoints(pts);
        return true;
    }

    int simTemp() const { return m_simTemp; }
    void setSimTemp(int t) {
        m_simTemp = qBound(0, t, 100);
        update();
        emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
    }

    int dutyForTemp(int temp) const {
        if (m_points.isEmpty()) return 0;
        if (temp <= m_points.first().temp) return m_points.first().duty;
        if (temp >= m_points.last().temp) return m_points.last().duty;
        for (int i = 0; i < m_points.size() - 1; ++i) {
            const auto &a = m_points[i];
            const auto &b = m_points[i + 1];
            if (temp >= a.temp && temp <= b.temp) {
                if (b.temp == a.temp) return a.duty;
                double frac = static_cast<double>(temp - a.temp) / (b.temp - a.temp);
                return qBound(0, qRound(a.duty + frac * (b.duty - a.duty)), 100);
            }
        }
        return m_points.last().duty;
    }

    void addPointAt(int temp, int duty) {
        if (m_points.size() >= 7) return; // NCT6685D hardware limit: exactly 7 points in Bank 11
        temp = qBound(0, temp, 100);
        duty = qBound(0, duty, 100);
        for (const auto &p : m_points) {
            if (qAbs(p.temp - temp) < 2) return;
        }
        m_points.append({temp, duty});
        std::sort(m_points.begin(), m_points.end(), [](const CurvePoint &a, const CurvePoint &b) {
            return a.temp < b.temp;
        });
        m_selectedIndex = -1;
        update();
        emit curveChanged();
        emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
    }

    void removeSelectedPoint() {
        if (m_selectedIndex >= 0 && m_selectedIndex < m_points.size() && m_points.size() > 2) {
            m_points.removeAt(m_selectedIndex);
            m_selectedIndex = -1;
            m_dragIndex = -1;
            update();
            emit curveChanged();
            emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
        }
    }

    void removePointNear(int temp) {
        if (m_points.size() <= 2) return;
        int bestIdx = -1;
        int bestDist = 999;
        for (int i = 0; i < m_points.size(); ++i) {
            int d = qAbs(m_points[i].temp - temp);
            if (d < bestDist) {
                bestDist = d;
                bestIdx = i;
            }
        }
        if (bestIdx >= 0) {
            m_points.removeAt(bestIdx);
            m_selectedIndex = -1;
            update();
            emit curveChanged();
            emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
        }
    }

signals:
    void curveChanged();
    void simTempChanged(int temp, int duty);

protected:
    QRectF plotArea() const {
        return QRectF(m_leftMargin, m_topMargin,
                      width() - m_leftMargin - m_rightMargin,
                      height() - m_topMargin - m_bottomMargin);
    }

    QPointF toWidgetPos(int temp, int duty) const {
        QRectF r = plotArea();
        qreal x = r.left() + (static_cast<qreal>(temp) / 100.0) * r.width();
        qreal y = r.bottom() - (static_cast<qreal>(duty) / 100.0) * r.height();
        return QPointF(x, y);
    }

    void fromWidgetPos(const QPointF &pos, int &temp, int &duty) const {
        QRectF r = plotArea();
        qreal tx = ((pos.x() - r.left()) / r.width()) * 100.0;
        qreal ty = ((r.bottom() - pos.y()) / r.height()) * 100.0;
        temp = qBound(0, qRound(tx), 100);
        duty = qBound(0, qRound(ty), 100);
    }

    int hitTest(const QPointF &pos) const {
        const qreal radiusSq = 12.0 * 12.0;
        for (int i = 0; i < m_points.size(); ++i) {
            QPointF ptPos = toWidgetPos(m_points[i].temp, m_points[i].duty);
            qreal dx = pos.x() - ptPos.x();
            qreal dy = pos.y() - ptPos.y();
            if (dx * dx + dy * dy <= radiusSq) {
                return i;
            }
        }
        return -1;
    }

    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        QRectF plot = plotArea();

        // 1. Chart Background & Outer Frame
        p.setPen(QPen(QColor(36, 43, 53), 1));
        p.setBrush(QColor(18, 21, 26)); // Cyber dark background
        p.drawRoundedRect(rect().adjusted(2, 2, -2, -2), 6, 6);

        // Plot clipping area
        p.setPen(QPen(QColor(48, 54, 61), 1));
        p.setBrush(QColor(13, 17, 23));
        p.drawRect(plot);

        // 2. Grid lines & Axis numbers
        QFont tickFont = font();
        tickFont.setPointSize(8);
        p.setFont(tickFont);

        // Horizontal grid (Fan Speed %: 0, 20, 40, 60, 80, 100)
        for (int duty = 0; duty <= 100; duty += 10) {
            qreal y = plot.bottom() - (duty / 100.0) * plot.height();
            bool isMajor = (duty % 20 == 0);
            p.setPen(isMajor ? QPen(QColor(42, 50, 62), 1, Qt::SolidLine)
                             : QPen(QColor(26, 32, 40), 1, Qt::DotLine));
            p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));

            if (isMajor) {
                p.setPen(QColor(139, 148, 158));
                QString label = QStringLiteral("%1%").arg(duty);
                QRectF textRect(0, y - 8, m_leftMargin - 6, 16);
                p.drawText(textRect, Qt::AlignRight | Qt::AlignVCenter, label);
            }
        }

        // Vertical grid (Temperature °C: 0, 20, 40, 60, 80, 100)
        for (int temp = 0; temp <= 100; temp += 10) {
            qreal x = plot.left() + (temp / 100.0) * plot.width();
            bool isMajor = (temp % 20 == 0);
            p.setPen(isMajor ? QPen(QColor(42, 50, 62), 1, Qt::SolidLine)
                             : QPen(QColor(26, 32, 40), 1, Qt::DotLine));
            p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));

            if (isMajor) {
                p.setPen(QColor(139, 148, 158));
                QString label = QStringLiteral("%1°").arg(temp);
                QRectF textRect(x - 15, plot.bottom() + 4, 30, 16);
                p.drawText(textRect, Qt::AlignCenter, label);
            }
        }

        // Axis Titles
        QFont titleFont = font();
        titleFont.setPointSize(8);
        titleFont.setBold(true);
        p.setFont(titleFont);
        p.setPen(QColor(160, 170, 185));
        p.drawText(QRectF(plot.left(), height() - 16, plot.width(), 16),
                   Qt::AlignCenter, tr("Temperature (°C)"));
        p.drawText(QRectF(m_leftMargin - 2, 4, plot.width(), 14),
                   Qt::AlignLeft, tr("Fan Speed (%)"));

        if (m_points.size() < 2) return;

        // 3. Area gradient fill under the curve
        QPainterPath fillPath;
        QPointF firstPos = toWidgetPos(m_points.first().temp, m_points.first().duty);
        fillPath.moveTo(plot.left(), plot.bottom());
        fillPath.lineTo(plot.left(), firstPos.y());
        fillPath.lineTo(firstPos);
        for (int i = 1; i < m_points.size(); ++i) {
            fillPath.lineTo(toWidgetPos(m_points[i].temp, m_points[i].duty));
        }
        QPointF lastPos = toWidgetPos(m_points.last().temp, m_points.last().duty);
        fillPath.lineTo(plot.right(), lastPos.y());
        fillPath.lineTo(plot.right(), plot.bottom());
        fillPath.closeSubpath();

        QLinearGradient grad(0, plot.top(), 0, plot.bottom());
        grad.setColorAt(0.0, QColor(255, 42, 64, 80)); // Red gradient
        grad.setColorAt(1.0, QColor(255, 42, 64, 5));
        p.setBrush(grad);
        p.setPen(Qt::NoPen);
        p.drawPath(fillPath);

        // 4. Connecting curve line
        p.setPen(QPen(QColor(255, 42, 64), 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.drawLine(QPointF(plot.left(), firstPos.y()), firstPos);
        for (int i = 0; i < m_points.size() - 1; ++i) {
            p.drawLine(toWidgetPos(m_points[i].temp, m_points[i].duty),
                       toWidgetPos(m_points[i + 1].temp, m_points[i + 1].duty));
        }
        p.drawLine(lastPos, QPointF(plot.right(), lastPos.y()));

        // 5. Live Simulated Temperature Indicator & Crosshairs
        int curDuty = dutyForTemp(m_simTemp);
        QPointF simPos = toWidgetPos(m_simTemp, curDuty);

        // Cyan crosshairs
        p.setPen(QPen(QColor(0, 210, 255, 180), 1, Qt::DashLine));
        p.drawLine(QPointF(simPos.x(), plot.bottom()), simPos); // vertical guide
        p.drawLine(QPointF(plot.left(), simPos.y()), simPos);   // horizontal guide

        // Cyan glowing operating point dot
        p.setPen(QPen(QColor(0, 210, 255), 2));
        p.setBrush(QColor(0, 210, 255, 120));
        p.drawEllipse(simPos, 7, 7);
        p.setBrush(Qt::white);
        p.drawEllipse(simPos, 3, 3);

        // Small simulated badge floating above the dot
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(10, 25, 40, 210));
        QRectF simBadge(simPos.x() - 32, simPos.y() - 24, 64, 18);
        if (simBadge.top() < plot.top()) simBadge.moveTop(simPos.y() + 8);
        if (simBadge.left() < plot.left()) simBadge.moveLeft(plot.left() + 4);
        if (simBadge.right() > plot.right()) simBadge.moveRight(plot.right() - 4);
        p.drawRoundedRect(simBadge, 3, 3);
        p.setPen(QColor(0, 210, 255));
        p.setFont(tickFont);
        p.drawText(simBadge, Qt::AlignCenter, QStringLiteral("%1°C | %2%").arg(m_simTemp).arg(curDuty));

        // 6. Control Points
        for (int i = 0; i < m_points.size(); ++i) {
            QPointF ptPos = toWidgetPos(m_points[i].temp, m_points[i].duty);
            bool isSelected = (i == m_selectedIndex);
            bool isHovered = (i == m_hoverIndex);
            bool isDragged = (i == m_dragIndex);

            if (isSelected || isHovered || isDragged) {
                // Glowing outer halo
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(255, 42, 64, 90));
                p.drawEllipse(ptPos, 11, 11);
            }

            p.setPen(QPen(QColor(255, 42, 64), 2));
            p.setBrush(isSelected ? QColor(255, 200, 200) : Qt::white);
            p.drawEllipse(ptPos, 6, 6);
        }

        // 7. Dynamic Real-time Readout Tooltip (on drag or hover)
        int tipIdx = (m_dragIndex >= 0) ? m_dragIndex : m_hoverIndex;
        if (tipIdx >= 0 && tipIdx < m_points.size()) {
            const auto &pt = m_points[tipIdx];
            QPointF ptPos = toWidgetPos(pt.temp, pt.duty);
            QString text = QStringLiteral(" %1°C  ·  %2% ").arg(pt.temp).arg(pt.duty);
            QFont tipFont = font();
            tipFont.setPointSize(9);
            tipFont.setBold(true);
            QFontMetrics fm(tipFont);
            int tw = fm.horizontalAdvance(text) + 12;
            int th = fm.height() + 8;

            qreal tipX = ptPos.x() - tw / 2.0;
            qreal tipY = ptPos.y() - th - 12.0;
            if (tipY < plot.top() + 4) tipY = ptPos.y() + 12.0;
            if (tipX < plot.left() + 4) tipX = plot.left() + 4;
            if (tipX + tw > plot.right() - 4) tipX = plot.right() - tw - 4;

            QRectF tipRect(tipX, tipY, tw, th);
            p.setPen(QPen(QColor(255, 42, 64), 1.5));
            p.setBrush(QColor(24, 28, 36, 240));
            p.drawRoundedRect(tipRect, 4, 4);

            p.setPen(Qt::white);
            p.setFont(tipFont);
            p.drawText(tipRect, Qt::AlignCenter, text);
        }
    }

    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton) {
            int hit = hitTest(e->position());
            if (hit >= 0) {
                m_dragIndex = hit;
                m_selectedIndex = hit;
                setCursor(Qt::ClosedHandCursor);
                update();
            } else {
                m_selectedIndex = -1;
                update();
            }
        }
    }

    void mouseMoveEvent(QMouseEvent *e) override {
        if (m_dragIndex >= 0 && (e->buttons() & Qt::LeftButton)) {
            int newTemp = 0, newDuty = 0;
            fromWidgetPos(e->position(), newTemp, newDuty);

            // Strict monotonic horizontal constraint:
            // Point i must stay strictly between point i-1 and point i+1.
            int minTemp = (m_dragIndex > 0) ? m_points[m_dragIndex - 1].temp + 1 : 0;
            int maxTemp = (m_dragIndex < m_points.size() - 1) ? m_points[m_dragIndex + 1].temp - 1 : 100;
            newTemp = qBound(minTemp, newTemp, maxTemp);
            newDuty = qBound(0, newDuty, 100);

            m_points[m_dragIndex].temp = newTemp;
            m_points[m_dragIndex].duty = newDuty;
            update();
            emit curveChanged();
            emit simTempChanged(m_simTemp, dutyForTemp(m_simTemp));
        } else {
            int hit = hitTest(e->position());
            if (hit != m_hoverIndex) {
                m_hoverIndex = hit;
                setCursor(hit >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
                update();
            }
        }
    }

    void mouseReleaseEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton && m_dragIndex >= 0) {
            m_dragIndex = -1;
            setCursor(hitTest(e->position()) >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
            update();
        }
    }

    void mouseDoubleClickEvent(QMouseEvent *e) override {
        if (e->button() == Qt::LeftButton) {
            int t = 0, d = 0;
            fromWidgetPos(e->position(), t, d);
            addPointAt(t, d);
        }
    }

    void contextMenuEvent(QContextMenuEvent *e) override {
        int hit = hitTest(e->pos());
        QMenu menu(this);
        if (hit >= 0) {
            m_selectedIndex = hit;
            QAction *delAct = menu.addAction(tr("Delete Point (%1°C, %2%)").arg(m_points[hit].temp).arg(m_points[hit].duty));
            delAct->setEnabled(m_points.size() > 2);
            connect(delAct, &QAction::triggered, this, &FanCurveWidget::removeSelectedPoint);
        } else {
            int t = 0, d = 0;
            fromWidgetPos(e->pos(), t, d);
            QAction *addAct = menu.addAction(tr("Add Point Here (%1°C, %2%)").arg(t).arg(d));
            addAct->setEnabled(m_points.size() < 7);
            connect(addAct, &QAction::triggered, [this, t, d]() { addPointAt(t, d); });
        }
        menu.exec(e->globalPos());
    }

    void keyPressEvent(QKeyEvent *e) override {
        if ((e->key() == Qt::Key_Delete || e->key() == Qt::Key_Backspace) && m_selectedIndex >= 0) {
            removeSelectedPoint();
        } else {
            QWidget::keyPressEvent(e);
        }
    }

private:
    QVector<CurvePoint> m_points;
    int m_dragIndex = -1;
    int m_hoverIndex = -1;
    int m_selectedIndex = -1;
    int m_simTemp = 50;

    const qreal m_leftMargin = 45;
    const qreal m_rightMargin = 20;
    const qreal m_topMargin = 22;
    const qreal m_bottomMargin = 35;
};

/// Fan tab: Interactive cooling profile chart + live simulation + preset curves + tach driving `msi-gc fan …`.
class FanTab : public QWidget {
    Q_OBJECT
public:
    explicit FanTab(QWidget *parent = nullptr) : QWidget(parent) {
        auto *layout = new QVBoxLayout(this);
        layout->setSpacing(8);

        // --- Row 1: Presets & Point Tools ---
        auto *presetRow = new QHBoxLayout();
        presetRow->addWidget(new QLabel(tr("Presets:"), this));

        auto *silentBtn = new QPushButton(tr("Silent"), this);
        auto *balancedBtn = new QPushButton(tr("Balanced"), this);
        auto *perfBtn = new QPushButton(tr("Performance"), this);
        auto *fullBtn = new QPushButton(tr("Full Speed"), this);

        m_oemKnob = new QComboBox(this);
        m_oemKnob->addItem(tr("OEM Gaming"));
        m_oemKnob->addItem(tr("OEM Silent"));

        auto *addPtBtn = new QPushButton(tr("+ Add Point"), this);
        auto *delPtBtn = new QPushButton(tr("- Delete Point"), this);
        auto *resetBtn = new QPushButton(tr("Reset"), this);

        presetRow->addWidget(silentBtn);
        presetRow->addWidget(balancedBtn);
        presetRow->addWidget(perfBtn);
        presetRow->addWidget(fullBtn);
        presetRow->addWidget(m_oemKnob);
        presetRow->addSpacing(10);
        presetRow->addWidget(addPtBtn);
        presetRow->addWidget(delPtBtn);
        presetRow->addWidget(resetBtn);
        presetRow->addStretch();
        layout->addLayout(presetRow);

        // --- Row 2: Interactive Curve Widget ---
        m_curve = new FanCurveWidget(this);
        layout->addWidget(m_curve, 1);

        // --- Row 3: Live Temperature Simulation Panel ---
        auto *simFrame = new QGroupBox(tr("Live Thermal Simulation & Preview"), this);
        auto *simLayout = new QHBoxLayout(simFrame);
        simLayout->setContentsMargins(10, 6, 10, 6);

        simLayout->addWidget(new QLabel(tr("Sim Temp:"), this));
        m_simSlider = new QSlider(Qt::Horizontal, this);
        m_simSlider->setRange(0, 100);
        m_simSlider->setValue(50);
        m_simSlider->setTickPosition(QSlider::TicksBelow);
        m_simSlider->setTickInterval(10);
        simLayout->addWidget(m_simSlider, 1);

        m_autoCycle = new QCheckBox(tr("Auto Cycle"), this);
        simLayout->addWidget(m_autoCycle);

        m_simTelemetry = new QLabel(this);
        m_simTelemetry->setStyleSheet(QStringLiteral("font-weight: bold; color: #00d2ff; padding: 0 6px;"));
        simLayout->addWidget(m_simTelemetry);

        layout->addWidget(simFrame);

        // --- Row 4: Hardware Control & Data Management Actions ---
        auto *actionsRow = new QHBoxLayout();
        auto *exportBtn = new QPushButton(tr("Export JSON"), this);
        auto *importBtn = new QPushButton(tr("Import JSON"), this);
        m_refreshBtn = new QPushButton(tr("Refresh"), this);
        auto *tachBtn = new QPushButton(tr("Tach"), this);
        auto *previewBtn = new QPushButton(tr("Preview (dry-run)"), this);
        auto *applyBtn = new QPushButton(tr("Apply"), this);

        actionsRow->addWidget(exportBtn);
        actionsRow->addWidget(importBtn);
        actionsRow->addSpacing(15);
        actionsRow->addWidget(m_refreshBtn);
        actionsRow->addWidget(tachBtn);
        actionsRow->addWidget(previewBtn);
        actionsRow->addWidget(applyBtn);
        actionsRow->addStretch();
        layout->addLayout(actionsRow);

        // Hardware Status Feedback Label
        m_hwStatus = new QLabel(this);
        m_hwStatus->setStyleSheet(QStringLiteral("font-weight: bold; color: #00ff88; padding: 4px 8px; background-color: #1a221a; border: 1px solid #2e442e; border-radius: 4px;"));
        m_hwStatus->setText(tr("Hardware: Standby (Click Apply to program 7-point curve to NCT6685D)"));
        layout->addWidget(m_hwStatus);

        // --- Row 5: CLI Output / Log Console ---
        m_view = new QPlainTextEdit(this);
        m_view->setReadOnly(true);
        m_view->setMaximumHeight(120);
        m_view->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
        layout->addWidget(m_view);

        // Wire Presets
        connect(silentBtn, &QPushButton::clicked, m_curve, &FanCurveWidget::setPresetSilent);
        connect(balancedBtn, &QPushButton::clicked, m_curve, &FanCurveWidget::setPresetBalanced);
        connect(perfBtn, &QPushButton::clicked, m_curve, &FanCurveWidget::setPresetPerformance);
        connect(fullBtn, &QPushButton::clicked, m_curve, &FanCurveWidget::setPresetFullSpeed);
        connect(m_oemKnob, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int idx) {
            if (idx == 0) m_curve->setPresetOemGaming();
            else if (idx == 1) m_curve->setPresetOemSilent();
        });
        connect(resetBtn, &QPushButton::clicked, m_curve, &FanCurveWidget::resetToDefault);

        // Wire Point Modification Buttons
        connect(addPtBtn, &QPushButton::clicked, this, [this]() {
            int t = m_curve->simTemp();
            int d = m_curve->dutyForTemp(t);
            m_curve->addPointAt(t, d);
        });
        connect(delPtBtn, &QPushButton::clicked, this, [this]() {
            m_curve->removePointNear(m_curve->simTemp());
        });

        // Wire Simulation
        connect(m_simSlider, &QSlider::valueChanged, this, [this](int val) {
            m_curve->setSimTemp(val);
        });
        connect(m_curve, &FanCurveWidget::simTempChanged, this, [this](int temp, int duty) {
            int approxRpm = qRound(duty / 100.0 * 3000.0);
            m_simTelemetry->setText(tr("Sim: %1°C  →  Fan Speed: %2% (~%3 RPM)")
                                        .arg(temp)
                                        .arg(duty)
                                        .arg(approxRpm));
        });

        m_cycleTimer = new QTimer(this);
        connect(m_cycleTimer, &QTimer::timeout, this, [this]() {
            int cur = m_curve->simTemp();
            if (cur >= 85) m_cycleDir = -1;
            else if (cur <= 35) m_cycleDir = 1;
            m_simSlider->setValue(cur + m_cycleDir);
        });
        connect(m_autoCycle, &QCheckBox::toggled, this, [this](bool on) {
            if (on) m_cycleTimer->start(60);
            else m_cycleTimer->stop();
        });

        // Wire JSON Export / Import
        connect(exportBtn, &QPushButton::clicked, this, &FanTab::exportJson);
        connect(importBtn, &QPushButton::clicked, this, &FanTab::importJson);

        // Wire Hardware CLI Actions
        connect(m_refreshBtn, &QPushButton::clicked, this, &FanTab::refresh);
        connect(tachBtn, &QPushButton::clicked, this, &FanTab::tach);
        connect(previewBtn, &QPushButton::clicked, this, &FanTab::preview);
        connect(applyBtn, &QPushButton::clicked, this, &FanTab::apply);

        // Initialize simulation readout
        m_curve->setSimTemp(50);
    }

public slots:
    void refresh() { m_view->setPlainText(msigcRunCli({QStringLiteral("fan"), QStringLiteral("status")})); }
    void tach() {
        const QString tachOut = msigcRunSudoCli({QStringLiteral("fan"), QStringLiteral("tach")}, this);
        m_view->setPlainText(tachOut);
        QRegularExpression re(QStringLiteral("fan1:\\s*count=\\s*(\\d+).*?pwm=\\s*(\\d+)\\s*\\((\\d+)%\\)"));
        auto m = re.match(tachOut);
        if (m.hasMatch() && m_hwStatus) {
            m_hwStatus->setStyleSheet(QStringLiteral("font-weight: bold; color: #00d2ff; padding: 4px 8px; background-color: #142028; border: 1px solid #1e3a4b; border-radius: 4px;"));
            m_hwStatus->setText(tr("Live Tach: Fan1 at %1% PWM (%2 count / raw PWM %3)")
                                    .arg(m.captured(3))
                                    .arg(m.captured(1))
                                    .arg(m.captured(2)));
        }
    }
    void preview() { m_view->setPlainText(msigcRunCli(applyArgs(true))); }
    void apply() {
        const QString out = msigcRunSudoCli(applyArgs(false), this);
        m_view->setPlainText(out);
        if (out.contains(QStringLiteral("fan apply ok"))) {
            const QString tachOut = msigcRunSudoCli({QStringLiteral("fan"), QStringLiteral("tach")}, this);
            m_view->appendPlainText(tachOut);
            QRegularExpression re(QStringLiteral("fan1:\\s*count=\\s*(\\d+).*?pwm=\\s*(\\d+)\\s*\\((\\d+)%\\)"));
            auto m = re.match(tachOut);
            if (m.hasMatch() && m_hwStatus) {
                m_hwStatus->setStyleSheet(QStringLiteral("font-weight: bold; color: #00ff88; padding: 4px 8px; background-color: #1a221a; border: 1px solid #2e442e; border-radius: 4px;"));
                m_hwStatus->setText(tr("✓ Hardware Curve Active: Fan1 running at %1% PWM (%2 count / raw PWM %3)")
                                        .arg(m.captured(3))
                                        .arg(m.captured(1))
                                        .arg(m.captured(2)));
            } else if (m_hwStatus) {
                m_hwStatus->setStyleSheet(QStringLiteral("font-weight: bold; color: #00ff88; padding: 4px 8px; background-color: #1a221a; border: 1px solid #2e442e; border-radius: 4px;"));
                m_hwStatus->setText(tr("✓ Hardware Curve Applied (7 points written to NCT6685D Bank 11)"));
            }
        } else if (out.startsWith(QStringLiteral("error:")) && m_hwStatus) {
            m_hwStatus->setStyleSheet(QStringLiteral("font-weight: bold; color: #ff5555; padding: 4px 8px; background-color: #2a1515; border: 1px solid #552222; border-radius: 4px;"));
            m_hwStatus->setText(tr("✗ Error: ") + out);
        } else if (m_hwStatus) {
            m_hwStatus->setText(out.left(80));
        }
    }

    void exportJson() {
        QString path = QFileDialog::getSaveFileName(this, tr("Export Fan Curve JSON"),
                                                    QDir::homePath() + QStringLiteral("/fan-curve.json"),
                                                    tr("JSON Files (*.json)"));
        if (!path.isEmpty()) {
            QFile f(path);
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                f.write(m_curve->toJson());
                f.close();
            }
        }
        QApplication::clipboard()->setText(QString::fromUtf8(m_curve->toJson()));
        m_view->setPlainText(tr("Fan curve JSON copied to clipboard%1\nPoints: %2")
                                 .arg(path.isEmpty() ? QString() : tr(" and saved to %1").arg(path))
                                 .arg(m_curve->toPointsString()));
    }

    void importJson() {
        QString path = QFileDialog::getOpenFileName(this, tr("Import Fan Curve JSON"),
                                                    QDir::homePath(),
                                                    tr("JSON Files (*.json)"));
        if (!path.isEmpty()) {
            QFile f(path);
            if (f.open(QIODevice::ReadOnly)) {
                QByteArray data = f.readAll();
                f.close();
                if (m_curve->fromJson(data)) {
                    m_view->setPlainText(tr("Successfully imported fan curve from %1\nPoints: %2")
                                             .arg(path, m_curve->toPointsString()));
                } else {
                    m_view->setPlainText(tr("Failed to parse fan curve JSON from %1").arg(path));
                }
            }
        }
    }

    void setLogsVisible(bool on) {
        m_view->setVisible(on);
        m_refreshBtn->setEnabled(on);
        if (on) refresh();
    }

private:
    QStringList applyArgs(bool dryRun) const {
        QStringList a = {QStringLiteral("fan"), QStringLiteral("apply"),
                         QStringLiteral("--custom-points=") + m_curve->toPointsString()};
        if (dryRun) a += QStringLiteral("--dry-run");
        else a += QStringLiteral("--allow-writes");
        return a;
    }

    FanCurveWidget *m_curve = nullptr;
    QComboBox *m_oemKnob = nullptr;
    QSlider *m_simSlider = nullptr;
    QCheckBox *m_autoCycle = nullptr;
    QLabel *m_simTelemetry = nullptr;
    QTimer *m_cycleTimer = nullptr;
    int m_cycleDir = 1;

    QPlainTextEdit *m_view = nullptr;
    QPushButton *m_refreshBtn = nullptr;
    QLabel *m_hwStatus = nullptr;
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

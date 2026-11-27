# Fan Tab Refresh Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace the Fans tab's manual/simulated controls with live telemetry and real-time curve application.

**Architecture:** Keep the Qt6 GUI shell; edit `FanCurveWidget` for colour, live marker and click/context-menu interactions, and `FanTab` for control removal, debounced auto-apply and telemetry polling. All hardware I/O continues through the existing `msi-gc` CLI helpers — no Rust changes.

**Tech Stack:** Qt 6.12 / C++17 (`app/gui/msi-gc-gui.pro`), QTest (`app/gui/tests`), Rust CLI (`app/crates/cli`).

**Spec:** `docs/superpowers/specs/2026-11-27-fan-tab-refresh-design.md`

## Global Constraints

- Build with `qmake6` and `-Wall -Wextra -Wpedantic`; no warnings.
- Curve limits: at most 7 points, at least 2 points, new points >= 2 °C from existing points, temperatures/duties clamped to 0–100.
- Curve colour is `#00D2FF` (the app accent); do not introduce other new colours.
- Telemetry sources: CPU temp from `sensors --json`; fan RPM/duty from privileged `fan tach --json` (no hwmon fan inputs on this board).
- Use `msigcRunCli` for reads and `msigcRunSudoCli(args, this)` for writes; never change CLI contracts.
- Do not commit changes unless explicitly asked.

## Review Focus

- No hwmon fan inputs: `testFanFromTachJson` in Task 3 pins RPM/duty parsing from `fan tach --json` and `N/A` on error.
- Mixed hwmon chips (`acpitz`, `nvme`, `iwlwifi`, `coretemp`): `testCpuTempFromSensorsJson` in Task 3 pins `coretemp`/`Package id 0` preference.
- Dragging emits `curveChanged()` per mouse-move: `testAutoApplyDebounce` in Task 2 pins a 200 ms single-shot timer.
- Seventh point / 2 °C spacing on line double-click: `testLineDoubleClickRespectsPointLimit` in Task 1.
- Telemetry unavailable: `testLiveTempClampAndHide` in Task 1 pins marker hiding at `-1`.

---

### Task 1: Curve widget — blue theme, live marker, line double-click add, delete menu

**Files:**
- Modify: `app/gui/fancurvewidget.h`
- Modify: `app/gui/fancurvewidget.cpp`
- Modify: `app/gui/tests/tst_gui.cpp`
- Modify: `app/gui/tests/tests.pro`

**Interfaces:**
- Consumes: existing `CurvePoint`, `points()`, `setPoints()`, `addPointAt()`, `removeSelectedPoint()`, `curveChanged()`.
- Produces: `void setLiveTemp(int temp)` (0–100, `-1` hides; clamps other values); `int liveTemp() const`; protected `int curveHitTest(const QPointF &pos) const` returning nearest segment index or `-1` beyond 10 px. `simTemp()`, `setSimTemp()`, `simTempChanged`, `toJson()`, `fromJson()` are removed.

- [ ] **Step 1: Write failing tests** in `app/gui/tests/tst_gui.cpp`

Remove `testJsonRoundtrip` entirely. Add:
- `testLiveTempClampAndHide`: `w.setLiveTemp(-1)` → `liveTemp() == -1`; `w.setLiveTemp(200)` → `100`; `w.setLiveTemp(42)` → `42`.
- `testCurveLineDoubleClickAddsPoint`: set points `{30,20},{70,70}`; with widget size 480x280, double-click `QPoint(253,145)` (on the segment near 50 °C/45 %) via `QTest::mouseDClick`; expect 3 points and a point near `(50,45)`.
- `testSingleClickDoesNotAddPoint`: same 2 points, single-click `QPoint(253,145)`; expect 2 points.
- `testDoubleClickAwayFromCurveDoesNotAddPoint`: same 2 points, double-click `QPoint(240,40)` (far above line); expect 2 points.
- `testLineDoubleClickRespectsPointLimit`: `setPresetBalanced()` (7 points), double-click a point on a segment; expect still 7 points.
- `testCurveHitTestDistance`: local test subclass exposing protected `curveHitTest`; with 2 points, a point on the segment returns `0`, a point >10 px away returns `-1`.

Add `QTest::mouseClick` includes and `../fancurvewidget.h` is already included.

- [ ] **Step 2: Verify the tests fail**

Run: `cd app/gui/tests && qmake6 tests.pro && make -j$(nproc) && ./tst_gui`
Expected: compile failure for missing `setLiveTemp`/`liveTemp`/`curveHitTest` and failure of line-click tests.

- [ ] **Step 3: Implement the widget changes**

In `fancurvewidget.h/.cpp`:
- Remove `#include <QJsonArray>`, `<QJsonDocument>`, `<QJsonObject>`, `<QRegularExpression>` if unused; remove `toJson`/`fromJson`.
- Replace `m_simTemp` with `m_liveTemp = -1`; delete `simTemp()`, `setSimTemp()`, the `simTempChanged` signal, and every `emit simTempChanged(...)`. Add `setLiveTemp(int)` (clamp `-1` or `0..100`, call `update()`) and `liveTemp() const`.
- In `paintEvent`, replace all `QColor(255, 42, 64, ...)` / `QColor(255, 42, 64)` curve colours (fill gradient, polyline, point halo/outline, tooltip border) with `QColor(0, 210, 255, ...)` / `QColor(0, 210, 255)`; selected point brush becomes `QColor(200, 240, 255)`.
- Draw the crosshair/dashed guides/badge only when `m_liveTemp >= 0`, using `m_liveTemp` instead of `m_simTemp`; badge text `%1°C | %2%` unchanged.
- Add protected `curveHitTest`: for each drawn segment (including the flat edges to the plot borders), compute perpendicular distance from `pos` to the segment; return the closest segment index when the distance is <= 10 px, else `-1`.
- In `mousePressEvent` (left button): keep point hit-test → drag as first priority; when no point is hit, if `curveHitTest(e->position()) >= 0`, call `fromWidgetPos(e->position(), t, d)` then `addPointAt(t, d)`; otherwise deselect.
- Restore `mouseDoubleClickEvent`: left-double-click adds a point only when no existing point is hit and `curveHitTest(position) >= 0`; single click in `mousePressEvent` no longer adds points.
- In `contextMenuEvent`: only build a menu when `hitTest(e->pos()) >= 0`; keep the existing "Delete Point (%1°C, %2%)" action, enabled only when `m_points.size() > 2`, connected to `removeSelectedPoint()`; execute with `menu.exec(e->globalPosition().toPoint())`. No action when right-clicking away from a point. Keep `keyPressEvent` Delete/Backspace support.

- [ ] **Step 4: Run the tests and make sure they pass**

Run: `cd app/gui/tests && make -j$(nproc) && ./tst_gui`
Expected: all tests PASS, no compiler warnings.

- [ ] **Step 5: Commit**

No commit — changes stay in the working tree unless the user asks.

---

### Task 2: Fan tab — remove legacy controls, auto-apply on curve change

**Files:**
- Modify: `app/gui/fantab.h`
- Modify: `app/gui/fantab.cpp`
- Modify: `app/gui/tests/tst_gui.cpp`
- Modify: `app/gui/tests/tests.pro`

**Interfaces:**
- Consumes: `FanCurveWidget::curveChanged()` (signal), `applyArgs(bool dryRun) const` (existing private helper), `setLiveTemp(int)` from Task 1.
- Produces: `FanTab::autoApplyDelayMs` = `200` (public `static constexpr int`); private slot `onCurveChanged()`; private `autoApply()`; `apply()`, `exportJson()`, `importJson()` removed. `refresh()`, `tach()`, `preview()`, `setLogsVisible(bool)` unchanged.

- [ ] **Step 1: Write failing tests** in `app/gui/tests/tst_gui.cpp`

- Add `testAutoApplyDebounce`: `QCOMPARE(FanTab::autoApplyDelayMs, 200)`.
- Add `testPresetEmitsCurveChanged`: `QSignalSpy` on `FanCurveWidget::curveChanged`; `w.setPresetBalanced()` → spy count 1 (the trigger auto-apply relies on).
- Add `../fantab.h` and `../fantab.cpp` to `tests.pro` HEADERS/SOURCES.

- [ ] **Step 2: Verify the tests fail**

Run: `cd app/gui/tests && qmake6 tests.pro && make -j$(nproc) && ./tst_gui`
Expected: compile failure on `FanTab::autoApplyDelayMs`.

- [ ] **Step 3: Implement the FanTab cleanup and auto-apply**

In `fantab.h/.cpp`:
- Remove forward declarations, slots `apply`, `exportJson`, `importJson`, and members `m_autoCycle`, `m_simSlider`, `m_simTelemetry`, `m_cycleTimer`, `m_cycleDir`.
- Remove includes `QCheckBox`, `QClipboard`, `QDir`, `QFile`, `QFileDialog`, `QGroupBox`, `QSlider`.
- In the constructor: remove the "+ Add Point"/"- Delete Point" buttons and their `connect`s; remove the whole simulation group box and all simulation/auto-cycle wiring (slider, `simTempChanged`, cycle timer); remove Export/Import JSON buttons and their `connect`s; remove the Apply button and its `connect`.
- Keep preset/OEM/reset wiring; add `connect(m_curve, &FanCurveWidget::curveChanged, this, &FanTab::onCurveChanged)`.
- Add `static constexpr int autoApplyDelayMs = 200;` in the public section; create `QTimer *m_applyTimer` (single-shot) in the constructor, connected to `autoApply()`.
- `onCurveChanged()`: `m_applyTimer->start(autoApplyDelayMs)`.
- `autoApply()`: run `msigcRunSudoCli(applyArgs(false), this)`; append output to `m_view`; set `m_hwStatus` green on `fan apply ok`, red on `error:`, otherwise short fallback text. Remove the old `apply()` body (including its extra tach call).
- Initial `m_hwStatus` text becomes `tr("Curve applies automatically after each change")`; remove the old "Click Apply" wording.
- Delete `exportJson()` and `importJson()` implementations.

- [ ] **Step 4: Run the tests and make sure they pass**

Run: `cd app/gui/tests && make -j$(nproc) && ./tst_gui`
Expected: all tests PASS.

- [ ] **Step 5: Verify the GUI still builds headlessly**

Run: `cd app/gui/build && qmake6 ../msi-gc-gui.pro && make -j$(nproc) && QT_QPA_PLATFORM=offscreen ./msi-gc-gui --smoke`
Expected: clean build, smoke run exits 0.

---

### Task 3: Fan tab — real-time telemetry displays

**Files:**
- Modify: `app/gui/fantab.h`
- Modify: `app/gui/fantab.cpp`
- Modify: `app/gui/tests/tst_gui.cpp`

**Interfaces:**
- Consumes: `msigcRunCli` / `msigcRunSudoCli` from `../sudohelper.h`; `FanCurveWidget::setLiveTemp(int)` from Task 1.
- Produces: `static int cpuTempFromSensorsJson(const QByteArray &json)` (returns °C or `-1`); `static QPair<int,int> fanFromTachJson(const QByteArray &json)` (returns `{rpm, dutyPercent}` or `{-1,-1}`); private slot `pollTelemetry()`; members `m_fanLabel`, `m_cpuLabel`, `m_telemetryTimer`.

- [ ] **Step 1: Write failing tests** in `app/gui/tests/tst_gui.cpp`

- `testCpuTempFromSensorsJson`: JSON array with chips `acpitz` (temp1 = 28.0), `nvme` (Composite = 45.85), `coretemp` with `Core 0` = 60, `Core 1` = 62, `Package id 0` = 61; expect `61`. Variant without `Package id 0` expects `62` (hottest core). Invalid JSON returns `-1`.
- `testFanFromTachJson`: array with `{"channel":0,"count":800,"rpm":0,"pwm":0,"duty_percent":0}` and `{"channel":1,"count":839,"rpm":1609,"pwm":51,"duty_percent":20}`; expect `qMakePair(1609, 20)`. Invalid JSON returns `{-1,-1}`.

- [ ] **Step 2: Verify the tests fail**

Run: `cd app/gui/tests && make -j$(nproc) && ./tst_gui`
Expected: compile failure on the two new static functions.

- [ ] **Step 3: Implement telemetry polling**

In `fantab.h/.cpp`:
- Add `#include <QByteArray>`, `<QJsonArray>`, `<QJsonDocument>`, `<QJsonObject>`, `<QPair>`, `<QShowEvent>`, `<QHideEvent>` as needed.
- Add the two public static parsing functions; parse with `QJsonDocument::fromJson`, reject non-arrays and error strings. `cpuTempFromSensorsJson`: prefer chip `name == "coretemp"` and label `"Package id 0"`, else the maximum coretemp temperature, else the maximum valid temperature over all chips; ignore values outside `-40..135`. `fanFromTachJson`: prefer `channel == 1` with `rpm > 0`, else the first entry with `rpm > 0`, else the first entry with `duty_percent > 0`; return rounded `rpm` and `duty_percent`.
- Add a telemetry row between the curve and the action row: two `QLabel`s styled with the existing `font-weight: bold; color: #00d2ff` accent, initial text `tr("Fan: N/A")` and `tr("CPU: N/A")`. Keep labels readable when values are long (no fixed widths).
- Add `QTimer *m_telemetryTimer` with 1500 ms interval; `pollTelemetry()` gets CPU temp via `msigcRunCli({"sensors","--json"})` and fan data via `msigcRunSudoCli({"fan","tach","--json"}, this)`, updates labels to `tr("Fan: %1 RPM (%2%)")` / `tr("CPU: %1 °C")` or `N/A` on failure, and calls `m_curve->setLiveTemp(cpuTemp)`.
- Override `showEvent(QShowEvent*)` / `hideEvent(QHideEvent*)` to start/stop `m_telemetryTimer`; poll once on show so the display is not empty.

- [ ] **Step 4: Run all quality gates**

Run from the repo root: `bash scripts/test-all.sh`
Expected: all 8 gates pass (cargo fmt/clippy/test, Qt GUI and Tray builds, QTest suite, headless selftest and smoke, non-destructive CLI checks). Privileged tach check may be skipped when no credentials are cached — that is acceptable.

- [ ] **Step 5: Check the final diff**

Run: `git diff --stat && git diff --check`
Expected: only the six intended GUI/test/doc files changed; no whitespace errors. No commit.

---

## Self-Review Notes

- Every requested removal has a task: Auto Cycle and simulation (Task 2), Apply (Task 2), JSON Import/Export (Tasks 1 and 2), Add/Delete buttons (Task 2).
- Every requested addition has a task: telemetry (Task 3), blue curve (Task 1), click-to-add on line (Task 1), right-click Delete menu (Task 1, retained), immediate apply (Task 2).
- Naming is consistent across tasks: `setLiveTemp`, `curveHitTest`, `autoApplyDelayMs`, `cpuTempFromSensorsJson`, `fanFromTachJson`, `pollTelemetry`.

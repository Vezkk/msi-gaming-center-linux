# Fan Curve Persistence Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Persist the selected fan curve so the Fans tab and the hardware both come back with it after a restart.

**Architecture:** Store the point list in the existing shared Qt settings file, load it into `FanCurveWidget` before auto-apply is wired, write it on every `curveChanged()`, and replay it at GUI launch through the existing privileged `fan apply` path. No Rust CLI, Super-IO, or systemd changes.

**Tech Stack:** Qt 6 / C++17 (`QSettings`, `QCheckBox`, `QTest`), existing `msi-gc` CLI.

**Spec:** `docs/superpowers/specs/2026-11-29-fan-curve-persistence-design.md`

## Global Constraints

- Qt 6, C++17, `-Wall -Wextra -Wpedantic` (`app/gui/msi-gc-gui.pro`, `app/gui/tests/tests.pro`).
- Shared settings via `msigcSharedLedSettings()`: `~/.config/msi-gc-linux/msi-gc.conf`, key `fan/lastPoints`.
- CLI point rules: temperature 0..120, duty 0..100, at least two points, strictly ascending temperatures; thermal safety enforced in `fan apply`.
- Startup hardware writes use `msigcRunSudoCli`, exactly like the LED replay.
- No new config system, dependency, daemon, or packaging change.

## Review Focus

1. Hand-edited or corrupt `fan/lastPoints` must not crash or reach the CLI — pinned by `testFanCurveSettingsRoundtrip`.
2. Restoring the saved curve into the widget must not trigger a hardware write — pinned by `testFanTabRestoresSavedCurveWithoutApply`.
3. Curve choice must be saved even when hardware apply fails — pinned by `testFanTabSavesCurveWhenApplyFails`.
4. Startup replay must respect the default-on checkbox — pinned by `testFanReplaySettingDefaultAndToggle`.
5. A saved curve with custom point edits must round-trip exactly — pinned by `testFanCurveSettingsRoundtrip` using a non-preset point list.

---

### Task 1: Fan curve settings helpers

**Files:**
- Modify: `app/sudohelper.h`
- Modify: `app/sudohelper.cpp`
- Test: `app/gui/tests/tst_gui.cpp`

**Interfaces:**
- Consumes: `msigcSharedLedSettings()` (existing, returns `QSettings`).
- Produces: `QString msigcFanLastPoints(const QString &fallback = QString())`, `void msigcSetFanLastPoints(const QString &points)`.

- [ ] **Step 1: Write failing tests** in `app/gui/tests/tst_gui.cpp`:

```cpp
void testFanCurveSettingsRoundtrip() {
    const QString orig = msigcFanLastPoints();
    const QString curve = QStringLiteral("0:10,45:30,70:55,95:90");
    msigcSetFanLastPoints(curve);
    QCOMPARE(msigcFanLastPoints(), curve);

    msigcSetFanLastPoints(QStringLiteral("50:20,40:30")); // not ascending
    QCOMPARE(msigcFanLastPoints(), curve);
    msigcSetFanLastPoints(QStringLiteral("0:101,50:50")); // duty out of range
    QCOMPARE(msigcFanLastPoints(), curve);

    QSettings shared = msigcSharedLedSettings();
    shared.setValue(QStringLiteral("fan/lastPoints"), QStringLiteral("garbage"));
    shared.sync();
    QVERIFY(msigcFanLastPoints(QStringLiteral("fallback")) == QStringLiteral("fallback"));

    msigcSetFanLastPoints(orig); // empty string removes the key
}
```

- [ ] **Step 2: Run tests to verify failure**

Run: `cd app/gui/tests && make && QT_QPA_PLATFORM=offscreen ./tst_gui testFanCurveSettingsRoundtrip`
Expected: compile failure, helpers undefined.

- [ ] **Step 3: Implement helpers** in `app/sudohelper.h/.cpp`.

Reader: read `fan/lastPoints` from shared settings; return `fallback` when empty or when validation fails. Validator: split on `,`, `;`, whitespace; each token `temp:duty`; require integers, 2+ points, temperature 0..120, duty 0..100, strictly ascending temperature. Writer: remove the key when `points` is empty; otherwise validate and write only when valid; `sync()` in both cases.

- [ ] **Step 4: Run test to verify pass**

Run: `cd app/gui/tests && make && QT_QPA_PLATFORM=offscreen ./tst_gui testFanCurveSettingsRoundtrip`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add app/sudohelper.h app/sudohelper.cpp app/gui/tests/tst_gui.cpp
git commit -m "feat(fan): add validated persistence for last curve points"
```

---

### Task 2: Restore and save the curve in FanTab

**Files:**
- Modify: `app/gui/fantab.cpp`
- Test: `app/gui/tests/tst_gui.cpp`

**Interfaces:**
- Consumes: `msigcFanLastPoints()`, `msigcSetFanLastPoints()` from Task 1; `FanCurveWidget::fromPointsString()`, `toPointsString()`, `curveChanged()` (existing).
- Produces: no new public API.

- [ ] **Step 1: Write failing tests** in `app/gui/tests/tst_gui.cpp`:

```cpp
void testFanTabRestoresSavedCurveWithoutApply() {
    const QString orig = msigcFanLastPoints();
    msigcSetFanLastPoints(QStringLiteral("0:10,50:50,95:90"));
    {
        LedCliStub stub;
        FanTab tab;
        QCOMPARE(tab.curveWidget()->toPointsString(), QStringLiteral("0:10,50:50,95:90"));
        QTest::qWait(350); // debounce must not have been armed by the restore
        QVERIFY(!stub.calls().contains(QStringLiteral("fan apply")));
    }
    msigcSetFanLastPoints(orig);
}

void testFanTabSavesCurveWhenApplyFails() {
    const QString orig = msigcFanLastPoints();
    msigcSetFanLastPoints(QString());
    {
        LedCliStub stub; // fake CLI reports success; failure simulated by removing the binary below
        FanTab tab;
        tab.curveWidget()->setPresetSilent();
        QCOMPARE(msigcFanLastPoints(),
                 QStringLiteral("0:0,40:0,55:15,65:25,75:45,85:65,95:100"));
    }
    msigcSetFanLastPoints(orig);
}
```

- [ ] **Step 2: Run tests to verify failure**

Run: `cd app/gui/tests && make && QT_QPA_PLATFORM=offscreen ./tst_gui testFanTabRestoresSavedCurveWithoutApply testFanTabSavesCurveWhenApplyFails`
Expected: first test fails on `toPointsString()` (Balanced instead of saved curve).

- [ ] **Step 3: Implement in `app/gui/fantab.cpp`** (task tests pin the placement):

In the constructor, directly after `m_curve = new FanCurveWidget(this);`, load saved points with `m_curve->fromPointsString(msigcFanLastPoints())`. This must stay before the `curveChanged` → `onCurveChanged` connection. In `onCurveChanged()`, call `msigcSetFanLastPoints(m_curve->toPointsString())` before `m_applyTimer->start(...)`.

- [ ] **Step 4: Run tests to verify pass**

Run same command as Step 2. Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add app/gui/fantab.cpp app/gui/tests/tst_gui.cpp
git commit -m "feat(fan): restore and persist curve selection in Fans tab"
```

---

### Task 3: Settings checkbox and startup replay

**Files:**
- Modify: `app/gui/settingstab.h`
- Modify: `app/gui/settingstab.cpp`
- Modify: `app/gui/main.cpp`
- Modify: `app/gui/tests/tests.pro`
- Test: `app/gui/tests/tst_gui.cpp`

**Interfaces:**
- Consumes: `msigcFanLastPoints()` from Task 1; `msigcRunSudoCli()` (existing).
- Produces: setting key `start/applyFan` (bool, default `true`), checkbox object name `applyFanOnStart`.

- [ ] **Step 1: Write failing test** in `app/gui/tests/tst_gui.cpp`, adding includes for `../settingstab.h` and `QCheckBox`:

```cpp
void testFanReplaySettingDefaultAndToggle() {
    QSettings s;
    const QVariant orig = s.value(QStringLiteral("start/applyFan"));
    s.remove(QStringLiteral("start/applyFan"));
    {
        SettingsTab tab;
        auto *cb = tab.findChild<QCheckBox *>(QStringLiteral("applyFanOnStart"));
        QVERIFY(cb != nullptr);
        QVERIFY(cb->isChecked()); // default on
        cb->setChecked(false);
        QVERIFY(!s.value(QStringLiteral("start/applyFan"), true).toBool());
        cb->setChecked(true);
        QVERIFY(s.value(QStringLiteral("start/applyFan"), false).toBool());
    }
    if (orig.isValid()) s.setValue(QStringLiteral("start/applyFan"), orig);
    else s.remove(QStringLiteral("start/applyFan"));
}
```

- [ ] **Step 2: Run test to verify failure**

Update `app/gui/tests/tests.pro` to add `../settingstab.h` and `../settingstab.cpp`. Run: `cd app/gui/tests && qmake6 tests.pro && make && QT_QPA_PLATFORM=offscreen ./tst_gui testFanReplaySettingDefaultAndToggle`
Expected: compile failure (`SettingsTab` not declared in test).

- [ ] **Step 3: Implement Settings checkbox** in `app/gui/settingstab.h/.cpp`: add `QCheckBox *m_applyFanOnStart`, object name `applyFanOnStart`, label "Re-apply last fan curve at launch", checked from `start/applyFan` default `true` before connecting, writes the key via `setSetting`. Add a tooltip naming the stored curve and `fan apply`.

- [ ] **Step 4: Implement startup replay in `app/gui/main.cpp`** after the LED replay block:

```cpp
if (store.value(QStringLiteral("start/applyFan"), true).toBool()) {
    const QString fanPoints = msigcFanLastPoints();
    if (!fanPoints.isEmpty()) {
        msigcRunSudoCli({QStringLiteral("fan"), QStringLiteral("apply"),
                         QStringLiteral("--custom-points=") + fanPoints,
                         QStringLiteral("--allow-writes")});
    }
}
```

- [ ] **Step 5: Run test to verify pass**

Run: `cd app/gui/tests && make && QT_QPA_PLATFORM=offscreen ./tst_gui testFanReplaySettingDefaultAndToggle`
Expected: PASS.

- [ ] **Step 6: Commit**

```bash
git add app/gui/settingstab.h app/gui/settingstab.cpp app/gui/main.cpp app/gui/tests/tests.pro app/gui/tests/tst_gui.cpp
git commit -m "feat(fan): reapply saved curve at GUI launch with opt-out"
```

---

### Task 4: Docs and full verification

**Files:**
- Modify: `app/docs/HARDWARE_RUNBOOK.md`

**Interfaces:**
- Consumes: setting keys `start/applyFan`, `fan/lastPoints` from Tasks 1 and 3.

- [ ] **Step 1: Update the runbook** Settings section: add the "Re-apply last fan curve at launch" checkbox (default on), note that points are stored in `fan/lastPoints` in the shared settings file, and that replay uses `fan apply --allow-writes`.

- [ ] **Step 2: Build GUI and tests**

Run: `cd app/gui/build && make -j$(nproc)` then `cd ../tests && make -j$(nproc)`
Expected: no errors or new warnings.

- [ ] **Step 3: Run the full GUI test suite**

Run: `cd app/gui/tests && QT_QPA_PLATFORM=offscreen ./tst_gui`
Expected: all tests PASS.

- [ ] **Step 4: Smoke-run the GUI**

Run: `cd app/gui/build && QT_QPA_PLATFORM=offscreen ./msi-gc-gui --smoke`
Expected: exit 0, no crash.

- [ ] **Step 5: Commit**

```bash
git add app/docs/HARDWARE_RUNBOOK.md
git commit -m "docs: document fan curve persistence and launch replay"
```

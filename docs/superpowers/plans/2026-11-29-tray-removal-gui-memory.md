# Tray Default Removal and GUI Memory Reduction Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans; implement inline in this session.

**Goal:** Make GUI the default launch target without deleting tray files, then reduce GUI memory by creating LED and Settings tabs lazily.

**Architecture:** `run.sh` default becomes `gui`; `--tray-only` stays as manual opt-in. `MainWindow` keeps the Fans tab eager and creates LED/Settings on first selection, preserving tab order with placeholders and deferring log-signal wiring until tabs exist.

**Tech Stack:** Bash launcher, Qt 6 / C++17, QTest.

**Spec:** conversation plan in this session; no separate spec file.

## Global Constraints

- Qt 6, C++17, `-Wall -Wextra -Wpedantic`.
- Tray source, build config, and packaging stay unchanged.
- GUI startup replay behavior from `d4515e1` stays unchanged.
- Tests use isolated config via `XDG_CONFIG_HOME` from the previous task.

## Review Focus

- Default launcher must not start or build tray; explicit `--tray-only` still does.
- `--stop` and `--status` still handle tray instances.
- Lazy tabs must keep LED/Settings tab order and visible labels.
- `logs/enabled` toggled before LED tab exists must reach it when created.
- `fanTab()`, `ledTab()`, `settingsTab()` must never return null to callers that need the widget.

---

### Task 1: launcher default GUI-only

**Files:**
- Modify: `run.sh`
- Modify: `scripts/tests/tst_run_no_cargo.sh`
- Modify: `app/docs/HARDWARE_RUNBOOK.md`

**Interfaces:**
- Consumes: existing `MODE` parsing, `build_tray`, `launch_one`.
- Produces: no-arg launch starts GUI only; `--tray-only` still starts tray.

- [ ] **Step 1: write failing tests** in `scripts/tests/tst_run_no_cargo.sh`: default launch starts GUI, no tray; `--tray-only` still starts tray; `--stop` still stops tray.

- [ ] **Step 2: run test to verify failure**

Run: `bash scripts/tests/tst_run_no_cargo.sh`
Expected: FAIL on default-launch test.

- [ ] **Step 3: change `run.sh` default and help text; keep tray paths for explicit modes and stop/status.**

- [ ] **Step 4: run launcher test to verify pass**

Run: `bash scripts/tests/tst_run_no_cargo.sh`
Expected: PASS.

- [ ] **Step 5: update runbook section 6.**

### Task 2: lazy LED and Settings tabs

**Files:**
- Modify: `app/gui/mainwindow.h`, `app/gui/mainwindow.cpp`
- Modify: `app/gui/tests/tests.pro`, `app/gui/tests/tst_gui.cpp`

**Interfaces:**
- Consumes: `FanTab`, `LedTab`, `SettingsTab`, `QTabWidget`.
- Produces: `MainWindow` creates LED/Settings tabs on demand via `ledTab()` / `settingsTab()` and `currentChanged`.

- [ ] **Step 1: write failing tests** in `tst_gui.cpp`: LED/Settings not constructed initially, constructed on selection, tab order/labels preserved, log toggle before LED construction reaches later LED tab.

- [ ] **Step 2: run tests to verify failure**

Run: `cd app/gui/tests && qmake6 tests.pro && make && QT_QPA_PLATFORM=offscreen ./tst_gui`
Expected: FAIL, accessors or behavior missing.

- [ ] **Step 3: implement lazy tab creation in `MainWindow`.**

- [ ] **Step 4: run full GUI test suite to verify pass**

Run: `cd app/gui/tests && QT_QPA_PLATFORM=offscreen ./tst_gui`
Expected: PASS.

- [ ] **Step 5: build GUI and smoke**

Run: `cd app/gui/build && qmake6 ../msi-gc-gui.pro && make && QT_QPA_PLATFORM=offscreen ./msi-gc-gui --smoke`
Expected: exit 0.

- [ ] **Step 6: measure GUI memory before/after**

Run: RSS/PSS sample on `msi-gc-gui` only.
Expected: PSS decrease or no regression; report actual numbers.

# Autostart and Unified Configuration Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Ship packages that start the panel at login with no window and no tray icon, apply saved fan/LED settings to hardware immediately, and keep all user settings in one Qt config file.

**Architecture:** XDG autostart entry in `/etc/xdg/autostart/` runs `msi-gc-gui --start-hidden` inside the graphical session. A new settings accessor plus one-time migration folds the two legacy INI files into `~/.config/msi-gc-linux/msi-gc.conf`. `QLocalServer`/`QLocalSocket` implements single-instance reopen. The separate tray binary is removed from builds, packages and launcher paths; its source stays in the repo unused.

**Tech Stack:** Qt 6 Widgets (`QSettings`, `QLocalServer`, `QLocalSocket`, `QTest`), C++17, qmake6, Rust CLI unchanged, XDG autostart spec, deb/RPM/PKGBUILD/tarball packaging.

**Spec:** approved design in conversation (2026-11-29): autostart enabled at install, no tray, one config, hardware writes kept under current polkit rule.

## Global Constraints

- Qt 6, C++17, `-Wall -Wextra -Wpedantic`; CI builds GUI and tests with `qmake6`.
- Rust crates, `Cargo.toml`, `Cargo.lock` unchanged.
- Polkit rule `app/packaging/polkit/50-msi-gc.rules` unchanged; keep `subject.local && subject.active`.
- Root service `app/packaging/systemd/msi-gc-restore.service` unchanged.
- Unified config path: `$XDG_CONFIG_HOME/msi-gc-linux/msi-gc.conf` (default `~/.config/msi-gc-linux/msi-gc.conf`).
- Autostart entry path: `/etc/xdg/autostart/msi-gc.desktop`. Per-user disable: `~/.config/autostart/msi-gc.desktop` with `Hidden=true`.
- Tray source `app/tray/` stays in repo but is not built, installed, launched or documented as runnable.
- Startup defaults: `start/applyLed=true`, `start/applyFan=true`.
- Startup apply failure: log to `$XDG_CACHE_HOME/msi-gc/startup-apply.log` and show the window once.

## Review Focus

- Legacy config files with user values must survive migration unchanged; losing favorites or fan curve would be a regression — `testConfigMigration` in Task 2.
- `--start-hidden` must leave the window hidden while still replaying settings — `testHiddenStartFlag` in Task 2, smoke check in Task 4.
- Second GUI launch must show the running window instead of opening a second process — `testStartupSocketName` in Task 2 plus manual/QProcess check in Task 4.
- Autostart must be installed by every package route and must not appear in the menu — static check in Task 5 and `tst_public_scrub.sh` extension.
- Hardware apply failure at unattended startup must not leave an invisible dead app — failure-path test in Task 4.

---

### Task 1: Config accessor and migration

**Files:**
- Modify: `app/sudohelper.h:29` (add declarations)
- Modify: `app/sudohelper.cpp:71-73` (add implementations after `msigcSharedLedSettings`)
- Test: `app/gui/tests/tst_gui.cpp`

**Interfaces:**
- Produces: `QSettings msigcAppSettings();` returns a `QSettings` for org `msi-gc-linux`, app `msi-gc`.
- Produces: `void msigcMigrateLegacySettings();` copies legacy keys into the unified file, sets `general/configVersion=1`, never deletes legacy files, and is idempotent.

- [ ] **Step 1: Write failing migration test in `app/gui/tests/tst_gui.cpp`**

Add slot `testConfigMigration`: with `XDG_CONFIG_HOME` already redirected in `initTestCase`, write `logs/enabled=true`, `start/applyFan=false`, `led/fav/count=1`, `led/fav/0/name=Favorite 1`, `led/fav/0/color=#ffff00`, `led/lastRgb=#ff0000` via `QSettings("msi-gc-linux", "MSI Gaming Center (Linux)")`. Call `msigcMigrateLegacySettings()`. Assert `msigcAppSettings()` contains the same values and `general/configVersion == 1`. Call migration a second time after changing a migrated value, assert the new value survives. Assert the legacy file still exists.

- [ ] **Step 2: Run the test to verify it fails**

Run: `cd app/gui/tests && qmake6 tests.pro && make -j$(nproc) && QT_QPA_PLATFORM=offscreen ./tst_gui testConfigMigration`
Expected: compile error — `msigcAppSettings` and `msigcMigrateLegacySettings` not declared.

- [ ] **Step 3: Implement the accessor and migration**

Implement `msigcAppSettings()` as `QSettings(QStringLiteral("msi-gc-linux"), QStringLiteral("msi-gc"))`. Implement migration: return early if `general/configVersion` is valid; read `QSettings("msi-gc-linux", "MSI Gaming Center (Linux)")`, copy only keys that are absent in the target (`logs/enabled`, `exit/ledOff`, `exit/restoreFans`, `start/applyLed`, `start/applyFan`, all `led/fav/*` keys found, `led/lastRgb`, `led/lastMode`); also read `QSettings("msi-gc-linux", "msi-gc-tray")` for `led/rgbOn` when absent; set `general/configVersion=1`; call `sync()` on both stores.

- [ ] **Step 4: Run the test to verify it passes**

Run: `cd app/gui/tests && make -j$(nproc) && QT_QPA_PLATFORM=offscreen ./tst_gui testConfigMigration`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add app/sudohelper.h app/sudohelper.cpp app/gui/tests/tst_gui.cpp
git commit -m "feat(config): add unified settings accessor and legacy migration"
```

### Task 2: Hidden-start and single-instance helpers

**Files:**
- Create: `app/gui/startup.h`, `app/gui/startup.cpp`
- Modify: `app/gui/msi-gc-gui.pro`, `app/gui/tests/tests.pro`, `app/gui/tests/tst_gui.cpp`

**Interfaces:**
- Produces: `bool msigcStartHiddenRequested(const QStringList &args);` true when args contain `--start-hidden`.
- Produces: `QString msigcStartupSocketName();` returns `msi-gc-gui-<uid>` on Unix (`getuid()` from `<unistd.h>`), `msi-gc-gui` elsewhere.

- [ ] **Step 1: Write failing tests**

Add slots `testHiddenStartFlag` (assert true for `{"msi-gc-gui","--start-hidden"}`, false for `{"msi-gc-gui"}`, false for `{"msi-gc-gui","--smoke"}`) and `testStartupSocketName` (assert non-empty, starts with `msi-gc-gui-` on Linux).

- [ ] **Step 2: Run tests to verify failure**

Run: `cd app/gui/tests && qmake6 tests.pro && make -j$(nproc) && QT_QPA_PLATFORM=offscreen ./tst_gui testHiddenStartFlag testStartupSocketName`
Expected: compile error — helpers not declared.

- [ ] **Step 3: Implement helpers and wire build files**

Create the two files with the signatures above. Add `startup.h` to `HEADERS` and `startup.cpp` to `SOURCES` in both `app/gui/msi-gc-gui.pro` and `app/gui/tests/tests.pro`.

- [ ] **Step 4: Run tests to verify pass**

Run: `cd app/gui/tests && qmake6 tests.pro && make -j$(nproc) && QT_QPA_PLATFORM=offscreen ./tst_gui testHiddenStartFlag testStartupSocketName`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add app/gui/startup.h app/gui/startup.cpp app/gui/msi-gc-gui.pro app/gui/tests/tests.pro app/gui/tests/tst_gui.cpp
git commit -m "feat(gui): add hidden-start and single-instance helpers"
```

### Task 3: Route all GUI settings through unified config

**Files:**
- Modify: `app/gui/main.cpp:49,75`, `app/gui/mainwindow.cpp:17`, `app/gui/settingstab.cpp:13-19`, `app/gui/ledtab.cpp:828,841`

**Interfaces:**
- Consumes: `msigcAppSettings()` from Task 1.

- [ ] **Step 1: Write failing test**

Add slot `testUnifiedConfigKeys`: write `logs/enabled=true` and `start/applyLed=false` through `msigcAppSettings()`, construct `SettingsTab` and `MainWindow`, assert `findChild<QCheckBox*>("showLogs")` is checked and `MainWindow` log visibility follows `msigcAppSettings()` value. Use existing test patterns from `testSettingsTabApplyFanDefault`.

- [ ] **Step 2: Run test to verify failure**

Run: `cd app/gui/tests && make -j$(nproc) && QT_QPA_PLATFORM=offscreen ./tst_gui testUnifiedConfigKeys`
Expected: FAIL — widgets still read the legacy default store.

- [ ] **Step 3: Replace plain `QSettings s;` / `store;` in the four files with `QSettings s = msigcAppSettings();` (and equivalent for `store`). Do not change existing key names. Change the default of `start/applyLed` from `false` to `true` in `settingstab.cpp:56` and `main.cpp:52`.

- [ ] **Step 4: Run test to verify pass**

Run: `cd app/gui/tests && make -j$(nproc) && QT_QPA_PLATFORM=offscreen ./tst_gui testUnifiedConfigKeys`
Expected: PASS.

- [ ] **Step 5: Commit**

```bash
git add app/gui/main.cpp app/gui/mainwindow.cpp app/gui/settingstab.cpp app/gui/ledtab.cpp app/gui/tests/tst_gui.cpp
git commit -m "feat(gui): read and write settings from unified config"
```

### Task 4: Startup replay, hidden launch and single instance

**Files:**
- Modify: `app/gui/main.cpp`, `app/gui/msi-gc-gui.pro`
- Test: `app/gui/tests/tst_gui.cpp`

**Interfaces:**
- Consumes: `msigcStartHiddenRequested`, `msigcStartupSocketName` from Task 2; `msigcAppSettings`, `msigcMigrateLegacySettings` from Task 1.

- [ ] **Step 1: Add failing failure-path test**

Add slot `testStartupApplyFailureVisible`: add `--startup-apply-fail` as a test-only argument recognized by `main.cpp` (forces the replay CLI calls to return failure) and assert via a `QProcess` run with `QT_QPA_PLATFORM=offscreen` that the process stays alive and that `startup-apply.log` is created under the redirected `XDG_CACHE_HOME`. Keep this test skipped when `MSI_GC_SKIP_PROCESS_TESTS=1` is set.

- [ ] **Step 2: Run test to verify failure**

Run: `cd app/gui/tests && make -j$(nproc) && QT_QPA_PLATFORM=offscreen ./tst_gui testStartupApplyFailureVisible`
Expected: FAIL — flag and log not implemented.

- [ ] **Step 3: Implement startup changes in `main.cpp`**

Order: create `QApplication`; parse `--smoke`, `--selftest`, `--start-hidden`; call `msigcMigrateLegacySettings()`; construct `MainWindow`; if a `QLocalSocket` connects to `msigcStartupSocketName()` within 250 ms, send `show\n`, wait 250 ms, and return 0; otherwise create `QLocalServer`, remove any stale server, listen on that name, and on `newConnection` call `window.show()`, `raise()`, `activateWindow()`; run startup LED and fan replay from `msigcAppSettings()` using existing CLI calls, capture output, and on failure append the output to `$XDG_CACHE_HOME/msi-gc/startup-apply.log` and call `window.show()`; connect `aboutToQuit` as today using `msigcAppSettings()`; call `window.show()` only when `!hidden`; `return app.exec()`. Add `QT += network` to `app/gui/msi-gc-gui.pro`.

- [ ] **Step 4: Run tests and smoke checks**

Run: `cd app/gui/tests && make -j$(nproc) && QT_QPA_PLATFORM=offscreen ./tst_gui`
Run: `QT_QPA_PLATFORM=offscreen app/gui/build/msi-gc-gui --smoke`
Run: `QT_QPA_PLATFORM=offscreen app/gui/build/msi-gc-gui --selftest`
Expected: all PASS; no window shown in smoke run.

- [ ] **Step 5: Commit**

```bash
git add app/gui/main.cpp app/gui/msi-gc-gui.pro app/gui/tests/tst_gui.cpp
git commit -m "feat(gui): autostart hidden with settings replay and single instance"
```

### Task 5: Autostart entry and packaging routes

**Files:**
- Create: `app/packaging/autostart/msi-gc.desktop`
- Modify: `app/packaging/PKGBUILD`, `app/packaging/rpm/msi-gc.spec`, `app/packaging/debian/rules`, `app/packaging/debian/msi-gc.install`, `app/dist/install.sh`, `scripts/tests/tst_public_scrub.sh`

**Interfaces:**
- Consumes: none.

- [ ] **Step 1: Add failing static test**

Extend `scripts/tests/tst_public_scrub.sh` to assert: `app/packaging/autostart/msi-gc.desktop` exists, contains `Exec=/usr/bin/msi-gc-gui --start-hidden` and `TryExec=/usr/bin/msi-gc-gui`; each of `PKGBUILD`, `rpm/msi-gc.spec`, `debian/msi-gc.install`, `dist/install.sh` references `autostart/msi-gc.desktop`; none of them references `msi-gc-tray`.

- [ ] **Step 2: Run test to verify failure**

Run: `bash scripts/tests/tst_public_scrub.sh`
Expected: FAIL on missing autostart file.

- [ ] **Step 3: Create autostart entry**

Create the desktop file with keys: `Type=Application`, `Version=1.5`, `Name=MSI Gaming Center (Linux)`, `Exec=/usr/bin/msi-gc-gui --start-hidden`, `TryExec=/usr/bin/msi-gc-gui`, `Terminal=false`, `NoDisplay=true`, `X-GNOME-Autostart-enabled=true`.

- [ ] **Step 4: Wire every package route**

Install the file as `/etc/xdg/autostart/msi-gc.desktop` in PKGBUILD `package()`, RPM `%install` with `%files` entry, Debian `msi-gc.install`, and tarball `install.sh`. In the tarball route, `sed` the two `/usr/bin/msi-gc-gui` occurrences to `$WRAPPER_DIR/msi-gc-gui`. Add uninstall removal lines for the autostart file. Remove all `msi-gc-tray` build/install references from these four files.

- [ ] **Step 5: Run test to verify pass**

Run: `bash scripts/tests/tst_public_scrub.sh`
Expected: PASS.

- [ ] **Step 6: Commit**

```bash
git add app/packaging/autostart/msi-gc.desktop app/packaging/PKGBUILD app/packaging/rpm/msi-gc.spec app/packaging/debian/rules app/packaging/debian/msi-gc.install app/dist/install.sh scripts/tests/tst_public_scrub.sh
git commit -m "feat(packaging): install XDG autostart entry and drop tray binaries"
```

### Task 6: Deactivate tray in launcher, CI and docs

**Files:**
- Modify: `run.sh`, `.github/workflows/ci.yml`, `app/packaging/msi-gc.install`, `README.md`, `app/docs/HARDWARE_RUNBOOK.md`, `app/docs/BIOS_NOTES.md`, `app/dist/DISTRIBUTE.md`

**Interfaces:**
- Consumes: none.

- [ ] **Step 1: Write failing static test**

Extend `scripts/tests/tst_public_scrub.sh` to assert: `run.sh` and `.github/workflows/ci.yml` contain no `msi-gc-tray` or `--tray-only` references; no packaged doc instructs the user to start the tray.

- [ ] **Step 2: Run test to verify failure**

Run: `bash scripts/tests/tst_public_scrub.sh`
Expected: FAIL on tray references.

- [ ] **Step 3: Remove tray paths**

In `run.sh`: drop `TRAY_BIN`, `build_tray`, `--tray-only`, `--all`, tray lines in `--stop`, `--status`, and launch logic; keep GUI-only behavior and `--gui-only` as a no-op alias; update header/usage and auth messages. In CI: delete the tray build step. In `app/packaging/msi-gc.install`: no tray references (verify only). Do not delete `app/tray/`.

- [ ] **Step 4: Update docs**

Document: autostart at login, no window and no tray icon, settings file path, how to disable autostart with `~/.config/autostart/msi-gc.desktop` containing `Hidden=true`, how to reopen the window by launching the desktop entry again, and that saved fan/LED settings are written at startup under the existing polkit rule. Remove tray instructions.

- [ ] **Step 5: Run all checks**

Run: `cd app && cargo fmt -- --check && cargo clippy --workspace --all-targets -- -D warnings && cargo test --workspace`
Run: `cd app/gui/tests && qmake6 tests.pro && make -j$(nproc) && QT_QPA_PLATFORM=offscreen ./tst_gui`
Run: `cd app/gui/build && qmake6 ../msi-gc-gui.pro && make -j$(nproc) && QT_QPA_PLATFORM=offscreen ./msi-gc-gui --smoke && QT_QPA_PLATFORM=offscreen ./msi-gc-gui --selftest`
Run: `bash scripts/tests/tst_public_scrub.sh && bash scripts/tests/tst_run_no_cargo.sh`
Expected: all PASS.

- [ ] **Step 6: Commit**

```bash
git add run.sh .github/workflows/ci.yml app/packaging/msi-gc.install README.md app/docs/HARDWARE_RUNBOOK.md app/docs/BIOS_NOTES.md app/dist/DISTRIBUTE.md scripts/tests/tst_public_scrub.sh
git commit -m "docs(build): deactivate tray and document login autostart"
```

# LED State Tracking & Synchronization Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Implement hardware-authoritative LED state detection, monitoring, and inter-component synchronization across the CLI, Qt GUI, and System Tray.

**Architecture:** A read-only `msi-gc led status` command queries Super-IO registers (Bank 8 `0x00`, `0x02–0x04`, `0x22`) for hardware truth, with a unified fallback for HID. A shared configuration file acts as the inter-process synchronization bus, observed by both GUI and Tray via `QFileSystemWatcher` and queried on startup.

**Tech Stack:** Rust (superio crate, cli crate), C++17 / Qt6 (Widgets, QSettings, QFileSystemWatcher, QProcess)

**Spec:** [docs/superpowers/specs/2026-11-18-led-state-tracking-design.md](file:///home/kaan/Projects/msi-gaming-center-linux/docs/superpowers/specs/2026-11-18-led-state-tracking-design.md)

## Global Constraints
- Read operations (`msi-gc led status`, `probe`, `list`) must remain completely unprivileged and safe to run at any time.
- All hardware writes must remain gated by `WriteGate` (requiring `--allow-writes`, root privileges, and MSI vendor verification).
- Do not introduce long-running background daemon processes or external D-Bus dependencies at this stage.
- Follow existing codebase patterns: `msi-gc-linux` QSettings org/app name for shared state, `msigcLog` for tracing.

## Review Focus
1. **Zero-color vs Engine disable**: If color registers are `000000` but bit 7 of reg 0 is set, or if color is `FF0000` but bit 7 is clear, `rgb_on` must evaluate accurately to `false` (lights are dark).
2. **HDD LED bit inversion**: In bank 8 reg 0x22, bit 7 is disable (`0` = ON, `128` / `0x80` = OFF). The parser must not invert this logic.
3. **QFileSystemWatcher file replacement vs modification**: When `QSettings` writes out a file, some platforms perform an atomic replace (creating a new inode), which can drop QFileSystemWatcher file watches. The watcher must watch both the file and its parent directory or re-add the file watch on change.
4. **Signal recursion during UI synchronization**: When `m_rgbToggle` or `m_hddToggle` state is refreshed from external state changes, signals must be blocked (`blockSignals(true)`) to prevent re-triggering write commands back to the hardware.
5. **CLI timeout in GUI**: When querying `msi-gc led status` on GUI startup, the command must execute quickly with a short timeout and fail gracefully to cached settings if the CLI is unavailable.

---

### Task 1: Add Hardware Status Query to `msi-gc-superio` Crate

**Files:**
- Modify: `app/crates/superio/src/lib.rs`

**Interfaces:**
- Produces:
  ```rust
  #[derive(Debug, Clone, PartialEq, Eq)]
  pub struct SioLedStatus {
      pub engine_enabled: bool,
      pub sw_control: bool,
      pub output_enabled: bool,
      pub mode: u8,
      pub color: Rgb,
      pub hdd_led_enabled: bool,
      pub reg0: u8,
      pub reg22: u8,
  }
  impl SioLedStatus {
      pub fn is_rgb_on(&self) -> bool {
          self.engine_enabled && self.color != (0, 0, 0)
      }
  }
  impl Sio {
      pub fn read_led_status(&mut self) -> std::io::Result<SioLedStatus>;
  }
  ```

- [ ] **Step 1: Write unit tests in `app/crates/superio/src/lib.rs`**
  Add unit tests validating `SioLedStatus::is_rgb_on()` across combinations (engine enabled + non-zero color = true; engine disabled + non-zero color = false; engine enabled + zero color = false) and `hdd_led_enabled` (reg22 bit 7 clear = true, bit 7 set = false).

- [ ] **Step 2: Run tests to verify failure**
  Run: `cargo test --manifest-path app/Cargo.toml -p msi-gc-superio`
  Expected: FAIL (missing types / methods)

- [ ] **Step 3: Implement `SioLedStatus` and `read_led_status` in `app/crates/superio/src/lib.rs`**
  Implement `read_led_status` reading bank 8 reg 0x00, regs 0x02–0x04 via `read_color()`, and bank 8 reg 0x22. Parse engine bit 7 (`val & 0x80 != 0`), SW control bit 4 (`val & 0x10 == 0`), output bit 3 (`val & 0x08 != 0`), mode (`val & 0x03`), and HDD LED enabled (`reg22 & 0x80 == 0`).

- [ ] **Step 4: Run tests to verify pass**
  Run: `cargo test --manifest-path app/Cargo.toml -p msi-gc-superio`
  Expected: PASS

---

### Task 2: Implement `msi-gc led status` Subcommand in CLI

**Files:**
- Modify: `app/crates/cli/src/main.rs`

**Interfaces:**
- Consumes: `Sio::read_led_status` from `msi_gc_superio`
- Produces: CLI subcommand `msi-gc led status [--bus=superio|hid]`

- [ ] **Step 1: Write CLI parser test in `app/crates/cli/src/main.rs`**
  Add test verifying format of `led status` output string.

- [ ] **Step 2: Run tests to verify failure**
  Run: `cargo test --manifest-path app/Cargo.toml -p msi-gc`
  Expected: FAIL

- [ ] **Step 3: Implement `led status` in `app/crates/cli/src/main.rs`**
  - Under `match cmd.as_str() { "led" => match subcommand.as_deref() }`, add `Some("status")`.
  - For `bus == "superio"`: open `sio::Sio`, read `read_led_status()`. Emit:
    `bus=superio rgb_on={} mode={} rgb={:02x}{:02x}{:02x} hdd_on={} reg0=0x{:02x} reg22=0x{:02x}\n`
  - For `bus == "hid"`: check `led_state_load()` and HID device scan. Emit:
    `bus=hid rgb_on={} mode={} rgb={:02x}{:02x}{:02x} hdd_on={}\n`

- [ ] **Step 4: Run tests to verify pass**
  Run: `cargo test --manifest-path app/Cargo.toml -p msi-gc`
  Expected: PASS

- [ ] **Step 5: Verify CLI status against live machine**
  Run: `./run.sh --cli led status`
  Expected: Output matching current hardware state (e.g. `bus=superio rgb_on=true mode=0 rgb=400000 ...`)

---

### Task 3: Shared LED State and Query Helper in `app/sudohelper.h`

**Files:**
- Modify: `app/sudohelper.h`

**Interfaces:**
- Produces:
  ```cpp
  QString msigcSharedLedConfigPath();
  bool msigcLedRgbOn(bool fallback = true);
  void msigcSetLedRgbOn(bool on);
  bool msigcLedHddOn(bool fallback = true);
  void msigcSetLedHddOn(bool on);
  struct MsigcLedStatus {
      bool rgbOn{false};
      bool hddOn{false};
      QColor color{64, 0, 0};
      int mode{0};
      bool valid{false};
  };
  MsigcLedStatus msigcQueryLedStatus(const QString &bus = QStringLiteral("superio"));
  ```

- [ ] **Step 1: Implement helper functions in `app/sudohelper.h`**
  - Implement `msigcSharedLedConfigPath()` returning the path to `~/.config/msi-gc-linux/msi-gc.conf`.
  - Implement `msigcLedRgbOn()` / `msigcSetLedRgbOn()` storing `led/rgbOn` in `msigcSharedLedSettings()`.
  - Implement `msigcLedHddOn()` / `msigcSetLedHddOn()` storing `led/hddOn` in `msigcSharedLedSettings()`.
  - Implement `msigcQueryLedStatus()` executing `msi-gc led status --bus=...` via `msigcRunCli()`. If successful, parse `rgb_on`, `mode`, `rgb`, and `hdd_on`. If CLI execution fails or is offline, fall back to `msigcLedRgbOn()`, `msigcLedHddOn()`, `msigcLedLastRgb()`, and `msigcLedLastMode()`.

- [ ] **Step 2: Verify `sudohelper.h` compilation with GUI build**
  Run: `cd app/gui/build && make -j$(nproc)`
  Expected: Successful compilation without warnings.

---

### Task 4: Dynamic State Synchronization in `LedTab` (`app/gui/main.cpp`)

**Files:**
- Modify: `app/gui/main.cpp`

**Interfaces:**
- Consumes: `msigcQueryLedStatus()`, `msigcSharedLedConfigPath()`, `msigcSetLedRgbOn()`, `msigcSetLedHddOn()` from `sudohelper.h`

- [ ] **Step 1: Add state synchronization and file watcher to `LedTab`**
  - In `LedTab`, add `QFileSystemWatcher m_stateWatcher;` and a slot `syncFromExternalState()`.
  - Watch `msigcSharedLedConfigPath()` and its directory.
  - On startup and in `syncFromExternalState()`: call `msigcQueryLedStatus()`, update `updateToggleStyle(m_rgbToggle, m_rgbState, status.rgbOn)`, update `updateToggleStyle(m_hddToggle, m_hddState, status.hddOn)`, and update active swatch/mode if changed.
  - In `applyNow()`: on successful write, set `updateToggleStyle(m_rgbToggle, m_rgbState, true)` and call `msigcSetLedRgbOn(true)`.
  - In `toggleRgb(bool on)`: on success, call `msigcSetLedRgbOn(on)`.
  - In `toggleHdd(bool on)`: on success, call `msigcSetLedHddOn(on)`.

- [ ] **Step 2: Add GUI regression selftest for state synchronization**
  Add `LedTab::runStateSyncSelfTest()` checking:
  - `applyNow()` flips switch to On.
  - External state update changes switch text and checked state without emitting signals.
  - Hook into `msi-gc-gui --selftest`.

- [ ] **Step 3: Run GUI selftest offscreen**
  Run: `QT_QPA_PLATFORM=offscreen app/gui/build/msi-gc-gui --selftest`
  Expected: PASS with exit code 0.

---

### Task 5: Synchronize System Tray Widget (`app/tray/main.cpp`)

**Files:**
- Modify: `app/tray/main.cpp`

**Interfaces:**
- Consumes: `msigcSharedLedConfigPath()`, `msigcLedRgbOn()`, `msigcSetLedRgbOn()`, `msigcQueryLedStatus()`

- [ ] **Step 1: Update `app/tray/main.cpp` to use shared settings & file watcher**
  - Replace local `tray/lightsOn` with `msigcQueryLedStatus().rgbOn` (or `msigcLedRgbOn()`).
  - Add `QFileSystemWatcher` observing `msigcSharedLedConfigPath()`.
  - When the config file changes: reload `lightsOn = msigcLedRgbOn()`, `color = QColor(msigcLedLastRgb())`, update icon `tray.setIcon(makeIcon(color, lightsOn))`, update tooltip, and set action enabled states.
  - In `setLights(bool on)`: after successful write, call `msigcSetLedRgbOn(on)`.

- [ ] **Step 2: Rebuild tray widget**
  Run: `cd app/tray && make -j$(nproc)`
  Expected: Successful build.

---

### Task 6: End-to-End Verification

**Files:**
- None (verification only)

- [ ] **Step 1: Run all crate unit tests**
  Run: `cargo test --manifest-path app/Cargo.toml`
  Expected: All tests pass.

- [ ] **Step 2: Run GUI selftest**
  Run: `QT_QPA_PLATFORM=offscreen app/gui/build/msi-gc-gui --selftest`
  Expected: All selftests pass.

- [ ] **Step 3: Live hardware state verification**
  Run: `./run.sh --cli led status`
  Expected: Accurately reports current Super-IO LED status.

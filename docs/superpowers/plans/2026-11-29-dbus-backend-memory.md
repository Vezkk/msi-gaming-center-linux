# D-Bus Backend Daemon Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans; implement inline in this session.

**Goal:** Eliminate per-tick CLI forks from the long-lived Qt GUI by adding a single privileged D-Bus backend daemon shared by GUI and tray. Keep all user-visible behavior, CLI strings, and hardware WriteGate rules unchanged.

**Architecture:** Extract CLI command code into `msi-gc-backend` library. Add `msi-gcd` Rust daemon exposing `org.msi_gc.Control1` on D-Bus with polkit checks for writes. GUI/tray call the bus first and fall back to the existing CLI path. CLI remains standalone.

**Tech Stack:** Rust 1.100+, zbus 6.5.0, tokio, Qt 6.12 / C++17, QDBus, QTest.

**Spec:** conversation design approved 2026-11-29; this file is the execution record.

## Global Constraints

- CLI output strings must stay byte-identical for existing consumers.
- `WriteGate` stays authoritative; no hardware write bypass.
- Tests stub `MSI_GC_BIN`; D-Bus path must be opt-out via `MSI_GC_USE_DBUS=0`.
- Polkit daemon is absent in this environment; write authorization is tested with an injected authorizer.

## Review Focus

- No GUI or tray path spawns a process per telemetry tick when the bus is available.
- CLI fallback still works when the bus is absent or disabled.
- Write methods fail closed when polkit denies or is unavailable.
- Shared Qt settings file writes are unchanged.
- PSS/child-process counts must not regress; daemon PSS counts toward the total.

---

### Task 1: extract backend library

**Files:** add `app/crates/backend/*`; modify `app/Cargo.toml`, `app/crates/cli/*`.

- [ ] Move `args.rs`, `state.rs`, `commands/` into backend crate. Add stdout/stderr capture helpers.
- [ ] Keep CLI binary behavior and tests green.

### Task 2: daemon crate

**Files:** add `app/crates/daemon/*`; modify `app/Cargo.toml`.

- [ ] Test interface methods against injected backend and authorizer.
- [ ] Implement `org.msi_gc.Control1` with zbus 6.5.0.
- [ ] Unit tests pass on a private session bus.

### Task 3: GUI and tray D-Bus client

**Files:** `app/sudohelper.*`, `app/gui/*.pro`, `app/gui/fantab.*`, `app/gui/ledtab.*`, `app/tray/main.cpp`, `app/sudohelper.cpp`.

- [ ] Test D-Bus-first helper and fallback.
- [ ] Switch telemetry and writes to async bus calls.
- [ ] Qt suite green.

### Task 4: packaging

**Files:** systemd unit, D-Bus policy, polkit action, PKGBUILD/debian/rpm/install.sh.

- [ ] Install hooks and smoke checks.

### Task 5: verification and measurement

- [x] `cargo fmt`, `cargo clippy -D warnings`, `cargo test --workspace`, Qt `tst_gui`, launcher tests.
- [x] PSS and child-process count before/after. Fall back to allocation-only optimisations if combined PSS rises.

## Execution outcome (2026-11-29)

The D-Bus daemon was implemented in full (Tasks 1–4) and then removed: the
measurement gate failed. Idle GUI PSS was 9090/9107/9104 kB without the daemon
and 10774/10790/10800 kB plus 2802 kB for the daemon with it — a 4.5 MB
(~49 %) regression. It did eliminate CLI forks (4 → 0 per 6 s), so it trades RAM
for CPU. The approved plan requires falling back when RAM regresses.

Final code therefore implements the allocation-only approach:

- CLI JSON output streams directly to stdout via `write_json`/`emit_json`,
  removing the pretty-string-plus-format double allocation in 9 commands.
- `FanTab` creates its two `QProcess` objects on first use instead of at
  startup.
- Tests: `write_json` RED→GREEN, lazy-process RED→GREEN; full suite green.

Measured GUI PSS after the final change: 8864/8811/8853 kB (about −250 kB,
−2.8 %). The application is already lean; most remaining RSS is shared Qt
libraries and cannot be removed without changing the UI framework.

# Fan Curve Persistence Design

**Date:** 2026-11-29
**Approach:** GUI-side persistence in the shared Qt settings file, with a launch replay to hardware. No Rust CLI, Super-IO, or systemd changes.

## Intent

The selected fan curve is lost on restart. `FanCurveWidget` starts at Balanced on every launch, and the hardware returns to the BIOS curve after a reboot. The user wants both the Fans tab and the fans themselves to come back with the last chosen curve. They chose launch replay enabled by default, with a way to turn it off.

## Goals

- Save curve points whenever the curve changes: preset click, point drag, add, or delete.
- Show the saved curve when the Fans tab is built; fall back to Balanced when no valid saved curve exists.
- Reapply the saved curve to hardware when the GUI starts, through the existing privileged `fan apply` path.
- Add a Settings checkbox to disable startup replay, default on.

## Non-Goals

- No changes to the Rust CLI, Super-IO protocol, thermal safety checks, systemd restore service, or packaging.
- No change to `exit/restoreFans` or to `fan restore` semantics.
- No preset-name tracking; only the raw point list is persisted, so custom edits survive too.

## Constraints

- Qt 6, C++17, `-Wall -Wextra -Wpedantic` (`app/gui/msi-gc-gui.pro`).
- Shared settings already live at `~/.config/msi-gc-linux/msi-gc.conf`, via `msigcSharedLedSettings()`.
- The CLI accepts points with temperature 0..120, duty 0..100, at least two points, strictly ascending temperatures (`validate_curve`), and enforces thermal safety in `fan apply`.
- Startup hardware writes must go through `msigcRunSudoCli`, the same path used by the LED replay, so Polkit and cached credentials behave identically.

## Approaches considered

1. **GUI settings + launch replay (chosen).** Save points in the shared settings file, load them into the widget at construction, and replay them to hardware at GUI startup. Small change, reuses existing paths, keeps BIOS restore behavior untouched. Replay happens only while the GUI runs, not before the desktop starts.
2. **GUI settings + opt-in replay.** Same persistence, but startup replay off until the user enables a checkbox, mirroring the LED setting. Rejected: the user asked for the fans to come back at default-free state after a restart without extra setup.
3. **Boot-level profile restore.** Add a CLI save-profile command and change the systemd boot service to apply the saved curve before the GUI opens. Rejected: touches Rust CLI, service and packaging, and overlaps the existing BIOS-restore backup semantics.

## Decisions

1. **Storage helpers.** Add `msigcFanLastPoints(const QString &fallback = QString())` and `msigcSetFanLastPoints(const QString &points)` to `sudohelper.h/.cpp`, using key `fan/lastPoints` in `msigcSharedLedSettings()`. The reader validates the point string and returns the fallback when missing or malformed. The writer ignores invalid input and calls `sync()`.
2. **Save timing.** `FanTab::onCurveChanged()` writes `m_curve->toPointsString()` before starting the 200 ms debounce. Saving is independent of hardware apply success, so the user's choice survives even when authorization is denied.
3. **UI restore.** In the `FanTab` constructor, immediately after `new FanCurveWidget`, call `m_curve->fromPointsString(msigcFanLastPoints())` *before* connecting `curveChanged` to `autoApply`. The widget constructor still calls `resetToDefault()`, but the saved points override it. No hardware write originates from this path.
4. **Startup replay.** In `main.cpp`, after the LED replay block, read `start/applyFan` with default `true`; if enabled and saved points exist, run `msigcRunSudoCli({"fan", "apply", "--custom-points=" + points, "--allow-writes"})`. Points come from the validating reader, so malformed settings cannot reach the CLI. The widget restore emits no connected signal, so no duplicate apply occurs.
5. **Settings UI.** Add `QCheckBox` "Re-apply last fan curve at launch" to the Startup & exit behavior group, default checked, writing `start/applyFan`. Tooltip mentions the stored curve and the `fan apply` replay.
6. **Docs.** Add the new checkbox and the `fan/lastPoints` location to `app/docs/HARDWARE_RUNBOOK.md`.

## Files to touch

- `app/sudohelper.h`, `app/sudohelper.cpp`
- `app/gui/fantab.cpp`
- `app/gui/main.cpp`
- `app/gui/settingstab.h`, `app/gui/settingstab.cpp`
- `app/gui/tests/tst_gui.cpp`
- `app/docs/HARDWARE_RUNBOOK.md`
- this design doc

## Left to the implementer

- Exact validation loop in the storage helpers, matching `validate_curve`: two or more `temp:duty` tokens, temperature 0..120, duty 0..100, strictly ascending temperatures.
- Test setup that saves and restores the real `fan/lastPoints` and `start/applyFan` values, following the existing LED settings tests.

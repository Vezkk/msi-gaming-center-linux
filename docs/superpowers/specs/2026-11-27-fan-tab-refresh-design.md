# Fan Tab Refresh Design

**Date:** 2026-11-27
**Approach:** In-place edits to the existing Qt6 widget classes, reusing the current `msi-gc` CLI commands.

## Intent

The Fans tab still exposes a non-functional Auto Cycle control, a manual Apply button, JSON Import/Export, and a simulated thermal preview. Users should instead see real telemetry and have every curve edit reach the hardware without an extra confirmation step.

## Goals

- Remove Auto Cycle, Apply, JSON Import/Export, the Live Thermal Simulation section, and the Add/Delete Point buttons.
- Show current fan speed and current CPU temperature, refreshed in real time.
- Apply presets, point edits and drags immediately (debounced), without Apply.
- Recolour the curve from red to the app's blue accent (`#00D2FF`).
- Add a point by left-double-clicking directly on the curve line; delete via right-click context menu on the point.

## Non-Goals

- No changes to the Rust CLI, Super-IO register protocol, safety gates, or hardware contracts.
- No new dependencies, daemon, Qt Charts, or QML rewrite.
- No changes to the LED/Settings tabs.

## Constraints

- Qt 6.12, C++17, `-Wall -Wextra -Wpedantic` (see `app/gui/msi-gc-gui.pro`).
- Hardware curve is 7 points; new points must be >= 2 °C from existing ones; at least 2 points must remain.
- This machine has no hwmon fan inputs: CPU temp must come from `sensors --json`; fan RPM/duty must come from privileged `fan tach --json`.
- `msigcRunSudoCli` is the established write path; it already enforces the CLI WriteGate and thermal safety.

## Decisions

1. **Apply path:** connect `FanCurveWidget::curveChanged()` to a 200 ms single-shot debounce timer, then run `msigcRunSudoCli({"fan","apply","--custom-points=...","--allow-writes"})`. Keeps one hardware write per settled edit instead of one per mouse-move.
2. **Telemetry:** a 1500 ms `QTimer`, active only while the Fans tab is visible. `sensors --json` → prefer `coretemp` / `Package id 0`, else hottest core, else hottest reading. `fan tach --json` → prefer `fan1`, else first non-zero channel; expose RPM and duty percent. Unavailable readings show `N/A`.
3. **Graph marker:** the existing cyan crosshair/badge is fed by live CPU temperature through `setLiveTemp(int)`; `-1` hides it. This replaces the simulation slider marker.
4. **Interaction:** left-double-click within ~10 px of a curve segment adds a point; a single click does not. Clicking an existing point still starts a drag. Right-click on a point opens a menu with only Delete. "Add Point Here" is removed.
5. **Colour:** all curve reds (`#FF2A40`) become the existing accent blue (`#00D2FF`), with the fill gradient alpha retained.
6. **JSON:** remove UI buttons and `FanTab::exportJson/importJson`; remove the now-unused `FanCurveWidget::toJson/fromJson` and their test. `toPointsString()` stays for the apply command.

## Left to the implementer

- Exact widget layout and signal wiring, following `fantab.cpp` conventions.
- Tests for line double-click add, point limit, live-temp clamping, telemetry JSON parsing, and the debounce behavior.

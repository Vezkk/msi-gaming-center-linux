#!/usr/bin/env bash
# tst_run_no_cargo.sh — launcher regression test when the Rust toolchain is absent.
# Uses an isolated fake app tree and a PATH with no cargo; never touches real binaries.
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
TMP="$(mktemp -d)"
trap 'kill "${GUI_PID:-}" 2>/dev/null || true; rm -rf "$TMP"' EXIT

fail() { printf 'FAIL: %s\n' "$*" >&2; exit 1; }
pass() { printf 'PASS: %s\n' "$*"; }

make_tree() {
    rm -rf "$TMP/app" "$TMP/cargo.log"
    mkdir -p "$TMP/app/target/release" "$TMP/app/crates/core/src" \
             "$TMP/app/gui/build" "$TMP/bin"

    printf '%s\n' '#!/usr/bin/bash' 'printf "fake-cli %s\\n" "$*"' > "$TMP/app/target/release/msi-gc"
    printf '%s\n' '#!/usr/bin/bash' 'exec sleep 60' > "$TMP/app/gui/build/msi-gc-gui"
    chmod +x "$TMP/app/target/release/msi-gc" \
             "$TMP/app/gui/build/msi-gc-gui"

    printf '%s\n' 'source' > "$TMP/app/crates/core/src/lib.rs"
    printf '%s\n' '[package]' > "$TMP/app/Cargo.toml"
    printf '%s\n' '{}' > "$TMP/app/Cargo.lock"
    printf '%s\n' 'source' > "$TMP/app/gui/main.cpp"
    printf '%s\n' 'TEMPLATE = app' > "$TMP/app/gui/msi-gc-gui.pro"
    cp "$ROOT/run.sh" "$TMP/run.sh"

    for cmd in find pgrep readlink nohup tail sleep sed dirname basename mkdir chmod touch ln cp; do
        tool_src="$(command -v "$cmd" || true)"
        [ -n "$tool_src" ] && ln -sf "$tool_src" "$TMP/bin/$cmd"
    done
    touch -d '2020-01-01' "$TMP/app/crates/core/src/lib.rs" "$TMP/app/Cargo.toml" \
          "$TMP/app/Cargo.lock" "$TMP/app/gui/main.cpp" "$TMP/app/gui/msi-gc-gui.pro"
}

run_launcher() {
    TMP="$TMP" MSI_GC_LOG_DIR="$TMP/logs" HOME="$TMP/home" PATH="$TMP/bin" \
        /usr/bin/bash "$TMP/run.sh" "$@" 2>&1
}

# --- Case 1: stale CLI, no cargo -> use the existing binary via --cli ---
make_tree
touch "$TMP/app/crates/core/src/lib.rs"
out="$(run_launcher --cli fakearg)" || fail "--cli exited nonzero: $out"
case "$out" in
    *"cargo unavailable"*) : ;;
    *) fail "expected cargo-unavailable notice, got: $out" ;;
esac
case "$out" in
    *"fake-cli fakearg"*) : ;;
    *) fail "expected the existing CLI to run, got: $out" ;;
esac
case "$out" in
    *"build failed"*) fail "launcher still tried to rebuild: $out" ;;
esac
pass "stale CLI with no cargo still runs"

# --- Case 2: fresh binaries, no cargo -> GUI launches without a rebuild ---
make_tree
out="$(run_launcher --gui-only)" || fail "--gui-only exited nonzero: $out"
GUI_PID="$(printf '%s\n' "$out" | sed -n 's/.*gui: started (pid \([0-9]*\)).*/\1/p')"
[ -n "$GUI_PID" ] || fail "GUI did not start: $out"
kill "$GUI_PID" 2>/dev/null || true
wait "$GUI_PID" 2>/dev/null || true
GUI_PID=""
case "$out" in
    *"cargo"*"build failed"*) fail "launcher tried to rebuild CLI: $out" ;;
esac
pass "GUI launches from existing binaries with no cargo"

# --- Case 3: cargo present -> still used for a stale CLI ---
make_tree
printf '%s\n' '#!/usr/bin/bash' 'printf "fake-cargo %s\\n" "$*" >> "$TMP/cargo.log"' \
    > "$TMP/bin/cargo"
chmod +x "$TMP/bin/cargo"
touch "$TMP/app/crates/core/src/lib.rs"
out="$(run_launcher --cli fakearg)" || fail "--cli with cargo exited nonzero: $out"
[ -f "$TMP/cargo.log" ] || fail "cargo was not invoked when available: $out"
case "$out" in
    *"cargo unavailable"*) fail "wrongly skipped an available cargo: $out" ;;
esac
pass "available cargo still rebuilds stale CLI"

# --- Case 4: no cargo and missing CLI -> clear failure, no bogus launch ---
make_tree
rm -f "$TMP/bin/cargo"
rm "$TMP/app/target/release/msi-gc"
if out="$(run_launcher --cli fakearg 2>&1)"; then
    fail "missing CLI should fail: $out"
fi
case "$out" in
    *"cargo not found"*"missing"*) : ;;
    *) fail "expected a clear missing-binary error, got: $out" ;;
esac
pass "missing CLI with no cargo fails clearly"

# --- Case 5: default launch starts GUI only ---
make_tree
out="$(run_launcher)" || fail "default launch exited nonzero: $out"
GUI_PID="$(printf '%s\n' "$out" | sed -n 's/.*gui: started (pid \([0-9]*\)).*/\1/p')"
[ -n "$GUI_PID" ] || fail "GUI did not start: $out"
kill "$GUI_PID" 2>/dev/null || true
wait "$GUI_PID" 2>/dev/null || true
GUI_PID=""
pass "default launch starts GUI only"

# --- Case 6: removed tray flags are rejected ---
for flag in --tray-only --all; do
    make_tree
    if out="$(run_launcher "$flag" 2>&1)"; then
        fail "$flag should be rejected: $out"
    fi
    case "$out" in
        *"unknown option: $flag"*) : ;;
        *) fail "expected unknown-option error for $flag, got: $out" ;;
    esac
done
pass "removed tray flags are rejected"

# --- Case 7: --stop is accepted with no tray component ---
make_tree
out="$(run_launcher --stop)" || fail "--stop exited nonzero: $out"
pass "--stop works without a tray component"

# --- Case 8: --help shows all launcher options ---
make_tree
out="$(run_launcher --help)" || fail "--help exited nonzero: $out"
case "$out" in
    *"--verbose"*) : ;;
    *) fail "--help omitted --verbose: $out" ;;
esac
pass "--help shows all launcher options"

# --- Case 9: GUI staleness includes MainWindow sources ---
for src in mainwindow.cpp mainwindow.h; do
    make_tree
    printf '%s\n' 'source' > "$TMP/app/gui/$src"
    touch -d '2030-01-01' "$TMP/app/gui/$src"
    out="$(run_launcher --gui-only)" || out="$out"
    case "$out" in
        *"qmake (gui, first build)"*|*"make (msi-gc-gui)"*|*"qmake/qmake6 not found"*) : ;;
        *) fail "stale $src did not trigger a GUI rebuild: $out" ;;
    esac
done
pass "GUI staleness includes MainWindow sources"

# --- Case 11: GUI staleness includes all GUI sources ---
for src in fantab.cpp ledtab.cpp settingstab.cpp fancurvewidget.cpp toggleswitch.cpp; do
    make_tree
    printf '%s\n' 'source' > "$TMP/app/gui/$src"
    touch -d '2030-01-01' "$TMP/app/gui/$src"
    out="$(run_launcher --gui-only)" || out="$out"
    case "$out" in
        *"qmake (gui, first build)"*|*"make (msi-gc-gui)"*|*"qmake/qmake6 not found"*) : ;;
        *) fail "stale $src did not trigger a GUI rebuild: $out" ;;
    esac
done
pass "GUI staleness includes all GUI sources"

# --- Case 12: exclusions must not depend on ancestor directory names ---
make_tree
LANE="$TMP/build/lane"
mkdir -p "$LANE"
/usr/bin/cp -a "$TMP/app" "$LANE/app"
/usr/bin/cp "$TMP/run.sh" "$LANE/run.sh"
touch -d '2030-01-01' "$LANE/app/gui/fantab.cpp"
out="$(TMP="$LANE" MSI_GC_LOG_DIR="$LANE/logs" HOME="$LANE/home" PATH="$TMP/bin:/usr/bin:/bin" \
    /usr/bin/bash "$LANE/run.sh" --gui-only 2>&1)" || out="$out"
case "$out" in
    *"qmake (gui, first build)"*|*"make (msi-gc-gui)"*|*"qmake/qmake6 not found"*) : ;;
    *) fail "stale source under a /build/ path did not trigger a GUI rebuild: $out" ;;
esac
pass "GUI staleness works under build-named ancestor paths"

# --- Case 13: nested crate test files must not trigger a CLI rebuild ---
make_tree
mkdir -p "$TMP/app/crates/cli/tests"
printf '%s\n' 'fn test() {}' > "$TMP/app/crates/cli/tests/cli_integration.rs"
touch -d '2030-01-01' "$TMP/app/crates/cli/tests/cli_integration.rs"
printf '%s\n' '#!/usr/bin/bash' 'printf "fake-cargo %s\\n" "$*" >> "$TMP/cargo.log"' \
    > "$TMP/bin/cargo"
chmod +x "$TMP/bin/cargo"
out="$(run_launcher --gui-only)" || fail "--gui-only exited nonzero with nested test change: $out"
[ ! -f "$TMP/cargo.log" ] || fail "nested test change triggered a CLI rebuild: $out"
pass "nested crate tests do not trigger CLI rebuilds"

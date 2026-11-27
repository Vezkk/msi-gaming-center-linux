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
    mkdir -p "$TMP/app/target/release" "$TMP/app/crates/core/src" \
             "$TMP/app/gui/build" "$TMP/app/tray" "$TMP/bin"

    printf '%s\n' '#!/usr/bin/bash' 'printf "fake-cli %s\\n" "$*"' > "$TMP/app/target/release/msi-gc"
    printf '%s\n' '#!/usr/bin/bash' 'exec sleep 60' > "$TMP/app/gui/build/msi-gc-gui"
    printf '%s\n' '#!/usr/bin/bash' 'exec sleep 60' > "$TMP/app/tray/msi-gc-tray"
    chmod +x "$TMP/app/target/release/msi-gc" \
             "$TMP/app/gui/build/msi-gc-gui" "$TMP/app/tray/msi-gc-tray"

    printf '%s\n' 'source' > "$TMP/app/crates/core/src/lib.rs"
    printf '%s\n' '[package]' > "$TMP/app/Cargo.toml"
    printf '%s\n' '{}' > "$TMP/app/Cargo.lock"
    printf '%s\n' 'source' > "$TMP/app/gui/main.cpp"
    printf '%s\n' 'TEMPLATE = app' > "$TMP/app/gui/msi-gc-gui.pro"
    printf '%s\n' 'source' > "$TMP/app/tray/main.cpp"
    printf '%s\n' 'TEMPLATE = app' > "$TMP/app/tray/msi-gc-tray.pro"
    cp "$ROOT/run.sh" "$TMP/run.sh"

    for cmd in find pgrep readlink nohup tail sleep sed dirname basename mkdir chmod touch ln cp; do
        src="$(command -v "$cmd" || true)"
        [ -n "$src" ] && ln -sf "$src" "$TMP/bin/$cmd"
    done
    touch -d '2020-01-01' "$TMP/app/crates/core/src/lib.rs" "$TMP/app/Cargo.toml" \
          "$TMP/app/Cargo.lock" "$TMP/app/gui/main.cpp" "$TMP/app/gui/msi-gc-gui.pro" \
          "$TMP/app/tray/main.cpp" "$TMP/app/tray/msi-gc-tray.pro"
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

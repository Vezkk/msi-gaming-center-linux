#!/usr/bin/env bash
# tst_packaging.sh — static gates for the native package payload and recipes.
# Runs the staging script against a synthetic source tree, then checks that
# every recipe ships the runtime files and that no recipe compiles locally.
set -uo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"

failures=0
fail() { printf 'FAIL: %s\n' "$*" >&2; failures=$((failures + 1)); }

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

# --- Synthetic source tree: staging must work without real build artifacts ---
fake="$TMP/root"
out="$TMP/out"
mkdir -p "$fake/scripts" \
  "$fake/app/target/release" "$fake/app/gui/build" \
  "$fake/app/fixtures" "$fake/app/packaging/autostart" \
  "$fake/app/packaging/polkit" "$fake/app/packaging/systemd" \
  "$fake/app/udev" "$fake/app/docs"

printf '%s\n' '#!/bin/sh' 'exit 0' > "$fake/app/target/release/msi-gc"
printf '%s\n' '#!/bin/sh' 'exit 0' > "$fake/app/gui/build/msi-gc-gui"
chmod +x "$fake/app/target/release/msi-gc" "$fake/app/gui/build/msi-gc-gui"

for f in fanconfig.xml gamingprofile.xml supports.xml; do
  printf '<fixture/>\n' > "$fake/app/fixtures/$f"
done

# Reuse the real integration assets so the policy annotation is the shipped one.
for src in \
  app/packaging/msi-gc.desktop \
  app/packaging/autostart/msi-gc.desktop \
  app/udev/90-msi-gc.rules \
  app/packaging/polkit/org.msi_gc.control-hardware.policy \
  app/packaging/polkit/50-msi-gc.rules \
  app/packaging/systemd/msi-gc-restore.service \
  app/docs/HARDWARE_RUNBOOK.md \
  NOTICE
do
  if [ -f "$ROOT/$src" ]; then
    mkdir -p "$fake/$(dirname "$src")"
    cp "$ROOT/$src" "$fake/$src"
  else
    fail "missing source asset: $src"
  fi
done

stage="$ROOT/scripts/package-stage.sh"
if [ -f "$stage" ]; then
  cp "$stage" "$fake/scripts/package-stage.sh"
  if ! bash "$fake/scripts/package-stage.sh" 0.1.0 "$out"; then
    fail "staging script exited nonzero"
  fi
else
  fail "scripts/package-stage.sh is missing"
fi

# --- Staged paths (exact Interfaces layout) ---
for rel in \
  usr/bin/msi-gc \
  usr/bin/msi-gc-gui \
  usr/share/msi-gaming-center/fixtures/fanconfig.xml \
  usr/share/msi-gaming-center/fixtures/gamingprofile.xml \
  usr/share/msi-gaming-center/fixtures/supports.xml \
  usr/share/applications/msi-gc.desktop \
  etc/xdg/autostart/msi-gc.desktop \
  usr/lib/udev/rules.d/90-msi-gc.rules \
  usr/share/polkit-1/actions/org.msi_gc.control-hardware.policy \
  usr/share/polkit-1/rules.d/50-msi-gc.rules \
  usr/lib/systemd/system/msi-gc-restore.service \
  usr/lib/modules-load.d/msi-gc.conf \
  usr/share/doc/msi-gc/HARDWARE_RUNBOOK.md \
  usr/share/doc/msi-gc/NOTICE
do
  [ -f "$out/$rel" ] || fail "staging did not install $rel"
done

[ -x "$out/usr/bin/msi-gc" ] 2>/dev/null || fail "staged msi-gc is not executable"
[ -x "$out/usr/bin/msi-gc-gui" ] 2>/dev/null || fail "staged msi-gc-gui is not executable"
grep -Fxq 'nct6775' "$out/usr/lib/modules-load.d/msi-gc.conf" 2>/dev/null \
  || fail 'modules-load conf does not load nct6775'

# --- Polkit action stays bound to /usr/bin/msi-gc ---
policy="$out/usr/share/polkit-1/actions/org.msi_gc.control-hardware.policy"
grep -Fq 'org.freedesktop.policykit.exec.path">/usr/bin/msi-gc<' "$policy" 2>/dev/null \
  || fail 'polkit policy does not annotate /usr/bin/msi-gc'

# --- Every recipe ships fixtures, autostart, polkit, udev and systemd ---
for recipe in \
  app/packaging/PKGBUILD \
  app/packaging/rpm/msi-gc.spec \
  app/packaging/debian/msi-gc.install
do
  [ -f "$ROOT/$recipe" ] || { fail "missing recipe: $recipe"; continue; }
  for needle in fixtures autostart polkit udev systemd; do
    grep -qi "$needle" "$ROOT/$recipe" \
      || fail "$recipe does not reference $needle"
  done
done

# --- Debian source metadata ---
[ -f "$ROOT/app/packaging/debian/changelog" ] || fail 'missing debian/changelog'
[ -f "$ROOT/app/packaging/debian/source/format" ] || fail 'missing debian/source/format'
if [ -f "$ROOT/app/packaging/debian/changelog" ]; then
  grep -q 'msi-gc (0.1.0-1)' "$ROOT/app/packaging/debian/changelog" \
    || fail 'debian/changelog first entry is not 0.1.0-1'
fi
if [ -f "$ROOT/app/packaging/debian/source/format" ]; then
  grep -Fxq '3.0 (native)' "$ROOT/app/packaging/debian/source/format" \
    || fail 'debian/source/format is not 3.0 (native)'
fi

# --- No recipe may compile on the user machine ---
for recipe in app/packaging/PKGBUILD app/packaging/rpm/msi-gc.spec; do
  if grep -q 'cargo build' "$ROOT/$recipe"; then
    fail "$recipe still runs cargo build"
  fi
done

if [ "$failures" -ne 0 ]; then
  printf '%d packaging check(s) failed\n' "$failures" >&2
  exit 1
fi
printf 'packaging checks passed\n'

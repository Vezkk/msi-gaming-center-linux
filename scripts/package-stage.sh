#!/usr/bin/env bash
# scripts/package-stage.sh — stage one binary payload tree for native packages.
# Usage: scripts/package-stage.sh <version> <out-dir>
# Stages a filesystem tree only; the release workflow builds the tarball.
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
APP="$ROOT/app"

die() { printf 'ERROR: %s\n' "$*" >&2; exit 1; }

[ "$#" -eq 2 ] || die "usage: $0 <version> <out-dir>"

VERSION="$1"
OUT="$2"

[ -n "$VERSION" ] || die "version must be non-empty"
case "$VERSION" in
  [0-9]*.[0-9]*.[0-9]*) : ;;
  *) die "version must be X.Y.Z (got: $VERSION)" ;;
esac
[ -n "$OUT" ] || die "out-dir must be non-empty"

# Verify every source input before writing anything.
require() { [ -f "$1" ] || die "missing required input: $1"; }
require "$APP/target/release/msi-gc"
require "$APP/gui/build/msi-gc-gui"
require "$APP/packaging/msi-gc.desktop"
require "$APP/packaging/autostart/msi-gc.desktop"
require "$APP/udev/90-msi-gc.rules"
require "$APP/packaging/polkit/org.msi_gc.control-hardware.policy"
require "$APP/packaging/polkit/50-msi-gc.rules"
require "$APP/packaging/systemd/msi-gc-restore.service"
require "$APP/packaging/modules-load.d/msi-gc.conf"
require "$APP/docs/HARDWARE_RUNBOOK.md"
require "$ROOT/NOTICE"

[ -d "$APP/fixtures" ] || die "missing fixtures directory: $APP/fixtures"
fixture_count=0
for f in "$APP"/fixtures/*.xml; do
  [ -e "$f" ] || continue
  fixture_count=$((fixture_count + 1))
done
[ "$fixture_count" -gt 0 ] || die "no XML fixtures found in $APP/fixtures"

mkdir -p \
  "$OUT/usr/bin" \
  "$OUT/usr/share/msi-gaming-center/fixtures" \
  "$OUT/usr/share/applications" \
  "$OUT/etc/xdg/autostart" \
  "$OUT/usr/lib/udev/rules.d" \
  "$OUT/usr/share/polkit-1/actions" \
  "$OUT/usr/share/polkit-1/rules.d" \
  "$OUT/usr/lib/systemd/system" \
  "$OUT/usr/lib/modules-load.d" \
  "$OUT/usr/share/doc/msi-gc"

install -m 0755 "$APP/target/release/msi-gc" "$OUT/usr/bin/msi-gc"
install -m 0755 "$APP/gui/build/msi-gc-gui" "$OUT/usr/bin/msi-gc-gui"

for f in "$APP"/fixtures/*.xml; do
  [ -e "$f" ] || continue
  install -m 0644 "$f" "$OUT/usr/share/msi-gaming-center/fixtures/${f##*/}"
done

install -m 0644 "$APP/packaging/msi-gc.desktop" \
  "$OUT/usr/share/applications/msi-gc.desktop"
install -m 0644 "$APP/packaging/autostart/msi-gc.desktop" \
  "$OUT/etc/xdg/autostart/msi-gc.desktop"
install -m 0644 "$APP/udev/90-msi-gc.rules" \
  "$OUT/usr/lib/udev/rules.d/90-msi-gc.rules"
install -m 0644 "$APP/packaging/polkit/org.msi_gc.control-hardware.policy" \
  "$OUT/usr/share/polkit-1/actions/org.msi_gc.control-hardware.policy"
install -m 0644 "$APP/packaging/polkit/50-msi-gc.rules" \
  "$OUT/usr/share/polkit-1/rules.d/50-msi-gc.rules"
install -m 0644 "$APP/packaging/systemd/msi-gc-restore.service" \
  "$OUT/usr/lib/systemd/system/msi-gc-restore.service"
install -m 0644 "$APP/docs/HARDWARE_RUNBOOK.md" \
  "$OUT/usr/share/doc/msi-gc/HARDWARE_RUNBOOK.md"
install -m 0644 "$ROOT/NOTICE" \
  "$OUT/usr/share/doc/msi-gc/NOTICE"

install -m 0644 "$APP/packaging/modules-load.d/msi-gc.conf" \
  "$OUT/usr/lib/modules-load.d/msi-gc.conf"

printf 'Staged msi-gc %s payload in %s\n' "$VERSION" "$OUT"

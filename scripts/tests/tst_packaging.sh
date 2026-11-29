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
  app/packaging/modules-load.d/msi-gc.conf \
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
  stripped="$TMP/recipe-stripped"
  grep -v '^[[:space:]]*#' "$ROOT/$recipe" > "$stripped"
  for needle in fixtures autostart polkit udev systemd; do
    grep -qi "$needle" "$stripped" \
      || fail "$recipe does not reference $needle outside comments"
  done
done

# --- RPM recipe must install and package every staged payload file ---
spec="$ROOT/app/packaging/rpm/msi-gc.spec"
if [ ! -f "$spec" ]; then
  fail "missing recipe: $spec"
else
  normalized="$TMP/rpm-normalized.spec"
  install_block="$TMP/rpm-install-block"
  files_block="$TMP/rpm-files-block"
  payload="$TMP/rpm-payload"

  # Expand the RPM macros this recipe uses to their Fedora x86_64 paths.
  sed -e 's|%{buildroot}||g' \
      -e 's|%{_bindir}|usr/bin|g' \
      -e 's|%{_datadir}|usr/share|g' \
      -e 's|%{_sysconfdir}|etc|g' \
      -e 's|%{_prefix}|usr|g' \
      "$spec" > "$normalized"

  rpm_section() {
    awk -v want="$1" '
      /^%(install|files|pre|post|preun|postun|changelog|description|prep|build|clean)([[:space:]]|$)/ {
        grab = ($0 ~ "^%" want "([[:space:]]|$)")
        next
      }
      grab && $0 !~ /^[[:space:]]*(#|$)/ { print }
    ' "$normalized"
  }
  rpm_section install > "$install_block"
  rpm_section files > "$files_block"

  (cd "$out" && find . -type f -printf '%P\n') | sort > "$payload"

  # Every staged file must be copied by %install, by name or by the fixture
  # directory glob. Comments cannot satisfy these checks.
  while IFS= read -r rel; do
    if grep -Fq "$rel " "$install_block"; then
      continue
    fi
    case "$rel" in
      usr/share/msi-gaming-center/fixtures/*.xml)
        grep -Fq 'usr/share/msi-gaming-center/fixtures/*.xml' "$install_block" \
          && continue
        ;;
    esac
    fail "rpm %install does not install $rel"
  done < "$payload"

  # Every staged file must be listed in %files, directly or via a listed
  # parent directory (fixtures and docs use directory entries).
  while IFS= read -r rel; do
    path="$rel"
    covered=0
    while :; do
      if grep -Fqx "$path" "$files_block" || grep -Fqx "$path/" "$files_block"; then
        covered=1
        break
      fi
      case "$path" in
        */*) path="${path%/*}" ;;
        *) break ;;
      esac
    done
    [ "$covered" -eq 1 ] || fail "rpm %files does not cover $rel"
  done < "$payload"
fi

# --- Debian source metadata ---
[ -f "$ROOT/app/packaging/debian/changelog" ] || fail 'missing debian/changelog'
[ -f "$ROOT/app/packaging/debian/source/format" ] || fail 'missing debian/source/format'
if [ -f "$ROOT/app/packaging/debian/changelog" ]; then
  first_entry="$(head -n 1 "$ROOT/app/packaging/debian/changelog")"
  printf '%s\n' "$first_entry" | grep -Fq 'msi-gc (0.1.0)' \
    || fail 'debian/changelog first entry is not 0.1.0'
  if grep -Eq '^msi-gc \([^)]*-' "$ROOT/app/packaging/debian/changelog"; then
    fail 'native debian/changelog version contains a Debian revision'
  fi
fi
if [ -f "$ROOT/app/packaging/debian/source/format" ]; then
  grep -Fxq '3.0 (native)' "$ROOT/app/packaging/debian/source/format" \
    || fail 'debian/source/format is not 3.0 (native)'
fi

# --- No recipe may compile on the user machine ---
for recipe in \
  app/packaging/PKGBUILD \
  app/packaging/rpm/msi-gc.spec \
  app/packaging/debian/rules
do
  [ -f "$ROOT/$recipe" ] || { fail "missing recipe: $recipe"; continue; }
  if grep -q 'cargo build' "$ROOT/$recipe"; then
    fail "$recipe still runs cargo build"
  fi
done

# --- Debian recipe is binary-only: prebuilt payload, no local toolchain ---
control="$ROOT/app/packaging/debian/control"
grep -Eq '^Build-Depends:[[:space:]]*debhelper-compat \(= 13\)[[:space:]]*$' "$control" \
  || fail 'debian/control Build-Depends is not debhelper-compat (= 13) only'
grep -Fxq 'Depends: ${shlibs:Depends}, ${misc:Depends}, pkexec, polkitd, udev' "$control" \
  || fail 'debian/control runtime Depends mismatch'

rules="$ROOT/app/packaging/debian/rules"
for step in build test clean install; do
  grep -Eq "^override_dh_auto_${step}:" "$rules" \
    || fail "debian/rules does not override dh_auto_${step}"
done
grep -Eq '^[[:space:]]*dh_install[[:space:]]*$' "$rules" \
  || fail 'debian/rules does not call dh_install'
if grep -Eq '(^|[[:space:]])(cargo|rustc|qmake6?|make)([[:space:]]|$)' "$rules"; then
  fail 'debian/rules still invokes a compiler or build tool'
fi

# --- Debian install sources stay repo-relative; CI stages the binaries ---
install_file="$ROOT/app/packaging/debian/msi-gc.install"
if grep -Eq '^[[:space:]]*/' "$install_file"; then
  fail 'debian/msi-gc.install contains an absolute source path'
fi
grep -Fq 'app/target/release/msi-gc usr/bin' "$install_file" \
  || fail 'debian/msi-gc.install does not install the staged CLI'
grep -Fq 'app/gui/build/msi-gc-gui usr/bin' "$install_file" \
  || fail 'debian/msi-gc.install does not install the staged GUI'

# Every declared source must exist; a missing source breaks dpkg-buildpackage.
while IFS= read -r source; do
  [ -e "$fake/$source" ] \
    || fail "debian/msi-gc.install source is missing: $source"
done < <(awk 'NF && $1 !~ /^#/ { print $1 }' "$install_file")

if [ "$failures" -ne 0 ]; then
  printf '%d packaging check(s) failed\n' "$failures" >&2
  exit 1
fi
printf 'packaging checks passed\n'

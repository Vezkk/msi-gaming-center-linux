#!/usr/bin/env bash
# tst_public_scrub.sh — public-release hygiene gate.
# Fails when personal paths, stale identity, or stripped RE artifacts return.
set -uo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)"
cd "$ROOT"

failures=0
fail() { printf 'FAIL: %s\n' "$*" >&2; failures=$((failures + 1)); }

# Stripped reverse-engineering dumps and stale WINE launcher must not exist.
for path in \
  mcp_deep_results.json mcp_re_results.json \
  msiled_caller.json msiled_disasm.json msiled_enum.json \
  msiled_hid.json msiled_results.json msiled_template.json \
  re-tools/ledbar_il.txt re-tools/mesioctrl_il.txt \
  'Gaming Center.desktop'
do
  [ ! -e "$path" ] || fail "stripped artifact present: $path"
done

# Public docs must not cite the removed raw evidence.
if git grep -I -n -E 'mcp_(deep|re)_results\.json|msiled_[a-z_]+\.json|_il\.txt' -- ARCHITECTURE.md RE_STATUS.md >/dev/null 2>&1; then
  fail 'docs still cite removed raw evidence'
fi

# No personal paths, maintainer identity, or old repo URL in tracked files.
# Pattern is assembled from parts so the gate does not match its own source.
owner='kaan'
if git grep -I -n -E "/home/${owner}|github\.com/${owner}|${owner}@localhost|:-${owner}|file:///home/${owner}" -- . >/dev/null 2>&1; then
  fail 'personal path or stale identity still tracked'
fi

# Required public files.
for path in LICENSE README.md; do
  [ -f "$path" ] || fail "missing public file: $path"
done
if [ -f LICENSE ] && ! grep -q 'MIT License' LICENSE; then
  fail 'LICENSE is not MIT'
fi

# Packaging must point at the real origin.
if ! git grep -I -q 'github\.com/Vezkk/msi-gaming-center-linux' -- app/packaging >/dev/null 2>&1; then
  fail 'packaging URL does not match origin'
fi

# Stale packaging references.
if git grep -I -n 'sudoers\.msi-gc' -- app/dist/DISTRIBUTE.md >/dev/null 2>&1; then
  fail 'DISTRIBUTE.md still references sudoers.msi-gc'
fi
if git grep -I -n 'app/gui/msi-gc\.png' -- app/dist/install.sh >/dev/null 2>&1; then
  fail 'install.sh still references missing icon'
fi

# Review follow-ups: fan persistence, boot restore condition, polkit path, provenance.
if grep -Fq 'restores firmware control immediately' README.md app/docs/HARDWARE_RUNBOOK.md; then
  fail 'docs still describe fan apply as a transient PWM snapshot'
fi
if grep -Fq 'Sustained control needs re-runs' app/docs/HARDWARE_RUNBOOK.md; then
  fail 'runbook still claims sustained control needs a daemon'
fi
if ! grep -q 'ConditionPathExists=/root/.cache/msi-gc/smartfan-slot1.bak' app/packaging/systemd/msi-gc-restore.service; then
  fail 'restore service condition does not match the backup filename'
fi
if grep -Fq '/etc/polkit-1/rules.d/50-msi-gc.rules' app/dist/DISTRIBUTE.md; then
  fail 'DISTRIBUTE.md documents the wrong package polkit rules path'
fi
if sed -n '1,9p' NOTICE | grep -Fq 'Mystic Light'; then
  fail 'NOTICE claims an unsupported reverse-engineering source'
fi
if grep -Fq 'smartfan-ci' ARCHITECTURE.md app/gui/settingstab.cpp; then
  fail 'stale fan backup filename still referenced'
fi

# The gate must run in the local quality suite and in CI.
if ! grep -q 'tst_public_scrub.sh' scripts/test-all.sh; then
  fail 'scrub gate not wired into test-all.sh'
fi
if ! grep -q 'tst_public_scrub.sh' .github/workflows/ci.yml; then
  fail 'scrub gate not wired into CI'
fi

if [ "$failures" -ne 0 ]; then
  printf '%d public-scrub check(s) failed\n' "$failures" >&2
  exit 1
fi
printf 'public-scrub checks passed\n'

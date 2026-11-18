#!/usr/bin/env bash
# scripts/dev-askpass.sh — SUDO_ASKPASS provider for MSI Gaming Center Linux.
#
# Called by `sudo -A`. Retrieves the cached developer credential without prompting,
# or prompts once and caches if initial setup has not been run.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
DEV_AUTH="$SCRIPT_DIR/dev-auth.sh"

if [ ! -x "$DEV_AUTH" ]; then
    echo "dev-askpass: missing $DEV_AUTH" >&2
    exit 1
fi

# Try to get existing cached password
if PASS="$("$DEV_AUTH" --get 2>/dev/null)"; then
    if [ -n "$PASS" ]; then
        printf '%s\n' "$PASS"
        exit 0
    fi
fi

# Not cached: trigger setup to prompt once and persist
if "$DEV_AUTH" --setup >&2; then
    PASS="$("$DEV_AUTH" --get 2>/dev/null)"
    if [ -n "$PASS" ]; then
        printf '%s\n' "$PASS"
        exit 0
    fi
fi

exit 1

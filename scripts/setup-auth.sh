#!/usr/bin/env bash
# scripts/setup-auth.sh — One-time authorization setup for MSI Gaming Center Linux
#
# Configures Polkit actions and rules to enable promptless hardware control
# for active desktop users, eliminating recurring sudo password prompts.
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"

# If --dev or --local or default non-root in git repo, invoke dev-auth.sh
if [ "${1:-}" = "--dev" ] || [ "${1:-}" = "--local" ] || { [ $# -eq 0 ] && [ "$(id -u)" -ne 0 ]; }; then
    echo "=========================================================="
    echo "  MSI Gaming Center Linux — Local Development Setup"
    echo "=========================================================="
    echo "Configuring secure local credential caching (no system files mutated)."
    echo "To perform full system-wide Polkit installation instead, run:"
    echo "  sudo ./scripts/setup-auth.sh --system"
    echo "=========================================================="
    exec "$ROOT/scripts/dev-auth.sh" --setup
fi

if [ "${1:-}" = "--system" ]; then
    shift
fi

# Self-elevate the entire script once if not running as root
if [ "$(id -u)" -ne 0 ]; then
    if command -v sudo >/dev/null 2>&1; then
        exec sudo "$0" --system "$@"
    elif command -v pkexec >/dev/null 2>&1; then
        exec pkexec "$0" --system "$@"
    else
        echo "Error: Root privileges required. Neither sudo nor pkexec found." >&2
        exit 1
    fi
fi
POLKIT_POLICY="$ROOT/app/packaging/polkit/org.msi_gc.control-hardware.policy"
POLKIT_RULES="$ROOT/app/packaging/polkit/50-msi-gc.rules"

echo "=========================================================="
echo "  MSI Gaming Center Linux — Authorization Setup"
echo "=========================================================="

echo "==> Step 1: Installing Polkit action policy..."
install -Dm 0644 "$POLKIT_POLICY" /usr/share/polkit-1/actions/org.msi_gc.control-hardware.policy

echo "==> Step 2: Installing Polkit desktop authorization rule..."
install -Dm 0644 "$POLKIT_RULES" /etc/polkit-1/rules.d/50-msi-gc.rules

# If dev binary exists and /usr/bin/msi-gc does not exist, install binary
if [ ! -f /usr/bin/msi-gc ]; then
    DEV_BIN="$ROOT/app/target/release/msi-gc"
    if [ ! -f "$DEV_BIN" ]; then
        DEV_BIN="$ROOT/app/target/debug/msi-gc"
    fi
    if [ -f "$DEV_BIN" ]; then
        echo "==> Step 3: Installing backend binary to /usr/bin/msi-gc..."
        install -Dm 0755 "$DEV_BIN" /usr/bin/msi-gc
    fi
fi

# Clean up legacy untracked sudoers drop-ins
if [ -f /etc/sudoers.d/msi-gc ] || [ -f /etc/sudoers.d/10-msi-gc-user ]; then
    echo "==> Step 4: Cleaning up legacy sudoers files..."
    rm -f /etc/sudoers.d/msi-gc /etc/sudoers.d/10-msi-gc-user 2>/dev/null || true
fi

# Kernel driver & udev
echo "==> Step 5: Reloading hardware drivers and udev..."
modprobe nct6775 2>/dev/null || true
if command -v udevadm >/dev/null 2>&1; then
    udevadm control --reload-rules 2>/dev/null || true
    udevadm trigger 2>/dev/null || true
fi

# Systemd service if present
if [ -f "$ROOT/app/packaging/systemd/msi-gc-restore.service" ] && [ -d /usr/lib/systemd/system ]; then
    echo "==> Step 6: Installing hardware profile restoration service..."
    install -Dm 0644 "$ROOT/app/packaging/systemd/msi-gc-restore.service" /usr/lib/systemd/system/msi-gc-restore.service
    if command -v systemctl >/dev/null 2>&1; then
        systemctl daemon-reload 2>/dev/null || true
    fi
fi

echo "=========================================================="
echo "  Setup complete! Polkit authorization is active."
echo "  Active desktop users in wheel/sudo can now control"
echo "  hardware without recurring password prompts."
echo "=========================================================="

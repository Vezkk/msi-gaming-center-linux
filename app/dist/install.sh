#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# msi-gc-gui install script — MSI Gaming Center Linux port
#
# Usage:
#   sudo ./install.sh                 # install to /opt/msi-gc
#   sudo ./install.sh /usr/local      # custom prefix
#
# What it does:
#   1. Copies the msi-gc CLI and msi-gc-gui Qt binaries to <prefix>/bin
#   2. Installs wrapper scripts in /usr/local/bin (sets MSI_GC_BIN for the GUI)
#   3. Installs the NOPASSWD sudoers rule so the GUI can elevate per-command
#   4. Installs the udev rule for HID LED-bar boards (not the B908 Super-IO)
#   5. Installs the .desktop file so the app appears in your menu
#   6. Installs an XDG autostart entry so the panel starts hidden at login
#
# Safety: the GUI itself never runs as root. Only individual write commands
# are elevated via `sudo -n`, guarded by the backend WriteGate (root +
# MSI model match).

set -euo pipefail

PREFIX="${1:-/opt/msi-gc}"
DIST_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(cd "$DIST_DIR/.." && pwd)"

CLI_BIN="$PROJECT_ROOT/target/release/msi-gc"
GUI_BIN="$PROJECT_ROOT/gui/build/msi-gc-gui"
UDEV_RULE="$PROJECT_ROOT/udev/90-msi-gc.rules"
DESKTOP_FILE="$DIST_DIR/msi-gc.desktop"
AUTOSTART_FILE="$PROJECT_ROOT/packaging/autostart/msi-gc.desktop"

SUDOERS_DIR="/etc/sudoers.d"
UDEV_DIR="/etc/udev/rules.d"
DESKTOP_DIR="/usr/share/applications"
AUTOSTART_DIR="/etc/xdg/autostart"
WRAPPER_DIR="/usr/local/bin"

echo "== msi-gc-gui installer =="
echo "prefix:     $PREFIX"
echo "cli bin:    $CLI_BIN"
echo "gui bin:    $GUI_BIN"

# ---- sanity checks ----
for b in "$CLI_BIN" "$GUI_BIN"; do
  if [[ ! -x "$b" ]]; then
    echo "ERROR: missing or not executable: $b" >&2
    echo "  Build first: cd $PROJECT_ROOT/app && cargo build --release && (cd gui && qmake6 && make)" >&2
    exit 1
  fi
done

if [[ "$EUID" -ne 0 ]]; then
  echo "ERROR: this script must run as root (sudo)." >&2
  exit 1
fi

# ---- 1. install binaries ----
echo "-> installing binaries to $PREFIX/bin"
install -d -m 0755 "$PREFIX/bin"
install -m 0755 "$CLI_BIN"  "$PREFIX/bin/msi-gc"
install -m 0755 "$GUI_BIN"  "$PREFIX/bin/msi-gc-gui"

# ---- 2. wrapper scripts (GUI sets MSI_GC_BIN) ----
echo "-> installing wrappers to $WRAPPER_DIR"
install -d -m 0755 "$WRAPPER_DIR"

cat > "$WRAPPER_DIR/msi-gc-gui" <<EOF
#!/usr/bin/env bash
# Wrapper: launch the MSI Gaming Center GUI with the CLI backend path set.
export MSI_GC_BIN="$PREFIX/bin/msi-gc"
exec "$PREFIX/bin/msi-gc-gui" "\$@"
EOF
chmod 0755 "$WRAPPER_DIR/msi-gc-gui"

# CLI convenience symlink (writes need sudo, reads are fine as user)
ln -sf "$PREFIX/bin/msi-gc" "$WRAPPER_DIR/msi-gc"

# ---- 3. sudoers rule (GUI elevates per-command via sudo -n) ----
echo "-> installing sudoers rule to $SUDOERS_DIR/msi-gc"
install -d -m 0750 "$SUDOERS_DIR"

# Find the real user who invoked sudo (not root itself)
REAL_USER="${SUDO_USER:-$(logname 2>/dev/null || true)}"
if [ -z "$REAL_USER" ]; then
    echo "ERROR: cannot determine invoking user; run via sudo from a user session." >&2
    exit 1
fi

cat > "$SUDOERS_DIR/msi-gc" <<EOF
# MSI Gaming Center Linux — allow the GUI to elevate write commands only.
# The GUI itself never runs as root. `sudo -n` is non-interactive: without
# this rule, every LED/fan/HDD button would fail silently.
$REAL_USER ALL=(ALL) NOPASSWD: $PREFIX/bin/msi-gc
EOF
chmod 0440 "$SUDOERS_DIR/msi-gc"

# Validate with visudo if available
if command -v visudo >/dev/null 2>&1; then
  if ! visudo -cf "$SUDOERS_DIR/msi-gc" >/dev/null 2>&1; then
    echo "ERROR: sudoers rule failed visudo validation; removing." >&2
    rm -f "$SUDOERS_DIR/msi-gc"
    exit 1
  fi
  echo "   (visudo validation passed)"
fi

echo "   NOTE: user '$REAL_USER' can now run 'sudo -n msi-gc' without a password."

# ---- 4. udev rules for HID LED-bar boards ----
if [[ -f "$UDEV_RULE" ]]; then
  echo "-> installing udev rule to $UDEV_DIR"
  install -m 0644 "$UDEV_RULE" "$UDEV_DIR/90-msi-gc.rules"
  if command -v udevadm >/dev/null 2>&1; then
    udevadm control --reload-rules 2>/dev/null || true
    udevadm trigger 2>/dev/null || true
  fi
  echo "   (replug HID LED controllers to apply)"
else
  echo "-> skipping udev rule (not found at $UDEV_RULE)"
fi

# ---- 5. desktop file ----
if [[ -f "$DESKTOP_FILE" ]]; then
  echo "-> installing .desktop to $DESKTOP_DIR"
  install -d -m 0755 "$DESKTOP_DIR"
  sed "s|%%PREFIX%%|$PREFIX|g" "$DESKTOP_FILE" > "$DESKTOP_DIR/msi-gc.desktop"
  chmod 0644 "$DESKTOP_DIR/msi-gc.desktop"
  if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$DESKTOP_DIR" 2>/dev/null || true
  fi
else
  echo "-> skipping .desktop (not found at $DESKTOP_FILE)"
fi

# ---- 6. login autostart entry ----
if [[ -f "$AUTOSTART_FILE" ]]; then
  echo "-> installing login autostart entry to $AUTOSTART_DIR"
  install -d -m 0755 "$AUTOSTART_DIR"
  sed "s|/usr/bin/msi-gc-gui|$WRAPPER_DIR/msi-gc-gui|g" "$AUTOSTART_FILE" > "$AUTOSTART_DIR/msi-gc.desktop"
  chmod 0644 "$AUTOSTART_DIR/msi-gc.desktop"
else
  echo "-> skipping autostart entry (not found at $AUTOSTART_FILE)"
fi

echo ""
echo "== Install complete =="
echo "Launch:  msi-gc-gui   (from your menu or terminal)"
echo "CLI:     msi-gc       (reads: no sudo; writes: sudo msi-gc ...)"
echo "Uninstall: sudo rm -rf $PREFIX/bin/msi-gc $PREFIX/bin/msi-gc-gui"
echo "           sudo rm -f $WRAPPER_DIR/msi-gc-gui $WRAPPER_DIR/msi-gc"
echo "           sudo rm -f $SUDOERS_DIR/msi-gc $UDEV_DIR/90-msi-gc.rules"
echo "           sudo rm -f $DESKTOP_DIR/msi-gc.desktop $AUTOSTART_DIR/msi-gc.desktop"

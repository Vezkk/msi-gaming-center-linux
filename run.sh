#!/usr/bin/env bash
# run.sh — one-stop launcher for MSI Gaming Center Linux (dev machine).
#
# Builds whatever is missing or stale (CLI and GUI panel), then starts the
# GUI for your desktop session. The tray is opt-in via --tray-only or --all.
# Safe to re-run: running instances of its own binaries are replaced. It never
# signals any other process.
#
#   ./run.sh                  launch GUI only (rebuild first when stale)
#   ./run.sh --build          force a rebuild, then launch
#   ./run.sh --gui-only       launch only the GUI panel
#   ./run.sh --tray-only      launch only the tray (manual opt-in)
#   ./run.sh --all            launch GUI + tray (manual opt-in)
#   ./run.sh --stop           stop the GUI + tray
#   ./run.sh --status         show what is running and where the logs are
#   ./run.sh --cli <args...>  run the backend CLI, e.g. ./run.sh --cli led list
#   ./run.sh --auth-setup     cache sudo credentials securely for local dev
#   ./run.sh --auth-status    check cached dev credentials status
#   ./run.sh --auth-clear     clear cached dev credentials from keyring & vault
#   ./run.sh --verbose        show full build output instead of capturing it
#
# Hardware writes stay root-gated (--allow-writes + root + MSI model match).
# In local development, privileged operations use cached keyring credentials
# (via scripts/dev-auth.sh and SUDO_ASKPASS), eliminating recurring password prompts
# and bypassing redundant installation steps into /usr/bin/msi-gc.
#
# Component logs: ~/.cache/msi-gc/launch-gui.log and launch-tray.log
set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
APP="$ROOT/app"
CLI_BIN="$APP/target/release/msi-gc"
GUI_BIN="$APP/gui/build/msi-gc-gui"
TRAY_BIN="$APP/tray/msi-gc-tray"
LOG_DIR="${MSI_GC_LOG_DIR:-$HOME/.cache/msi-gc}"
QMAKE="$(command -v qmake6 || command -v qmake || true)"
DEV_AUTH="$ROOT/scripts/dev-auth.sh"
DEV_ASKPASS="$ROOT/scripts/dev-askpass.sh"
CARGO="$(command -v cargo || true)"
export MSI_GC_BIN="${MSI_GC_BIN:-$CLI_BIN}"
export SUDO_ASKPASS="${SUDO_ASKPASS:-$DEV_ASKPASS}"

msg() { printf '%s\n' "$*"; }
die() { printf 'run.sh: %s\n' "$*" >&2; exit 1; }

[ -d "$APP" ] || die "no app/ next to run.sh ($ROOT)"

# 0 (stale) when the binary is missing or any listed source is newer than it.
# Roots are exact files/dirs, so build artifacts are never compared back.
is_stale() {
	local bin="$1"
	shift
	[ -x "$bin" ] || return 0
	local -a roots=() excludes=()
	local root
	for root in "$@"; do
		roots+=("$root")
		# Anchor exclusions to the supplied root; plain '*/build/*' would also
		# match a checkout living under a directory named build or tests.
		excludes+=( -path "$root/build" -o -path "$root/build/*" -o \
		            -path "$root/tests" -o -path "$root/tests/*" -o \
		            -path "$root/*/tests" -o -path "$root/*/tests/*" -o )
	done
	local hit
	hit="$(find "${roots[@]}" \( "${excludes[@]}" -false \) -prune -o \
		-type f \( -name '*.cpp' -o -name '*.h' -o -name '*.pro' \
		-o -name '*.rs' -o -name 'Cargo.toml' \) \
		-newer "$bin" -print -quit 2>/dev/null || true)"
	[ -n "$hit" ]
}

# Run a build quietly: capture all output, show it only on failure. With
# --verbose the output streams as usual. (Staying quiet by default also keeps
# stdout short enough that piping run.sh into head/grep is safe.)
build_quietly() { # $1 = component name, $2 = working dir, rest = the command
	local name="$1" dir="$2"
	shift 2
	if [ "$VERBOSE" = 1 ]; then
		(cd "$dir" && "$@") || die "$name build failed (see output above)"
	else
		local out
		if ! out="$(cd "$dir" && "$@" 2>&1)"; then
			printf '%s\n' "$out" >&2
			die "$name build failed (rerun with --verbose to see it live)"
		fi
	fi
}

build_cli() {
	if [ -z "$CARGO" ]; then
		[ -x "$CLI_BIN" ] || die "cargo not found and $CLI_BIN is missing — install Rust or supply a prebuilt CLI"
		msg "==> cargo unavailable; using existing CLI binary (rebuild skipped)"
		return 0
	fi
	msg "==> cargo build --release (msi-gc)"
	build_quietly msi-gc "$APP" "$CARGO" build --release
}

build_gui() {
	[ -n "$QMAKE" ] || die "qmake/qmake6 not found — install qt6-base (qt6-base-devel) for the first GUI build"
	if [ ! -f "$APP/gui/build/Makefile" ]; then
		msg "==> qmake (gui, first build)"
		mkdir -p "$APP/gui/build"
		build_quietly gui-qmake "$APP/gui/build" "$QMAKE" ../msi-gc-gui.pro
	fi
	msg "==> make (msi-gc-gui)"
	build_quietly gui "$APP/gui/build" make -j "$(nproc)"
}

build_tray() {
	[ -n "$QMAKE" ] || die "qmake/qmake6 not found — install qt6-base"
	if [ ! -f "$APP/tray/Makefile" ]; then
		msg "==> qmake (tray, first build)"
		build_quietly tray-qmake "$APP/tray" "$QMAKE" msi-gc-tray.pro
	fi
	msg "==> make (msi-gc-tray)"
	build_quietly tray "$APP/tray" make -j "$(nproc)"
}

# PIDs whose executable path is exactly $1 (read from /proc, nothing else).
pids_of() {
	local pid exe
	for pid in $(pgrep -x "$(basename -- "$1")" || true); do
		exe="$(readlink -f "/proc/$pid/exe" 2>/dev/null || true)"
		if [ "$exe" = "$1" ]; then
			printf '%s\n' "$pid"
		fi
	done
	return 0
}

# Stop only run.sh's own instances of a binary; TERM, then KILL after ~1s.
stop_it() {
	local bin="$1" label="$2" pids pid
	pids="$(pids_of "$bin")"
	[ -n "$pids" ] || { msg "$label: not running"; return 0; }
	for pid in $pids; do
		kill "$pid" 2>/dev/null || true
	done
	local waited=0
	while [ "$waited" -lt 20 ] && [ -n "$(pids_of "$bin")" ]; do
		sleep 0.05
		waited=$((waited + 1))
	done
	for pid in $(pids_of "$bin"); do
		kill -9 "$pid" 2>/dev/null || true
	done
	msg "$label: stopped (pid ${pids//$'\n'/ })"
}

launch_one() {
	local bin="$1" label="$2"
	local log="$LOG_DIR/launch-$label.log"
	stop_it "$bin" "$label"
	[ -x "$bin" ] || die "$label binary missing: $bin"
	msg "==> starting $label"
	nohup "$bin" >>"$log" 2>&1 &
	local new_pid=$!
	sleep 1
	if ! kill -0 "$new_pid" 2>/dev/null; then
		tail -n 30 "$log" >&2 2>/dev/null || true
		die "$label exited immediately — see $log"
	fi
	msg "$label: started (pid $new_pid) — log: $log"
}

sudo_hint() {
	if [ -x "$DEV_AUTH" ] && "$DEV_AUTH" --verify >/dev/null 2>&1; then
		msg "auth: promptless writes OK (local dev credential cached)"
	elif command -v pkcheck >/dev/null 2>&1 && pkcheck --process $$ --action-id org.msi_gc.control-hardware >/dev/null 2>&1; then
		msg "auth: promptless hardware writes OK (Polkit rule active)"
	elif sudo -n "$CLI_BIN" led list >/dev/null 2>&1; then
		msg "auth: passwordless writes OK (sudoers fallback active)"
	else
		msg "auth: promptless writes not configured — run ./run.sh --auth-setup to cache credential"
	fi
}

ensure_auth() {
	if [ -x "$DEV_AUTH" ] && ! "$DEV_AUTH" --verify >/dev/null 2>&1; then
		if command -v pkcheck >/dev/null 2>&1 && pkcheck --process $$ --action-id org.msi_gc.control-hardware >/dev/null 2>&1; then
			return 0
		fi
		if sudo -n "$CLI_BIN" led list >/dev/null 2>&1; then
			return 0
		fi
		if [ -t 0 ]; then
			msg "==> Local dev authorization is not configured."
			msg "    Caching credentials once will enable promptless writes across GUI, tray, and CLI."
			"$DEV_AUTH" --setup || true
		fi
	fi
}

status_mode() {
	local bin pids
	# second arg is the component label, matching launch_one's log names
	show_component() {
		local bin="$1" label="$2"
		local pids
		pids="$(pids_of "$bin")"
		if [ -n "$pids" ]; then
			msg "$(basename -- "$bin"): running (pid ${pids//$'\n'/ })"
		else
			msg "$(basename -- "$bin"): not running"
		fi
		msg "  log: $LOG_DIR/launch-$label.log"
	}
	show_component "$GUI_BIN" gui
	show_component "$TRAY_BIN" tray
	sudo_hint
}

usage() { sed -n '2,20p' "$0"; }  # keep in sync with the header above

VERBOSE="${VERBOSE:-0}"

if [ $# -gt 0 ] && [ "$1" = "--cli" ]; then
	shift
	is_stale "$CLI_BIN" "$APP/crates" "$APP/Cargo.toml" "$APP/Cargo.lock" && build_cli
	needs_elev=0
	for arg in "$@"; do
		if [ "$arg" = "--allow-writes" ] || [ "$arg" = "probe" ] || [ "$arg" = "status" ] || [ "$arg" = "tach" ] || [ "$arg" = "regs" ]; then
			needs_elev=1
			break
		fi
	done
	if [ "$needs_elev" = 1 ] && [ "$(id -u)" -ne 0 ]; then
		exec sudo -A "$CLI_BIN" "$@"
	else
		exec "$CLI_BIN" "$@"
	fi
fi

MODE=gui
BUILD=0
VERBOSE=0
while [ $# -gt 0 ]; do
	case "$1" in
		--build) BUILD=1 ;;
		--verbose) VERBOSE=1 ;;
		--stop) MODE=stop ;;
		--status) MODE=status ;;
		--gui-only) MODE=gui ;;
		--tray-only) MODE=tray ;;
		--all) MODE=both ;;
		--auth-setup)
			"$DEV_AUTH" --setup
			exit 0
			;;
		--auth-status)
			"$DEV_AUTH" --status
			exit 0
			;;
		--auth-clear)
			"$DEV_AUTH" --clear
			exit 0
			;;
		-h|--help) usage; exit 0 ;;
		*) die "unknown option: $1 (see ./run.sh --help)" ;;
	esac
	shift
done

case "$MODE" in
	stop)
		stop_it "$GUI_BIN" gui
		stop_it "$TRAY_BIN" tray
		;;
	status)
		status_mode
		;;
	gui | tray | both)
		mkdir -p "$LOG_DIR"
		ensure_auth
		if [ "$BUILD" = 1 ] || is_stale "$CLI_BIN" "$APP/crates" "$APP/Cargo.toml" "$APP/Cargo.lock"; then
			build_cli
		fi
		if [ "$MODE" != tray ] && { [ "$BUILD" = 1 ] || is_stale "$GUI_BIN" "$APP/gui" "$APP/sudohelper.h"; }; then
			build_gui
		fi
		if [ "$MODE" != gui ] && { [ "$BUILD" = 1 ] || is_stale "$TRAY_BIN" "$APP/tray/main.cpp" "$APP/tray/msi-gc-tray.pro" "$APP/sudohelper.h"; }; then
			build_tray
		fi
		if [ "$MODE" != tray ]; then
			launch_one "$GUI_BIN" gui
		fi
		if [ "$MODE" != gui ]; then
			launch_one "$TRAY_BIN" tray
		fi
		sudo_hint
		;;
esac

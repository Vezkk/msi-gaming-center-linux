# Hardware runbook — first root runs on the MS-B908

All commands run from `~/Projects/msi-gaming-center-linux/app/`.
Every write requires **all three**: `--allow-writes`, root, MSI machine.
When in doubt, append `--dry-run` (never touches hardware, needs no gate).

## 0. Sanity (non-root, any time)

```
./target/debug/msi-gc model
# vendor=Micro-Star International Co., Ltd. product=B250 Gaming Nightblade MI3 (MS-B908) msi=true
./target/debug/msi-gc sensors
./target/debug/msi-gc fan status
# expect: module_loaded=false ... no Gaming/Cpu curve? -> BUG (must resolve B908 curve)
```

## 1. LED probe (read-only, root)

```
sudo ./target/debug/msi-gc led probe
```

- Expect: regs `0x00–0x1F` dump + `led color rgb=(…) (regs 0x02-0x04)`.
  This proves the NCT6685D answers at ports `0xA00–0xA02`.
- If `Operation not permitted` persists as root: the `nct6775` driver may
  own the chip — check `lsmod | grep nct`, `rmmod nct6775` (or unbind) and
  retry. Driver **or** raw port-IO, never both.

## 2. LED dry-run (non-root OK)

```
./target/debug/msi-gc led set --bus=superio --rgb=400000 --dry-run
```

- Expect the enable / output-on / mode / color `W(0xA00/A01/A02)` lines
  from archived reverse-engineering notes (color regs `0x02,0x03,0x04`). Start dim red
  (`400000`), not full white — first write should be visually obvious but
  gentle.

## 3. First LED write (root)

```
sudo ./target/debug/msi-gc led set --bus=superio --rgb=400000 --allow-writes
```

- Expect `superio led set ok, verify rgb=(64,0,0)`.
- Check the bars visually, then re-run `led probe` and compare.
- Rollback: `--rgb=000000` (vendor `TurnOffLED` equivalent for these regs).

## 3b. LED off/on (root, live 2026-11-01)

```
sudo ./target/release/msi-gc led off --bus=superio --allow-writes
# expect: superio led off ok, reg0=0x.. rgb=(0,0,0) verify_colors_zeroed=true
# (+ ", color+mode stashed for led on" when the stash saved)
sudo ./target/release/msi-gc led probe
# expect: 0x02-0x04 = 0x00, lights out
sudo ./target/release/msi-gc led on --bus=superio --allow-writes
# expect: superio led on ok, restored rgb=(...) verify_colors_match=true
```

- `off` fails closed: `led off incomplete` (stderr, non-zero exit, no `ok`
  on stdout) unless the read-back shows `0,0,0`. Never trust the old
  reg0-only message.
- Stash lives where root writes it (`/root/.cache/msi-gc/led-state` under
  sudo); inspect with `sudo cat`.

## 4. Fan driver (root)

```
sudo modprobe nct6775
dmesg | tail -20          # look for nct6775 probe / force_id hints
./target/debug/msi-gc fan status
# expect: module_loaded=true chips=[...nct...] ready=true + fan RPM lines
```

- If `ready=false` after modprobe: see `docs/BIOS_NOTES.md` (BIOS Smart Fan
  conflict, `force_id`).

## 5. Fan dry-run, then snapshot apply (root)

```
./target/debug/msi-gc fan apply --knob=Gaming --dry-run
sudo ./target/debug/msi-gc fan apply --knob=Gaming --allow-writes
```

- Expect `fan apply ok: temp=… duty=… pwm=… outputs=… (restored)`.
- apply programs the Super-IO Smart Fan table and commits it; the readback
  is verified. It is not a temporary PWM override. Revert with
  `fan restore`, which reprograms the saved snapshot. Watch temps
  (`sensors`) throughout.

## 6. GUI (as your user — never as root)

One-liner from the repo root (builds what is stale, starts the panel only,
replaces old instances; `./run.sh --help` for options, `--status`, `--stop`,
`--verbose`, and a `./run.sh --cli …` backend passthrough). There is no tray
component:

```
./run.sh
```

Manual equivalent (what the script wraps):

```
MSI_GC_BIN=$PWD/target/release/msi-gc ./gui/build/msi-gc-gui
```

- The panel stays unprivileged (root Qt ignores your Plasma theme and
  renders light). Hardware buttons (LED Apply/on/off, HDD LED, Fan
  Apply/Tach) elevate via cached developer credentials (in local dev) or
  Polkit (`pkexec /usr/bin/msi-gc …` in packaged installs).
  - In local development, run `./run.sh --auth-setup` once to securely cache
    credentials in your desktop keyring (KWallet / Secret Service) or local vault.
    Privileged writes elevate directly against the workspace binary
    (`app/target/release/msi-gc`) without requiring installation to `/usr/bin/`
    or repeated password prompts.
  - To check status or clear cached credentials: `./run.sh --auth-status` and
    `./run.sh --auth-clear`.
  - For system packaging / distribution installs, `./scripts/setup-auth.sh --system`
    installs the system-wide Polkit policy and rule.
- Dry-run/Preview buttons never elevate.
- Command logs are hidden by default. Settings → **Enable logs** shows each
  tab's CLI output under its buttons. The Fans tab keeps its live temperature
  readout regardless.
- Settings tab:
  - *Turn LEDs off when the app closes* → `pkexec msi-gc led off` on quit.
  - *Restore BIOS fan curves when the app closes* → `pkexec msi-gc fan
    restore` on quit (uses the snapshot a previous root Fan Apply wrote).
  - *Re-apply last LED color/effect at launch* (on by default) → replays the
    last verified Super-IO Apply at GUI start.
  - *Re-apply last fan curve at launch* (on by default) → replays the saved
    curve with `msi-gc fan apply --allow-writes` at GUI start. Curve points are
    stored in `~/.config/msi-gc-linux/msi-gc.conf` under `fan/lastPoints`; the
    Fans tab restores the same curve before wiring its auto-apply signal.
    If *Restore BIOS fan curves when the app closes* is also on, the close
    action restores BIOS curves and the saved curve is reapplied at next launch.
  - Read-only block: backend CLI path, write-gate rule, Polkit rule, fan
    snapshot path. All user settings live in one file:
    `~/.config/msi-gc-linux/msi-gc.conf`. Legacy files are migrated once and
    left in place.

Packages install `/etc/xdg/autostart/msi-gc.desktop`, so the panel starts
hidden at login and replays the saved LED and fan settings. No window or
status icon appears. Launch the desktop entry again to bring back the running
window. To disable automatic startup, create
`~/.config/autostart/msi-gc.desktop` containing `[Desktop Entry]` and
`Hidden=true`. A failed startup apply is logged to
`~/.cache/msi-gc/startup-apply.log` and the window is shown once.

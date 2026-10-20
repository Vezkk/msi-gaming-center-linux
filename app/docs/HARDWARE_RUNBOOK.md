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

- Expect: regs `0x10–0x1F` dump + `zone-a/zone-b rgb=(…)`. This proves the
  NCT6685D answers at ports `0xA00–0xA02`.
- If `Operation not permitted` persists as root: the `nct6775` driver may
  own the chip — check `lsmod | grep nct`, `rmmod nct6775` (or unbind) and
  retry. Driver **or** raw port-IO, never both.

## 2. LED dry-run (non-root OK)

```
./target/debug/msi-gc led set --bus=superio --rgb=400000 --dry-run
```

- Expect the six `W(0xA00/A01/A02)` lines from `ARCHITECTURE.md` §17
  (regs `0x12,0x15,0x13,0x16,0x14,0x17`). Start dim red (`400000`), not full
  white — first write should be visually obvious but gentle.

## 3. First LED write (root)

```
sudo ./target/debug/msi-gc led set --bus=superio --rgb=400000 --allow-writes
```

- Expect `superio led set ok, verify zone-a=(64,0,0) zone-b=(64,0,0)`.
- Check the bars visually, then re-run `led probe` and compare.
- Rollback: `--rgb=000000` (vendor `TurnOffLED` equivalent for these regs).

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
- v1 apply is a **snapshot**: it sets PWM for the current temp and restores
  firmware control immediately (failsafe). Sustained control needs re-runs
  or a future daemon. Watch temps (`sensors`) throughout.

## 6. GUI (as your user — never as root)

```
MSI_GC_BIN=$PWD/target/release/msi-gc ./gui/build/msi-gc-gui
```

- The panel stays unprivileged (root Qt ignores your Plasma theme and
  renders light). Hardware buttons (LED Apply/on/off, HDD LED, Fan
  Apply/Tach) call `sudo -n msi-gc …` internally, covered by the NOPASSWD
  rule; without the rule they show the sudo error in-tab instead of hanging.
- Dry-run/Preview buttons never elevate.
- Command logs are hidden by default. Settings → **Enable logs** shows each
  tab's CLI output under its buttons (Monitor/Profiles keep their readout
  only while logs are on).
- Settings tab:
  - *Turn LEDs off when the app closes* → `sudo msi-gc led off` on quit.
  - *Restore BIOS fan curves when the app closes* → `sudo msi-gc fan
    restore` on quit (uses the snapshot a previous root Fan Apply wrote).
  - *Re-apply last LED color/effect at launch* → replays the last verified
    Super-IO Apply at GUI start.
  - Read-only block: backend CLI path, write-gate rule, sudoers rule, fan
    snapshot path. State lives in `~/.config/msi-gc-linux/…​.ini`.

## Outstanding user action (not code)

- The exposed GitHub token file (`github_msi.txt`) was deleted from disk,
  but deletion ≠ revocation: if that PAT was live, revoke it at
  github.com → Settings → Developer settings → Personal access tokens.
  Repo sweep shows no remaining secret material (only dnfile metadata
  "token" references and the deletion note in `RE_STATUS.md`).

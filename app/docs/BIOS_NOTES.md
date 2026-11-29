# BIOS / firmware interaction notes (MS-B908)

Grounded in reverse engineering of the vendor binaries; notes are archived
outside this repository. These are behaviors the Linux port deliberately
does **not** replicate — read before expecting the vendor app's persistence
semantics.

## Settings persist in user config, restored at login

- On Windows the vendor stack round-trips LED settings through the registry
  (`Software\MSI\WMIHookBtnFn\LEDBar`) and fan curves through registry + XML
  (`WriteCurrentModelFanConfigToXml`).
- On Linux all user settings live in `~/.config/msi-gc-linux/msi-gc.conf`.
  Packaged installs register an XDG autostart entry, so the GUI replays the
  LED state and fan curve at login with no window shown.
- `msi-gc fan restore` restores a BIOS Smart Fan snapshot taken by an earlier
  `fan apply`. `app/packaging/systemd/msi-gc-restore.service` runs it at boot
  only when that snapshot exists. It is separate from the user settings.
- Nothing writes user settings before login. A graphical session must exist
  for the panel and its windowless background replay to run.

## Sleep (S3): firmware wins

- The vendor app programs an explicit S3-sleep LED mode (`SetS3Mode`) and
  reacts to session lock (`WTSRegisterSessionNotification`) and power events
  (`SystemEvents_PowerModeChanged`). The Linux port does neither: on
  suspend/resume the lights fall back to whatever the firmware dictates.
- If LEDs misbehave after resume, re-run the last apply.

## BIOS Smart Fan vs OS control (pick one)

- The NCT6685D fan outputs can be driven by BIOS Smart Fan **or** by the OS
  (via `nct6775` + `fan apply`), never both. If BIOS owns the curve, OS PWM
  writes will appear to do nothing or will fight the firmware.
- Before using `fan apply` on real hardware: set the CPU/system fan headers
  to manual/software mode in BIOS setup. `fan status` shows whether the
  driver sees the chip at all — if `ready=false` after `modprobe nct6775`,
  BIOS may be hiding it or the driver needs `force_id` (check dmesg).

## Super-IO access conflicts

- Raw port-IO (`led probe`/`led set --bus=superio` via `/dev/port`) and the
  `nct6775` driver must never drive the chip at the same time. If the driver
  is bound, prefer it; use the raw path only with the driver unloaded.

## Not ported (WMI hotkeys, MysticLight, remote)

- Backlight/webcam/wireless/volume hotkeys, SuperCharger toggles, and the
  ambient-light sensor are WMI-lib surface with no sensor logic worth
  porting; USB fast charge already works via BIOS on Linux.
- Motherboard RGB beyond the LED bars belongs to OpenRGB, not this port.
- The vendor's LEDRemote TCP listener (port 8060) is intentionally absent;
  any future remote control must bind loopback-only.

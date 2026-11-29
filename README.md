# MSI Gaming Center Linux

Native Linux control panel for MSI gaming PCs: LED bars, HDD activity LED,
and fan curves over Super-IO. The Qt GUI stays unprivileged; each hardware
write is a separate gated CLI call.

## Status

Experimental. Verified on one board (MS-B908, NCT6685D). The HID LED-bar
path (`VID 2C42:1205`) is implemented from reverse-engineered protocol data
but has not been validated on real hardware. Read-only commands are safe on
any Linux host; write commands refuse to run unless the DMI data identifies
an MSI machine.

## What works

- `model`, `sensors`, `fan status`, `fan tach`, `led list`, `led status`
- `fan apply` / `fan restore` using Nuvoton Smart Fan snapshots
- LED color, mode, off/on, HDD LED, and register probe over Super-IO
- Qt GUI with Fans, LED, and Settings tabs
- Fan curve and LED state replay at GUI launch

## Supported hardware

- MSI boards with an NCT6685D/NCT6795D Super-IO controller bound to `nct6775`
- LED bars behind the Nuvoton Super-IO registers on those boards
- USB HID LED bars with `VID 2C42:1205` (code present, untested)

Other MSI models need their own register and curve data. Do not assume a
vendor Windows feature has a Linux equivalent here.

## Build

Requirements: Rust/Cargo, Qt6 development files, Polkit, `nct6775` kernel
module for fan control.

```bash
cd app
cargo build --release
(cd gui && mkdir -p build && cd build && qmake6 ../msi-gc-gui.pro && make)
```

`./run.sh` builds anything stale and launches the GUI, so a manual build is
optional for development.

## Run

```bash
./run.sh                       # build if stale, launch the GUI
./run.sh --status              # running components and log locations
./run.sh --cli led status      # call the Rust backend directly
./run.sh --cli fan apply --knob=Gaming --dry-run
```

CLI commands: `model`, `sensors`, `fan-curves`, `profiles`, `games`,
`led list|status|set|off|on|hdd|probe|poke`,
`fan detect|tach|regs|eval|curve|apply|restore`.
Add `--json` for machine-readable output.

## Safety

- GUI never runs as root.
- Writes require all three: `--allow-writes`, root (or `CAP_SYS_RAWIO`), and
  an MSI DMI match.
- Use `--dry-run` first. It touches no hardware.
- `fan apply` programs and commits a Smart Fan table in the Super-IO. The
  table stays active until `fan restore` or the controller is reprogrammed.
- BIOS Smart Fan and this tool must not drive the same header; only one
  should own the curve.
- Raw port I/O (`/dev/port`) and `nct6775` must not own the chip at once.

See `app/docs/HARDWARE_RUNBOOK.md` and `app/docs/BIOS_NOTES.md` before the
first write.

## Install

Packaging and system authorization are described in
`app/dist/DISTRIBUTE.md`. Arch packaging lives in `app/packaging/`.

## Documentation

- `ARCHITECTURE.md` — reverse-engineering findings and hardware protocols
- `app/docs/HARDWARE_RUNBOOK.md` — validation steps on real hardware
- `app/docs/BIOS_NOTES.md` — firmware interactions and deliberate omissions

## License

MIT — see `LICENSE`. Protocol details were derived from publicly distributed
vendor binaries; `app/fixtures/*.xml` contains vendor configuration data used
at runtime. See `NOTICE`.

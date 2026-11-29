# Installing msi-gc

msi-gc ships as prebuilt packages; no compilation required. There is no
compiler, Rust toolchain, or Qt SDK to install on your machine. CI builds
every package, installs it in a fresh container, and publishes it on
[GitHub Releases](https://github.com/Vezkk/msi-gaming-center-linux/releases).

Packages are **x86_64 only**. A release tag `vX.Y.Z` matches the version in
`app/crates/cli/Cargo.toml`; use the release's version everywhere `<version>`
appears below (for example, `0.1.0`).

## Supported baselines

| Distribution | Baseline |
|--------------|----------|
| Arch Linux | rolling |
| Debian / Ubuntu | Debian 12, Ubuntu 24.04+ |
| Fedora | 44+ |

RHEL 9 is not promised in the first release. Other distributions and
architectures are not supported.

## Download

Each release provides these assets:

- `msi-gc-<version>-1-x86_64.pkg.tar.zst` — Arch Linux
- `msi-gc_<version>_amd64.deb` — Debian / Ubuntu (native version, no Debian revision)
- `msi-gc-<version>-1.fc44.x86_64.rpm` — Fedora
- `SHA256SUMS` — checksums for all three packages

AUR source packages, Flatpak, AppImage, signed repositories, and non-x86_64
builds are out of scope.

## Verify

Download `SHA256SUMS` from the release alongside the packages. From the
directory containing both, run:

```bash
sha256sum -c SHA256SUMS
```

Install only a package that passes this check.

## Install

Arch Linux:

```bash
sudo pacman -U msi-gc-<version>-1-x86_64.pkg.tar.zst
```

Debian / Ubuntu:

```bash
sudo apt install ./msi-gc_<version>_amd64.deb
```

Fedora:

```bash
sudo dnf install ./msi-gc-<version>-1.fc44.x86_64.rpm
```

Then launch `msi-gc-gui` from your application menu or a terminal. Packages
install an XDG autostart entry at `/etc/xdg/autostart/msi-gc.desktop`, so the
panel starts hidden at login and applies saved settings.

## What gets installed

- `/usr/bin/msi-gc` and `/usr/bin/msi-gc-gui`
- Vendor XML fixtures under `/usr/share/msi-gaming-center/fixtures`
- Menu entry `/usr/share/applications/msi-gc.desktop`
- Login autostart entry `/etc/xdg/autostart/msi-gc.desktop`
- udev rule `/usr/lib/udev/rules.d/90-msi-gc.rules`
- Polkit action `/usr/share/polkit-1/actions/org.msi_gc.control-hardware.policy`
  and rule `/usr/share/polkit-1/rules.d/50-msi-gc.rules`
- systemd restore unit `/usr/lib/systemd/system/msi-gc-restore.service`
- modules-load file `/usr/lib/modules-load.d/msi-gc.conf`
- documentation under `/usr/share/doc/msi-gc/` (hardware runbook and `NOTICE`)

## Security model

- The GUI never runs as root.
- Hardware writes elevate through Polkit (`pkexec`); the
  `org.msi_gc.control-hardware` action is bound to `/usr/bin/msi-gc`.
- The backend `WriteGate` requires root and a matching MSI model before any
  port I/O. On other machines the GUI can still read sensors, but it refuses
  hardware changes.

## Unsupported fallback: tarball + install.sh

`app/dist/install.sh` is kept for development and testing only. It is **not**
a supported install route and is not covered by release CI. It expects
already-built binaries at `app/target/release/msi-gc` and
`app/gui/build/msi-gc-gui`, and it installs wrapper scripts plus a per-user
passwordless sudo rule instead of Polkit. Prefer a native package from GitHub
Releases.

```bash
sudo ./install.sh
```

Updates then require re-running the script with a new binary set.

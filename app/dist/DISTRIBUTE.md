# Distributing msi-gc-gui

The app is two binaries (Rust CLI + Qt GUI) plus system integration
(Polkit policy, udev rule, `.desktop` and an XDG autostart entry). Packages
install `/etc/xdg/autostart/msi-gc.desktop`, so the panel starts hidden at
login and applies saved settings. There are two distribution routes:

| Route | Effort | Updates via |
|-------|--------|-------------|
| **Tarball + install script** | Low | Re-run install script |
| **Arch package (pacman / AUR)** | Medium | `pacman -Syu` (automatic system updates) |

Choose the package route if you want `sudo pacman -Syu` to update the app
automatically like any other system package.

---

## Route 1: Arch package (pacman / AUR) — recommended

Files in `app/packaging/`:
- `PKGBUILD` — builds both binaries, installs to `/usr/bin`
- `msi-gc.install` — post-install hooks (driver load, udev reload, desktop DB)
- `msi-gc.desktop` — app menu entry
- `autostart/msi-gc.desktop` — login autostart entry, installed to `/etc/xdg/autostart`

### Build and install locally

```bash
cd app/packaging
makepkg -si
```

This builds from the Git tag in `source=`, installs the package, and runs
the post-install hooks. Afterwards:

```bash
msi-gc-gui          # from app menu or terminal
sudo pacman -Syu    # updates msi-gc automatically with the system
```

### Publish to the AUR (any Arch user can install)

1. Push the project to GitHub and create a tag, e.g. `v0.1.0`.
2. Update `source=` in `PKGBUILD` to point at your repo/tag.
3. Generate `.SRCINFO`:
   ```bash
   makepkg --printsrcinfo > .SRCINFO
   ```
4. Create the AUR package:
   ```bash
   git clone https://aur.archlinux.org/msi-gc.git
   cd msi-gc
   cp /path/to/PKGBUILD .SRCINFO .
   git add PKGBUILD .SRCINFO msi-gc.install msi-gc.desktop
   git commit -m "Initial release"
   git push
   ```
5. Users install with an AUR helper:
   ```bash
   yay -S msi-gc
   # or
   paru -S msi-gc
   ```
   and it updates automatically with `pacman -Syu`.

### Security model

- GUI never runs as root.
- Write commands elevate through Polkit (`pkexec`); backend `WriteGate`
  requires root + MSI model match before any port IO.
- The package installs `/usr/share/polkit-1/actions/org.msi_gc.control-hardware.policy`
  and `/usr/share/polkit-1/rules.d/50-msi-gc.rules` for active local desktop sessions.
- The tarball route still uses a per-user NOPASSWD sudoers rule; prefer the
  package route on multi-user systems.

---

## Route 2: Tarball + install script

Files in `app/dist/`:
- `install.sh` — copies binaries, installs sudoers/udev/desktop rules
- `DISTRIBUTE.md` — full instructions

```bash
tar czf msi-gc-linux-0.3.tar.gz dist-package/
# on target:
tar xzf msi-gc-linux-0.3.tar.gz
cd dist-package
sudo ./install.sh
```

Updates require re-running the install script with a new tarball.

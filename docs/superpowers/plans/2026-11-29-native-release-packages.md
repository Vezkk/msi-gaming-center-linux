# Native Release Packages Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Ship prebuilt `.pkg.tar.zst`, `.deb`, `.rpm` on GitHub Releases. Users install; nobody compiles.

**Architecture:** Tag-triggered GitHub Actions builds each format in its own distro build container, stages one payload, wraps it in binary-only package recipes, then a separate fresh-container verify job per format installs the built artifact and smoke-tests it before publishing assets plus `SHA256SUMS`.

**Tech Stack:** Rust/Cargo, Qt6/qmake6, `makepkg`, `dpkg-buildpackage`/debhelper, `rpmbuild`, GitHub Actions, `gh release create`.

**Spec:** Conversation-approved design: native prebuilt packages for Arch, Debian/Ubuntu and Fedora/RHEL, published to GitHub Releases, vendor XML fixtures included.

## Global Constraints

- x86_64 only.
- Release tag `vX.Y.Z` must equal version in `app/crates/cli/Cargo.toml`.
- No compiler/toolchain on user machine. CI builds only.
- Fixtures go to `/usr/share/msi-gaming-center/fixtures`.
- Polkit action stays bound to `/usr/bin/msi-gc`.
- Autostart goes to `/etc/xdg/autostart/msi-gc.desktop`.
- Baselines: Arch rolling; Debian 12 / Ubuntu 24.04+; Fedora 44+. RHEL 9 not promised in first release.
- AUR source package, Flatpak, AppImage, signed repos, cross-arch: out of scope.

## Review Focus

- Missing fixtures break `fan-curves`, `profiles`, `games` → install smoke test runs all three.
- Debian lacks `changelog` → static test asserts it exists.
- Polkit path mismatch blocks writes → smoke test asserts policy path and binary path.
- Qt/glibc baseline mismatch crashes older distros → build and install in baseline containers.
- Vendor XML shipped without notice → package file list must include `NOTICE` and Debian copyright entry.

---

### Task 1: Shared staging and package static tests

**Files:** Create `scripts/package-stage.sh`, `scripts/tests/tst_packaging.sh`. Modify `scripts/test-all.sh`, `.github/workflows/ci.yml`.

**Interfaces:**
- Produces: `scripts/package-stage.sh <version> <out-dir>` → `out-dir/usr/bin/msi-gc`, `usr/bin/msi-gc-gui`, `usr/share/msi-gaming-center/fixtures/*`, `usr/share/applications/msi-gc.desktop`, `etc/xdg/autostart/msi-gc.desktop`, `usr/lib/udev/rules.d/90-msi-gc.rules`, `usr/share/polkit-1/actions/*`, `usr/share/polkit-1/rules.d/*`, `usr/lib/systemd/system/*`, `usr/lib/modules-load.d/msi-gc.conf`, `usr/share/doc/msi-gc/*`, `usr/share/doc/msi-gc/NOTICE`.

- [ ] **Step 1: Write the failing test**

Create `scripts/tests/tst_packaging.sh`. Assert: staging script installs every path in the Interfaces block; all three recipes include fixtures, autostart, polkit, udev and systemd; Debian has `changelog` and `source/format`; PKGBUILD and RPM spec contain no `cargo build`.

- [ ] **Step 2: Run test to verify it fails**

Run: `bash scripts/tests/tst_packaging.sh`
Expected: FAIL because staging script and Debian files are missing.

- [ ] **Step 3: Implement staging script**

Create `scripts/package-stage.sh` with `set -euo pipefail`, arguments `<version> <out-dir>`, explicit errors for missing inputs, and the exact layout in Interfaces.

- [ ] **Step 4: Wire test into suites**

Add the test to `scripts/test-all.sh` and `.github/workflows/ci.yml`.

- [ ] **Step 5: Run test to verify it passes**

Run: `bash scripts/test-all.sh`
Expected: PASS.

- [ ] **Step 6: Commit**

```bash
git add scripts/package-stage.sh scripts/tests/tst_packaging.sh scripts/test-all.sh .github/workflows/ci.yml
git commit -m "test(packaging): stage binary payload and assert package contents"
```

### Task 2: Arch binary package

**Files:** Modify `app/packaging/PKGBUILD`.

**Interfaces:**
- Consumes: prebuilt tarball `msi-gc-<version>-x86_64.tar.gz` from Task 1 staging.
- Produces: `msi-gc-<version>-1-x86_64.pkg.tar.zst`.

- [ ] **Step 1: Convert PKGBUILD to binary-only**

Set `source` to the prebuilt tarball, set real `sha256sums`, remove `makedepends` and `check()`/`build()` compile steps. Keep `install=msi-gc.install`. `package()` copies the staged tree into `$pkgdir`.

- [ ] **Step 2: Build in Arch container**

Run in `archlinux:base-devel` as non-root: `sudo -u builder makepkg -f --nodeps`.

- [ ] **Step 3: Verify package contents**

Run: `pacman -Qlp msi-gc-*.pkg.tar.zst`
Expected: binaries, fixtures, autostart, polkit policy/rule, udev rule, systemd unit, modules-load file and NOTICE.

- [ ] **Step 4: Commit**

```bash
git add app/packaging/PKGBUILD
git commit -m "packaging(arch): ship prebuilt binary package"
```

### Task 3: Debian binary package

**Files:** Create `app/packaging/debian/changelog`, `app/packaging/debian/source/format`. Modify `app/packaging/debian/control`, `app/packaging/debian/rules`, `app/packaging/debian/msi-gc.install`.

**Interfaces:**
- Consumes: staging tree copied to `<stage>/debian` with binaries at source paths expected by `debian/msi-gc.install`.
- Produces: `msi-gc_<version>_amd64.deb` (native version, no Debian revision).

- [ ] **Step 1: Add Debian source metadata**

Create `changelog` with first entry `msi-gc (0.1.0) unstable; urgency=medium` — no Debian revision, since `source/format` is `3.0 (native)`. Create `source/format` containing `3.0 (native)` because this is binary-only staging, not an archive upload.

- [ ] **Step 2: Convert control and rules to binary-only**

Reduce `Build-Depends` to `debhelper-compat (= 13)`. Keep runtime `pkexec, polkitd, udev` and shlibs substitution. Override build/test/clean as no-op; override auto-install with `dh_install`.

- [ ] **Step 3: Install all runtime files**

Add fixtures, autostart, polkit, udev, systemd, modules-load and NOTICE to `msi-gc.install`.

- [ ] **Step 4: Build and install in a fresh Debian container**

Build with `dpkg-buildpackage -b -us -uc` in the `deb` job. The `deb-verify` job downloads the `deb-package` artifact and installs `msi-gc_<version>_amd64.deb` in a fresh `debian:bookworm` container with `apt-get install -y`, so only runtime dependencies resolve.

- [ ] **Step 5: Smoke test**

Run: `msi-gc model`, `msi-gc fan-curves`, `msi-gc profiles`, `msi-gc games`, `QT_QPA_PLATFORM=offscreen msi-gc-gui --selftest`.
Expected: exit 0 for all.

- [ ] **Step 6: Commit**

```bash
git add app/packaging/debian
git commit -m "packaging(debian): ship prebuilt binary package"
```

### Task 4: RPM binary package

**Files:** Modify `app/packaging/rpm/msi-gc.spec`.

**Interfaces:**
- Consumes: same prebuilt tarball as Task 2.
- Produces: `msi-gc-<version>-1.fc44.x86_64.rpm`.

- [ ] **Step 1: Convert spec to binary-only**

Replace source-build `BuildRequires` and `%build` with binary-only staging. `%install` copies from `%autosetup` tree.

- [ ] **Step 2: Install all runtime files**

Add fixtures, autostart, polkit, udev, systemd, modules-load and NOTICE to `%files`. Update `%changelog`.

- [ ] **Step 3: Build and install in a fresh Fedora container**

Build with `rpmbuild -bb` in the `rpm` job. The `rpm-verify` job downloads the `rpm-package` artifact and installs `msi-gc-<version>-1.fc44.x86_64.rpm` in a fresh `fedora:44` container with `dnf install -y`, so only runtime dependencies resolve.

- [ ] **Step 4: Smoke test**

Run the same commands as Task 3 Step 5. Expected: exit 0 for all.

- [ ] **Step 5: Commit**

```bash
git add app/packaging/rpm/msi-gc.spec
git commit -m "packaging(rpm): ship prebuilt binary package"
```

### Task 5: Tag-triggered release workflow

**Files:** Create `.github/workflows/release.yml`.

**Interfaces:**
- Consumes: tag `vX.Y.Z`, artifacts from Tasks 2–4.
- Produces: GitHub Release with three packages and `SHA256SUMS`.

- [ ] **Step 1: Create workflow**

Trigger on `push: tags: ['v*']`. Default `permissions: contents: read`; set `permissions: contents: write` on the `publish` job only. Verify tag version equals Cargo version; fail on mismatch.

- [ ] **Step 2: Build jobs**

`arch`, `deb`, `rpm` use `actions/checkout@v7` and containers `archlinux:base-devel`, `debian:bookworm`, `fedora:44`. Upload via `actions/upload-artifact@v7` with distinct artifact names `arch-package`, `deb-package`, `rpm-package`.

- [ ] **Step 3: Fresh-container verify jobs**

Add `arch-verify`, `deb-verify`, `rpm-verify`, each `needs` its build job. Each downloads its build artifact with `actions/download-artifact@v8`, installs only runtime prerequisites plus the built package in a fresh minimal container (`archlinux:base`, `debian:bookworm`, `fedora:44`), then runs all five smoke commands from Task 3 Step 5. Arch installs `qt6-base polkit systemd`, then `pacman -U --noconfirm`; Debian uses `apt-get install -y`; Fedora uses `dnf install -y`. No dev packages in verify containers.

- [ ] **Step 4: Publish job**

Use `actions/download-artifact@v8`, generate `SHA256SUMS`, run `gh release create "$GITHUB_REF_NAME" ... SHA256SUMS --generate-notes`. `publish` needs `[arch-verify, deb-verify, rpm-verify]`, not the build jobs. Keep `GH_REPO` and `GH_TOKEN` in the publish step.

- [ ] **Step 5: Dry-run**

Validate workflow on branch without creating a release.

- [ ] **Step 6: Commit**

```bash
git add .github/workflows/release.yml
git commit -m "ci: publish prebuilt packages on version tags"
```

### Task 6: Distribution docs

**Files:** Modify `app/dist/DISTRIBUTE.md`, `README.md`.

- [ ] **Step 1: Replace distribution instructions**

Show install commands for all three package formats and checksum verification. State supported baselines and "no compilation required". Keep tarball route as unsupported fallback.

- [ ] **Step 2: Commit**

```bash
git add app/dist/DISTRIBUTE.md README.md
git commit -m "docs: document prebuilt package installation"
```

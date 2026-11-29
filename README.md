# MSI Gaming Center Linux

A control panel for MSI gaming desktops, made for Linux. It lets you change
the colored light bars, make the hard drive light follow disk activity, and
choose how fast the fans run — without booting into Windows.

## Screenshots

Fan curves and presets:

![Fan curve editor](docs/images/fans-tab.png)

RGB lights, effects, and quick colours:

![RGB light settings](docs/images/led-tab.png)

Settings and machine safety information:

![Settings tab](docs/images/settings-tab.png)

## Who it is for

This is an early, experimental project. Testing was done by me on
my personal MSI B250 Gaming Nightblade MI3 (MS-B908). Other MSI computers
may work, but they have not been checked. If your machine is different, treat
the fan and light controls as untested.

## What you can do

- See your computer's temperatures and fan speeds.
- Pick a fan speed setup and change it while the app is open.
- Choose colors and effects for the light bars.
- Turn the lights off or back on.
- Have your last choices for lights and fans restored when the app opens.

## Before you try it

- The light and fan controls change real hardware. Wrong fan settings can let
  a computer run too hot.
- Use the Preview buttons first. They show what would happen and change
  nothing.
- Hardware changes are allowed only on a recognized MSI machine. On other
  computers the app can still look around, but it will not change anything.
- Let the app control the fans, or let the computer's own firmware control
  them — never both at once.

## Getting started

Download a prebuilt package from
[GitHub Releases](https://github.com/Vezkk/msi-gaming-center-linux/releases).
Each release ships the Arch, Debian / Ubuntu and Fedora packages plus
`SHA256SUMS`, a release asset with checksums for all three. Run
`sha256sum -c SHA256SUMS` before installing. No compilation is required: CI
builds the packages, so there is no compiler or toolchain to set up on your
machine. Packages are x86_64 only, for Arch (rolling), Debian 12 / Ubuntu
24.04+, and Fedora 44+. Then open `msi-gc-gui` from your application menu.

## Learn more

Technical notes live under `app/docs/`, including the step-by-step hardware
checks. Installation instructions are in `app/dist/`.

## License

Free and open source under the MIT license. See `LICENSE` and `NOTICE`.

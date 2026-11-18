# LED State Tracking & Synchronization Design

**Date:** 2026-11-18  
**Topic:** LED State Tracking and Inter-Component Synchronization  
**Approach:** Approach 1 — Hardware-Authoritative CLI + Shared State File Sync  

## Intent & Problem Statement
Currently, the application lacks accurate LED state detection, monitoring, and synchronization:
1. **Startup Blindness**: In `LedTab`, the RGB and HDD toggle switches default to "Off" on application launch, completely ignoring existing hardware register states and prior configurations.
2. **UI Desynchronization**: Applying colors or effects via `applyNow()` (color picker, spinboxes, quick colors, favorites) configures hardware registers but leaves the `m_rgbToggle` switch in the "Off" state.
3. **Inter-Process Disconnect**: The GUI (`msi-gc-gui`), System Tray (`msi-gc-tray`), and CLI (`msi-gc`) act independently. The Tray stores state in private QSettings, the CLI stashes in `~/.cache/msi-gc/led-state`, and the GUI maintains no persistent power state. Neither observes external modifications.

## Goals & Non-Goals
* **Goals**:
  - Add a dedicated read-only `msi-gc led status` command that inspects hardware registers (Super-IO bank 8 regs 0x00, 0x02–0x04, 0x22) to report whether RGB lights and HDD activity LED are ON or OFF, the active mode, and active RGB color.
  - Provide a fallback/unified software query for USB HID controller paths (`VID 0x2C42 / PID 0x1205`).
  - Unify persistence across GUI, Tray, and CLI in a shared configuration file (`msigcSharedLedSettings()`).
  - Keep GUI and Tray toggles synchronized in real-time when toggled from any component using `QFileSystemWatcher` and periodic/activation refresh.
  - Automatically update the GUI's `m_rgbToggle` switch to "On" whenever colors or effects are applied.
* **Non-Goals**:
  - Writing a persistent root systemd daemon (`msi-gc-daemon`) or D-Bus service at this stage.
  - Changing hardware register protocol definitions or fan/sensor behavior.

## Hardware Register Mapping (Super-IO NCT6685D/NCT6795D)
- **Bank 8, Register 0x00 (Engine / Mode)**:
  - Bit 7 (`0x80`): Engine enable (`1` = ON, `0` = OFF).
  - Bit 4 (`0x10`): Software control (`0` = software control active).
  - Bit 3 (`0x08`): Output enable (`1` = output active).
  - Bits 0–1 (`0x03`): Active effect mode (`0` = Static, `1` = Rainbow, `2` = Breathing).
  - *Evaluation*: RGB is considered **ON** if bit 7 is set AND color `(R, G, B) != (0, 0, 0)`.
- **Bank 8, Registers 0x02, 0x03, 0x04 (Color)**:
  - Contain active R, G, B bytes.
- **Bank 8, Register 0x22 (HDD LED)**:
  - Bit 7 (`0x80`): Disable bit (`0` = HDD LED active/ON, `128` / `0x80` = disabled/OFF).

## Architectural Design

```mermaid
flowchart TD
    subgraph Hardware ["Hardware Layer (/dev/port)"]
        SioRegs["Super-IO Bank 8<br>Reg 0x00 (Engine/Mode)<br>Regs 0x02-0x04 (RGB)<br>Reg 0x22 (HDD LED)"]
    end

    subgraph CLI ["Rust CLI (msi-gc)"]
        LedStatus["msi-gc led status<br>(Read-only probe)"]
        LedSet["msi-gc led set / on / off / hdd"]
    end

    subgraph IPC ["Shared State Layer"]
        SharedConf["Shared QSettings / State File<br>(~/.config/msi-gc-linux/msi-gc.conf)<br>led/rgbOn, led/hddOn, led/lastRgb, led/lastMode"]
    end

    subgraph UI ["Qt6 Applications"]
        Gui["msi-gc-gui (LedTab)<br>- Initial status probe on startup<br>- Auto-switch to ON in applyNow()<br>- QFileSystemWatcher on SharedConf"]
        Tray["msi-gc-tray<br>- Reads SharedConf<br>- Syncs icon & menu on changes"]
    end

    SioRegs <-->|Direct I/O| LedStatus
    SioRegs <-->|Gated Writes| LedSet
    LedSet -->|Updates| SharedConf
    SharedConf <-->|QFileSystemWatcher / Reads| Gui
    SharedConf <-->|QFileSystemWatcher / Reads| Tray
    Gui -->|Shells out| LedSet
    Tray -->|Shells out| LedSet
```

### 1. Backend CLI (`msi-gc led status`)
- Syntax: `msi-gc led status [--bus=superio|hid]`
- Output format (key=value for reliable parsing):
  ```
  bus=superio rgb_on=true mode=0 rgb=400000 hdd_on=true reg0=0xa8 reg22=0x00
  ```
- Output for HID:
  ```
  bus=hid rgb_on=true mode=0 rgb=400000 hdd_on=true
  ```

### 2. Shared State Helper (`app/sudohelper.h`)
- Add shared accessors:
  - `msigcLedRgbOn()`, `msigcSetLedRgbOn(bool)`
  - `msigcLedHddOn()`, `msigcSetLedHddOn(bool)`
  - `msigcSharedLedConfigPath()` (for `QFileSystemWatcher`)
  - `msigcQueryLedStatus(bool &rgbOn, bool &hddOn, QColor &color, int &mode)`: shells out to `msi-gc led status` or inspects shared settings if offline.

### 3. GUI Panel (`app/gui/main.cpp` - `LedTab`)
- On startup / tab show: calls `msigcQueryLedStatus()` to set `m_rgbToggle` and `m_hddToggle` to actual hardware state.
- In `applyNow()`: flips `m_rgbToggle` to `On` when color/mode write succeeds, and updates shared state.
- In `toggleRgb()` / `toggleHdd()`: updates shared state on write success.
- Attaches a `QFileSystemWatcher` to the shared configuration path to update toggle switch visuals without blocking UI.

### 4. System Tray (`app/tray/main.cpp`)
- Replaces private `tray/lightsOn` with shared `msigcLedRgbOn()`.
- Watches the shared config file with `QFileSystemWatcher` to update the tray icon (colored vs dimmed) and context menu actions ("Lights on" / "Lights off") whenever the state changes in the GUI or CLI.

# MSI Gaming Center — Reverse-Engineering Report
Target: `gaming-center-0.0.2.78/extracted/app/gamingcenter.exe`
Date: 2026-10-16 · Methods: Ghidra 12.1.2 + GhidraMCP 2.0 (headless) + dnfile 0.18.0

## 1. Binary identity (verified)
- Assembly: **GamingCenter, Version 0.0.2.78** (dnfile Assembly table; matches package name)
- Module: `GamingCenter.exe`, Mvid `bcf54fee-4d9e-4258-be6a-4c8bd9069550`
- PE32 i386, image base `0x00400000`, `.text` 7.6 MB, `.rsrc` 128 KB
- MD5 `a84400f0824d77575dff5a0dfd9e7407`, SHA256 `f21129…8748bc90`
- Only native import: `MSCOREE.DLL!_CorExeMain`; native entry calls it (MCP decompile of `entry @ 00b42106` confirms). Everything else is managed.
- .NET metadata root RVA `0x516c0`, 131,075 bytes.

## 2. MCP usage (yes — headless mode)
GUI backend on `:8080` never started (project open, but no program open in CodeBrowser, so `GhidraMCPPlugin.init()` never ran; logs confirm last listen 12:23, none after 13:53 project open).
Instead used GhidraMCP **headless** (`HeadlessSession` + `DeferredBackend`, PyGhidra 3.1, jar `/tmp/plugin_extract/GhidraMCP/lib/GhidraMCP.jar`, project `GhidraHeadless/GamingCenterHeadless`):
- `program_info`: 2,354 functions, x86:LE:32/windows, entry points `0041c9a5`, `00b42106`
- `functions` full pagination (5 pages, all 2,354 names captured; raw export archived privately)
- `search_functions_by_name` × 19 terms; `strings` × 18 filters; `decompile_function_by_address` × 6; `function`/`xrefs_to` for fan/LED getters
- Raw evidence archived privately; not distributed with this repository

## 3. Critical tool finding: Ghidra cannot decompile this binary
All managed methods decompile as garbage (`/* .NET CLR Managed Code */` + x86-decoded MSIL, "bad instruction data", 7-byte stub bodies, e.g. `get_FanControllerEnabled @ 00402479`). Ghidra/MCP is the wrong decompiler for .NET. Real type/method data below comes from dnfile parsing of the metadata tables, cross-checked against MCP function-name/string listings (which match: `get_FanControllerEnabled`, `FanExtreme`, `GamingCenter.CtrlLEDBar.Control`, …).

## 4. .NET metadata (dnfile)
- Tables: TypeDef 507, MethodDef 3,056, Field 3,097, Property 490, Event 51, TypeRef 515, MemberRef 1,482, AssemblyRef 19
- AssemblyRefs: mscorlib, PresentationFramework/Core, WindowsBase, System, System.Xaml, System.Drawing, System.Management (WMI), System.Windows.Forms, System.Core/Xml/Linq, System.Security, Microsoft.CSharp, Microsoft.WindowsAPICodePack.Shell, **WMIHookFnLib 0.0.1.7, LEDBarLibrary 0.0.1.30, AutoUpdateLibrary 0.0.1.1, OCFanKnobUserControlLibrary 0.0.1.8**
- UI stack: WPF (PresentationFramework + XAML `clr-namespace:` strings) with WinForms interop and OxyPlot charting (`oxyplot*.dll`)

## 5. Architecture (namespaces → responsibilities)
- `GamingCenter` (16): `GamingCenterWindow`, `App`, `CtrlFactory`, `CtrlContext`, `CtrlInfoProvider`, `DeviceMonitor`, `FnSettingManager`, converters
- `GamingCenter.Interface` (7): `IControl`, `ILEDBar`, `IVGA_OC`, `IScenaMax`, `IEZWAP`, `IFnSettingManager`, `INotifySessionChanged` → **plugin architecture; every Ctrl* implements IControl via CtrlFactory**
- `GamingCenter.CtrlLEDBar.Control` (22): `LEDBarControl_B910`, `LEDBarControl_MCU`, `RenesasLEDBarControl`, `StaticSettingControl[_B909]`, `UserDefineSettingControl`, `ViewModel`, `Profile_ViewModel` → 3 LED controller chips (B910 / MCU / Renesas)
- `LEDBar` (2): `ColorExtensions`, `ColourSlider`
- `GamingCenter.CtrlVGA_OC` (3): `VGAOCSetting` (IVGA_OC) + Helper/Control
- `GamingCenter.CtrlOCFanKnob` (1): `OCFanKnobControl`
- `GamingCenter.CtrlSystemMonitor` (8): `SystemMonitorUpdater`, `PerformanceCPU`, `GPUInfo`, `PerformanceMemory`, `PerformanceLogicalDisk`, `NetworkTrafficInfo`
- `GamingCenter.CtrlEZSWAP.*`: OverClocking/Utility, GameList, EnhanceResources (+API), Info, Resource.Helper
- `GamingCenter.CtrlInternetSharing`, `CtrlDaulMonitor` (=Dual, typo; Widget/ViewModel), `CtrlIntroduction`, `CtrlDeviceSetting`
- `GamingCenter.AudioEffect`: `AudioEffectSetting` (+APIs) → Nahimic
- `GamingCenter.ScenaMax` + `ScenaMax` (5): `ScenaMaxManager`, `MonitorManager` → scenario profiles
- `GamingCenter.Utility/Helper/MultiLanguage/Theme/Properties`
- `OpenHardwareMonitor.Hardware.*` (~100 types, embedded): CPU, Nvidia, ATI, HDD, RAM, Mainboard, LPC, TBalancer, Heatmaster, Collections → **all temp/fan/load sensing goes through embedded OpenHardwareMonitor**
- `NETCONLib`, `IWshRuntimeLibrary` → COM (network connections, shell shortcuts)

## 6. Method API surface (representative)
- LED: `ApplyLEDMode`, `SwitchLEDBarMode`, `SwitchLEDMode`, `SyncLEDStatus`, `ConvertToLEDMode`, `initLEDModeList`, `get/set_LEDMode`, `LoadLedNumber`, `get/set_Ledcolor/Lednumber`, `CheckHDDLEDSupported/Enabled`, `SetHDDLEDEnabled`, `BtnHDDLEDOn/Off_Click`
- Fan: `CreateFanSensors`, `get_Fans`, `Save/RestoreDefaultFanSpeed|FanPwmControl|FanControl`, `SetKnobMode`, `OCFanKnobControl_SetKnobMode/ReloadConfigFile/RegisterKnobModeChangedEvent`
- OC: `ApplyOCMode`, `ApplyOCSetting`, `SetOC`, `SetSWOCOnOff/State`, `OCSWBtnOn/Off_Click`, `OCModelist_SelectionChanged`, `Compare_Support_VGA`, `get_IsCpuOCSupported`, `DeviceIOControl` (raw driver IO), `LaunchWithArgForOC`
- ScenaMax: `SetScenaMaxEffect/Mode/Scene/ModeReg`, `GetScenaMaxScene`, `GetCurrentProfileScenaMaxMode`, `ChangeScenaMaxList`
- Nahimic: `InitNahimic3`, `SetNahimicVROnOff`, `SwitchNahimicVR`, `GetAllNahimicProfiles`, `Start/StopMonitoringNahimicState`
- Profiles: `Load/SaveGamingProfile`, `Create/DeleteCustomProfile`, `GetDefaultGProfile`, `GetVRDefaultGProfile`, `OnProfileChanged`, `UpdateUI_GamingProfileList`
- Misc: `GetWMI`, `CheckDragonEyeExist`, `CpuidTx`, `NvAPI_GPU_GetFullName`, `CreateTemperatureSensors`, `get_Temperatures`

## 7. Native/managed DLL split (`extracted/app/`)
- Managed (.NET): `ledbarlibrary.dll`, `wmihookfnlib.dll` (WMIHookFnLib), `ocfanknoblibrary.dll`, `portiolibrary.dll`, `inteloverclockingsdk.dll`, `autoupdatelibrary.dll`
- Native: `msileddll.dll` (x86 LED driver shim), `nvapihelper.dll` (NVIDIA), `adl.dll` (AMD ADL), `nahimicapi.dll` (**x64** — note bitness mismatch vs x86 exe), `inpout32.dll` (port I/O), `acpimof.dll`, `coreaudioapi.dll`
- Charts: `oxyplot.dll`, `oxyplot.wpf.dll`

## 8. Config database (portable knowledge, not code)
- `fanconfig.xml`: per-`modelName` (e.g. B919) + `ioController="NCT6685D"` (Nuvoton Super-IO) + `FanCurve knobMode=Gaming|Silent` temperature→duty tables + critical points
- `cpuconfig.xml`, `gpuconfig.xml`, `gamingprofile.xml` (Working/DefaultGaming/VRMode with Scene/Mute/Volume/OC/LED flags), `supports.xml` (game exe list for profiles), `versions.xml`
- `gamingcenter.exe.config` (.NET binding), `.manifest` (UAC/admin for driver IO)

## 9. How each feature talks to hardware (best model)
- Sensors/fans: `SystemMonitorUpdater` → embedded OpenHardwareMonitor → Super-IO (NCT6685D-class) via `inpout32`/`portiolibrary` + `DeviceIOControl` to MSI kernel driver; curves from `fanconfig.xml`
- LEDs: WPF ViewModels → `LEDBarLibrary` (managed) → `msileddll.dll` → EC/MCU/Renesas/B910 controllers; HDD LED separate path
- GPU OC: `VGAOCSetting` → `nvapihelper` (NVIDIA) / `adl.dll` (AMD) / `inteloverclockingsdk`
- Board/EC hooks: `wmihookfnlib` via `System.Management` (MSI WMI namespace)
- Audio: `AudioEffectSetting` → `nahimicapi.dll` (x64 — needs out-of-proc or 64-bit helper on Linux)
- Profiles: `FnSettingManager` + `gamingprofile.xml` + `supports.xml` game detection

## 10. Linux native roadmap
- Daemon (`msi-gc-daemon`, root/hw group): Super-IO/EC access via `lm-sensors`/`hwmon` + `msi-ec` kernel module (preferred over raw port IO); fan curves imported from `fanconfig.xml`; expose D-Bus (`Fan.SetCurve`, `Sensors.Get`, `OC.Set`, `LED.Set`)
- LED service: replace `msileddll` with `openrgb` SDK or direct `msi-ec`/HID writes per controller (B910/MCU/Renesas need per-chip drivers; HDD LED via block-device activity triggers)
- GPU: NVIDIA via NVML/`nvidia-settings`; AMD via `libdrm`/sysfs `pp_od_clk_voltage`; Intel OC out of scope initially (needs `intel-undervolt`-class MSR path + safeguards)
- Audio: Nahimic has no Linux path — map to PipeWire/EasyEffects presets
- Monitor/UI: GTK4/Qt6 port of `GamingCenterWindow` plugin model (`IControl` → per-tab pages); charts via matplotlib/QtCharts instead of OxyPlot; profiles from `gamingprofile.xml` + process-name game detection (port of `supports.xml`)
- Packaging: systemd service + polkit for privileged ops; per-model quirks table seeded from `fanconfig.xml` modelNames
- Safety: fan-failsafe (restore firmware curve on exit/crash), OC confirmation + rollback, no raw `/dev/port` in production

## 12. LED HID protocol (msileddll, verified by Ghidra disassembly)

Device match: USB HID **VID `0x2C42` / PID `0x1205`** — passed as immediates
(`FUN_0040155c(0x2c42, 0x1205)` from init `FUN_0040191c`), compared against
`HIDD_ATTRIBUTES.VendorID/ProductID` (`[EBP-0x44]`/`[EBP-0x42]`). Enumeration is
standard SetupDi HID-class walk (`SetupDiGetClassDevsA` → `EnumDeviceInterfaces`
→ `GetDeviceInterfaceDetailA` → `CreateFileA` probe → `HidD_GetAttributes`).
Friendly name seen in managed strings: "MSI LED Bar Controller".

Handles: two `CreateFileA` opens on the matched path, share-mode 3, flags `0x80` —
`GENERIC_READ` stored in `DAT_0040c6e8`, `GENERIC_WRITE` in `DAT_0040c6ec`
(MessageBox on failure). Linux equivalent: one `/dev/hidrawN` node, `O_RDWR`.

Init handshake (`FUN_00401768(0x5555, 0xAAAA, 4, 0xAAAA, buf)` after open):
response byte must not be `0xFF`, else retry-after-`Sleep(1000)` path.

`_SetType(type, R, G, B)` report (only export, `004018a8`):
32-byte buffer copied from zero template `0040a120`, then
`byte[3] = type`, `byte[4..6] = R,G,B` — with bitwise NOT (`~R,~G,~B`)
when `type == 2`. All other bytes zero; first byte zero = HID report ID 0.

Send (`FUN_00401804(0, 0x20, report)`): first an 18-byte preamble starting
`72 0E`, embedding length `0x20`, magic `"HIDC"` (`0x43444948`) and a 14-byte
additive checksum (`FUN_004012c4`); then the 32-byte report via `WriteFile`
wrapped in a 33-byte buffer (report-ID prefix), 500 ms timeout, up to 11
retries (`FUN_004014a4`, length capped at `0x20`, reports bytes-written minus 1).

Managed side (`LEDBarLibrary` v0.0.1.30): controllers `MCULED`, `NuvotonLED`
(+`_B906` variant), `FinTek`, `RenesasLED` (B910/B903/R5F104/B909 IDs),
`HDDLEDUtil`, picked by `LEDFactory`/`FindLEDType`/`SetChiptype` with
`PNPDeviceID` matching; Super-IO/SMBus paths go through `PortIO.Inpout`
(`DlPortRead/WritePortUshort`) and `SMBusBaseAddr`; settings under
`Software\MSI\WMIHookBtnFn\LEDBar` registry; S3-sleep mode, audio-reactive
mode, and TCP/UDP remote-LED (`LEDRemote`) all present.

Managed→native bridge (ImplMap table, dnfile): `_SetType` is P/Invoked from
`MSILedDll.dll` with **cdecl** — matching Ghidra's
`bool __cdecl _SetType(char, char, char, char)`. Sibling imports pin the
rest of the design: `Out32`/`Inp32`/`DlPort*` from `inpout32.dll` (Super-IO),
`NDA_Get*`/`ADL_Get*` from `GamingApp\Lib\{NDA,ADL}.dll` (GPU presence
detection for VGA-LED paths), `WTSRegisterSessionNotification` from
`WtsApi32.dll` (session lock → S3 LED behavior).

Linux mapping: match `2c42:1205` via udev/hidraw scan, `write()` the same
33-byte reports (plus preamble + init handshake), udev rule for non-root
access. No kernel driver needed for the HID path. Super-IO paths need
root port-IO or an `nct6775`-class driver instead.

## 13. Fan / Super-IO path (OCFanKnobLibrary, verified by metadata + strings)

`OCFanKnobLibrary` v0.0.1.11 (102 types, 597 methods) splits into CPU / Fan /
GPU managers plus knob handling:
- Fan read: `GetFanRpmByFanIndex`, `GetFanPwmRpmByFanIndex`,
  `GetFanTemperatureByFanIndex`/`ByTemperatureSourceIndex`, `UpdateTemperature`,
  `GetFanStatus`; write: `SetDefinedFanCurve`, `ApplyFanCurvePointList`,
  `SetSmartFanData`, `set_FanDuty`, `ApplyKnobMode`; persistence round-trips
  through registry (`Get/SetFanCurveToRegistry`) and XML
  (`WriteCurrentModelFanConfigToXml`); gates `get_IsFanAdjustable`,
  `get_IsCpuFanSupported`/`get_IsSystemFanSupported`.
- Chip drivers behind `IIOController`: **`IOControllerNCT6685D`** and
  **`IOControllerNCT6795D`** (+ `IOControllerSmartFanData`). The physical
  knob button is GPIO on the 6685D — the 6795D string table states it
  "does not define hardware button". Base address via
  `GetHardwareMonitorBaseAddress` over Super-IO index/data ports.
- Native bridge: `inpout32.dll` (`Inp32`/`Out32`, `DlPortRead/WritePortUshort`,
  plus `MapPhysToLin` physical-memory mapping) and 21 `nvapihelper.dll`
  imports for the GPU side. CPU OC goes through Intel XTU service classes
  (`XtuService`, `ApplyCpuSetting`); power plans via `PowerPlanUtility`.
- `PortIOLibrary` v0.0.0.1 = `IOUtility` + `SMbusUtility` (SMBus for VGA).
- `WMIHookFnLib` v0.0.1.7 is **hotkeys, not sensors**: Backlight/Webcam/
  Wireless/Volume/Microphone/OneKey/SuperCharger hooks, `WMI_EVENT_Init_Listen`,
  log `\MSI\WMIHookFnLog.txt`, settings `Software\MSI\WMIHookBtnFn`.
- RE gap (no mono/IL toolchain on this machine): exact Super-IO register
  sequences inside the `IOControllerNCT*` IL bodies. Not a blocker: Linux
  covers both chips with the in-kernel `nct6775` driver (`nct6775.ko.zst`
  present in this machine's 7.2.9 kernel) — binding still to validate
  (`modprobe nct6775`, currently no fan inputs in hwmon, module unloaded).

## 14. overlay.bin — resolved: InstallShield SFX overlay, nothing hidden

`gaming_center_extracted/overlay.bin` (79,152,752 bytes, header
`InstallShield\0` + `ISSetup.dll`) is the payload section of
`setup(x64).exe` (79,763,656 bytes); the 610,904-byte difference is the SFX
stub. Signature scan: no `MSCF`/ZIP containers; MZ PEs are the setup
prerequisites; only referenced names are `instmsia.exe`, `instmsiw.exe`,
`ISSetup.dll`, `Gaming Center(x64).msi`. Everything of value was already
extracted (`setup(x64)_u/` + `extracted/`). No firmware or extra payloads —
closed, no further action.

## 15. mesioctrl.exe — Super-IO LED controller (IL-disassembled via dncil)

`meSIOCtrl` v0.0.1.32 (72 types, 320 methods; PDB path confirms it is the
`LEDBar\LEDBarController` project). Namespace `LEDBarController` (+Helper).
- Modes: `StartBreathMode`, `StartGradientColorMode`, `StartAudioMode`
  (+`Renesas` variant), `StartCPUTempMode` (temp-reactive), `TurnOffLED`,
  `DynamicSetColor`, `ApplyLEDColor`, `SetHDDLEDStatus`, tab modes
  `LedSwTab`/`MCULED`/`NonLedSwTab`.
- HID self-contained: P/Invokes `hid.dll`/`setupapi.dll` directly, matches
  device paths by `vid_XXXX&pid_YYYY` substrings + "MSI LED Bar Controller".
- **Supported-device list** (static `SupportDevList`, built in `.cctor` from
  `#US` pairs, ctor assigns first→VID, second→PID): **`VID 0bb4 / PID 2c87`**
  and **`VID 2833 / PID 0031`** (IL-verified via dncil + dnfile token
  resolution; neither device present on the MS-B908 here, so live
  cross-check is pending).
- Needs elevation: `IsAdmin` / `RestartElevated` (driver IO requires UAC).
- Audio-reactive path = full WASAPI peak metering; power path hooks
  `SystemEvents_PowerModeChanged` (S3); CLI-launchable (`ParseArgument`).
- `LEDBarLibrary` `#US` extras: LED-supported boards
  B090–B910 (incl. **B908** = this machine) + GPU IDs `10DE` (NVIDIA),
  `1002`/`7971`/`7996`/`7998` (AMD) for VGA-LED detection.
- Tooling note: IL bodies are now readable without mono — `dncil` 1.0.2
  (already in the GhidraMCP venv) + dnfile token resolution
  (`/tmp/il_dis.py`, `/tmp/il_dump.py`). This unblocks IL-level RE generally.

## 16. MysticLight handoff + LEDRemote (closed, out of scope)

- Gaming Center ↔ MysticLight linkage is **UI tour only**: all `MysticLight*`
  references in `gamingcenter.exe` are introduction images/icons
  (`CtrlIntroduction.Control.MysticLightIntro`, tour PNGs). Runtime
  coordination is a single mutex, `MSINEONLEDControllerRunningFlag` (don't
  fight MysticLight's controller). No shared protocol.
- `MysticLight_2.0.0.53.exe` is a **native** x86 app (not .NET) — its own RE
  project; motherboard-RGB class hardware is already served on Linux by
  OpenRGB. Not pursued.
- `LEDRemote` (phone/remote control channel): TCP server port **`8060`**
  (`ldc.i4 8060` in `Start`), UDP client alongside. Security note for any
  reimplementation: it opens a LAN listener; the Linux port should bind
  loopback-only or require explicit opt-in.
- SuperCharger/LightSensor/EarphoneSwitch: WMI-lib toggles only (USB fast
  charge works via BIOS on Linux; ambient-light sensor has no Gaming Center
  logic worth porting). Closed without further digging.

## 17. Nuvoton Super-IO LED registers (IL-verified — the B908 path)

On Super-IO boards (this machine's design) LEDs are **not USB**: `NuvotonLED`
drives NCT6685D-class chips through raw port IO (`0xA00`/`0xA01`/`0xA02`).
Access pattern (from `EnableSWControl`, `SetS3Mode`, `SetColor` IL):
`W(0xA00,0xFF)` → `W(0xA00,8)` bank-select, `W(0xA01,reg)`,
`R/W(0xA02,val)` with read-modify-write (`AND 239` clr bit4, `OR 8`/`AND 247`
bit3), restore `W(0xA00,0xFF)`. All under an `LEDMutex`.
`SetColor(R,G,B)` register map (**corrected 2026-10-16 — the earlier
0x12–0x17 map belongs to the sibling `NuvotonLED_B906`, row 61; this board
is type 1 → base `NuvotonLED`, rows 44–54**): R→`0x02`, G→`0x03`, B→`0x04`
(proven by `SetColor #46`, `GetColor #47`, `LEDoff #54` which zeroes 2,3,4
plus `AND 104` on reg 0; `SetDualColor #48` is flag-only). Single color
output — no second zone on this class. `GetColor` returns White when the
regs read all-zero. HDD activity LED: `HDDLEDUtil.SetHDDLEDEnable`
(row 10) writes bank-8 reg `0x22` = `0` (on) / `128` (off, bit 7 =
disable) — vendor UI inverted identically (`BtnHDDLEDOn_Click` passes 0,
`Off` passes 1). Port: `set_hdd_led`, CLI `led hdd --on/--off`, GUI
HDD on/off buttons.
Sibling paths: Renesas = SMBus device `0x52`, regs `0xE0–0xE4`
(`WriteByte(82,…)`); third chip family = SMBus regs
`0x80/0x81/0x88/0x89/0x8A`, off-cmd reg `0x9F`; effect timings 12/1195/4757.
Linux mapping for B908-class boards: root port-IO (`ioperm` + `outb`/`inb`
on `0xA00–0xA02`, safe read-probe first), gated by model match + WriteGate;
conflicts with `nct6775` driver bind must be handled (driver or raw IO,
never both).
Controller selection proven by IL: `FindLEDType` uppercases the board name
and looks it up in a 15-entry `ModelDictionary` (static `.cctor #140`):
`B908 → 1`, and `newInstance #141` switches type 1 to `NuvotonLED..ctor`
(`0x6000037`; type 2 adds `SetDualColor`, type 5 → `NuvotonLED_B906` +
`CheckDefaultColor`, types 3/4 → null). Sibling ctors resolved by dnfile:
`MCULED` (`0x600002b`), `FinTek` (`0x6000019`), `RenesasLED` (`0x6000053`).
Live-read anomaly (2026-10-16, MS-B908, lights physically ON): bank-8 regs
`0x10–0x1F` all read `0x00` via the exact vendor sequence, no `nct6775`
bound. Bank 6 holds capability flags only (regs 4/5/6 = SW_TAB support,
reg 30 = default-color flag) — no live state there either. Write test #1:
`EnableSWControl` + `SetColor(64,0,0)` wrote and read back correctly
(regs `0x12,0x15 = 0x40`) but lights went OFF — the block took SW ownership
(firmware lighting dropped) without driving output. Root cause: missing
output-enable. `SetS3Mode #45` RMWs bank-8 reg 0 with `OR 8` (bool true) /
`AND 247` (false) → bit 3 = SW output enable; `SWControl_SwitchMode #51`
selects effect modes via `(reg0 AND 232) OR 128/129/130`. Port `set_zones`
now runs enable + output-on before colors; rollback value `0x00` is
known-safe (the already-observed state). Runtime on/off (corrected 2026-10-20 — the reg0 read-back experiment,
order fixed live 2026-11-01):
`LEDoff #54` is the UI's runtime off — zero color regs 2,3,4 and mask reg 0
with `AND 104` (0x68: drop bit 7 engine-enable + mode bits, keep bit 3).
Live proof: reg0 toggled `0xaa ↔ 0xa2` with correct read-backs while the
LEDs kept visibly breathing — bit 3 alone is *not* the runtime power gate
(its `SetS3Mode` name points at S3-sleep behavior). Order matters: masking
reg 0 first in one batched bank-select left colors at `FF,00,00` with lights
still on (2026-11-01); enable SW control → zero `0x02–0x04` via the proven
per-reg sequence → mask reg 0 last round-trips to `00,00,00` with lights out.
Port: CLI `led off` = vendor `LEDoff` (stashes color+mode in
`~/.cache/msi-gc/led-state` first, fails closed with `led off incomplete`
unless the read-back shows `0,0,0`),
`led on` = restores the stash via the `SetColor` sequence with
`verify_colors_match` (else bit-3 fallback); GUI/tray "on" re-applies the last color+mode, "off" runs
`led off`; `output_on`/`output_off` stay as the low-level S3 bit pair.
Write test #3 (correct regs): `SetColor` white to `0x02–0x04`, mode 0 →
**static white bars — full color control confirmed** on the B908. Known
quirk: full-duty white skews faintly purple (R+B dies overpower green;
a 9% R/B trim made no visible difference — diffuser/perception, left as
calibration note, not a bug). Effect map (observed): mode 0 = static,
mode 1 = rainbow cycle, mode 2 = breathing (fixed firmware red, ignores
SW color regs).

## 18. Fan tach/PWM map + embedded OpenHardwareMonitor (live-verified)

- `gamingcenter.exe` embeds **OpenHardwareMonitor** (`LPCIO`, `ISuperIO`,
  `IT87XX`, `NCT677X` rows 427–442, `W836XX`, `LMSensors`, `Heatmaster`).
  Its detector (`DetectWinbondFintek #416`) has **no case for ID high
  `0xC7`** — our chip answers `cfg 0x4E id 0xC73A` (via new `fan detect`),
  newer than the embedded OHM snapshot → vendor drives NCT6685D purely
  through `OCFanKnobLibrary.IOControllerNCT6685D` hardcoded regs.
- Tach (both implementations agree): bank 1, `count = (reg[0x40+2i] << 8) |
  reg[0x41+2i]`, 8 channels, with a dummy `W(index,0xFF)` between the two
  reads (`GetFanRpmByFanIndex` row 274). RPM = `1_350_000 / count`
  (Nuvoton tach clock; count 0 → stopped). PWM duty read: bank 1 reg
  `0x60+i`, percent = `pwm / 2.55` (OHM `Update #441`).
- Live (`fan tach`, 2026-10-16): **fan1 count=839 → 1609 RPM @ 20%**,
  fan0 60% PWM with 0 tach (empty header or 3-pin), rest idle. Cross-check:
  B908 Gaming curve says 50 °C → 20% — firmware is running the Gaming curve.
- Driver situation: `nct6775` = wrong family; `nct6683` loads but binds to
  nothing (chip too new). No kernel path — Super-IO direct is the way.
- Writes (NOT yet done): `SetControl #435` = mode-reg→0 (manual) +
  command-reg→duty under ISA mutex, with save/restore (`#433/#434`);
  curve programming via `SetSmartFanData`/`ApplyKnobMode` (weight matrices,
  temp sources — cooling-critical, needs careful RE + snapshot testing).
- Bank landscapes, live (2026-10-16, read-only dumps): bank 1 temps at
  even regs `0x00–0x06` (48/44/40/48 °C) and `0x20–0x30`, tach `0x40+2i`,
  PWM `0x60+i` (153/51 = 60%/20%), misc control-ish regs `0x68–0x7F`
  (`6b 00 69 00 00 15 e0 d5 80 00 00 00 10 00 00 00 00 00 ff 01 01 00 00 03`);
  bank 9 (SmartFan tables) mostly zero with `0xC0` in `0x00–0x04` —
  matches the `W(reg,192)` in `SetSmartFanData`, i.e. firmware-programmed.
- `SetSmartFanData` (row 276, 697 insns) programs banks 9–12: bank 10
  read + `W(?,128)`, bank 12 reg 248 read, bank 11 loop bounds 24,
  bank 9 `W(?,224)` + per-point writes at `0x40/0xA0/0xB0`, bank 10
  read + `W(?,192)`. Full curve-compiler mapping (TreIndex/weights/
  control indices → table bytes) still open — next RE unit.
- TRIGGER ENVELOPE (proven live 2026-10-16): table writes outside
  begin (`W(bank10,reg1,128)` + poll) / commit (`W(bank10,reg1,192)` +
  polls) are silently IGNORED by the chip — first `fan restore`
  (raw writes, no envelope) reported ok but changed nothing; with the
  envelope, restore round-trips exactly (firmware → Gaming → firmware,
  readback-verified). Port: `smartfan_begin/commit/program/restore`.
- SPEED AUTHORITY OPEN (2026-10-16): tables program + evaluate correctly
  (output reg tracks temp/curve), BUT the fan1 rotor is insensitive to
  commanded duty at idle (20%→10% → same 1591 RPM), and under full CPU
  load the rotor SLOWED (1609→1000 RPM, audibly quieter) while commanded
  duty ROSE (20%→35%) — i.e. speed is independent of SmartFan tables
  (DC-fixed? EC-driven? PSU droop under load?). Sticky-output also
  observed (output refreshes on temp movement, not continuously).
  Next: confirm whether vendor Gaming Center audibly changes this fan
  on this board; if yes, find the extra mechanism (mode/polarity regs?).
- RPM FORMULA DISPUTE (2026-10-16, unresolved): `1350000/count` gives
  sane idle (1607) but implies the fan slowed under rising duty
  (unphysical). Alternative `RPM ≈ count` fits ALL observations (840
  idle-quiet → 2424 loud, monotonic with temp/PWM, matches OHM storing
  raw count as Value and minFanRPM filtering small counts as stopped).
  NO count→RPM conversion exists anywhere in vendor IL (ocfan, exe,
  UI DLL all pass/store raw counts). Decisive test pending: BIOS
  hardware-monitor RPM at idle (≈840 ⇒ count=RPM; ≈1600 ⇒ 1350000/N).
- `fan apply` (Gaming, ci=1): table readback matched, tach steady
  (~1600 RPM), temps stable. Backups at `/root/.cache/msi-gc/
  smartfan-slotN.bak` (sudo sets HOME=/root). `fan restore` verified
  with post-write readback match (lesson: never report ok without it).

## 11. Open items / risks
- `overlay.bin` (79 MB) still unidentified — likely bundled firmware/installer payload; needs binwalk/signature scan
- `msi-ec` module may not cover this laptop generation — verify EC offsets before writing fan driver
- `nahimicapi.dll` is x64 while exe is x86 — confirm IPC mechanism before reimplementing
- MysticLight exe/zip is a separate app (RGB only) — deprioritize vs Gaming Center core

// SPDX-License-Identifier: MIT
//! Nuvoton Super-IO LED access for B908-class boards
//! (from archived RE notes).
//!
//! Protocol (as `NuvotonLED` executes it): bank-select `W(0xA00,0xFF)` then
//! `W(0xA00,8)`, `W(0xA01,reg)`, `R/W(0xA02,val)`, restore `W(0xA00,0xFF)`.
//! Zone RGB registers: R→`0x12`,`0x15`; G→`0x13`,`0x16`; B→`0x14`,`0x17`.
//!
//! Transport is `/dev/port` (root-only, enforced by the OS). Reads never
//! mutate. Writes additionally require [`WriteGate`] approval.

use msi_gc_core::safety::{SafetyError, WriteGate};
use std::fs::File;
use std::io::{Read, Seek, SeekFrom, Write};
use std::os::unix::io::AsRawFd;
use std::path::{Path, PathBuf};
use thiserror::Error;

/// RAII lock guard for cross-process hardware port access synchronization.
#[derive(Debug)]
pub struct HardwareLock {
    file: std::fs::File,
}

impl HardwareLock {
    /// Acquire an exclusive lock on the hardware lock file.
    /// Checks `MSI_GC_LOCK_FILE` environment variable first, then tries
    /// `/run/lock/msi-gc-superio.lock`, falling back to `/tmp/msi-gc-superio.lock`.
    pub fn acquire() -> std::io::Result<Self> {
        let env_path = std::env::var_os("MSI_GC_LOCK_FILE").map(PathBuf::from);
        let candidate_paths: Vec<PathBuf> = if let Some(p) = env_path {
            vec![p]
        } else {
            vec![
                PathBuf::from("/run/lock/msi-gc-superio.lock"),
                PathBuf::from("/tmp/msi-gc-superio.lock"),
            ]
        };

        let mut last_err = None;
        for path in &candidate_paths {
            match std::fs::OpenOptions::new()
                .read(true)
                .write(true)
                .create(true)
                .truncate(false)
                .open(path)
            {
                Ok(file) => {
                    use std::os::unix::fs::PermissionsExt;
                    let _ = file.set_permissions(std::fs::Permissions::from_mode(0o666));

                    let fd = file.as_raw_fd();
                    let ret = unsafe { libc::flock(fd, libc::LOCK_EX) };
                    if ret != 0 {
                        return Err(std::io::Error::last_os_error());
                    }
                    return Ok(HardwareLock { file });
                }
                Err(e) => {
                    last_err = Some(e);
                }
            }
        }
        Err(last_err.unwrap_or_else(|| std::io::Error::other("unable to acquire hardware lock")))
    }
}

impl Drop for HardwareLock {
    fn drop(&mut self) {
        let fd = self.file.as_raw_fd();
        let _ = unsafe { libc::flock(fd, libc::LOCK_UN) };
    }
}

/// Super-IO chip identity from config space (read-only detect).
#[derive(Debug, PartialEq, Eq)]
pub struct SioChip {
    /// Config port probed (`0x2E` or `0x4E`).
    pub cfg_port: u16,
    /// ID high byte (index `0x20`).
    pub id_high: u8,
    /// ID low byte (index `0x21`).
    pub id_low: u8,
}

impl SioChip {
    pub fn id(&self) -> u16 {
        ((self.id_high as u16) << 8) | self.id_low as u16
    }
}

/// Standard Nuvoton config-mode key.
const CFG_ENTER: u8 = 0x87;
/// Standard config-mode exit.
const CFG_EXIT: u8 = 0xAA;

/// Super-IO index/data ports used by the LED controller.
pub const PORT_SELECT: u64 = 0xA00;
/// Register index port.
pub const PORT_INDEX: u64 = 0xA01;
/// Register data port.
pub const PORT_DATA: u64 = 0xA02;

/// Zone color registers for the base `NuvotonLED` (B908-class):
/// R→`0x02`, G→`0x03`, B→`0x04` (single color output; `SetColor`/`GetColor`
/// touch exactly these. The `0x12–0x17` two-zone map belongs to the sibling
/// `NuvotonLED_B906` and does not apply here.)
pub const COLOR_REGS: (u8, u8, u8) = (0x02, 0x03, 0x04);

/// RGB triple.
pub type Rgb = (u8, u8, u8);

/// Map three raw register values `[0x02,0x03,0x04]` to an RGB color.
pub fn color_from_regs(regs: &[u8; 3]) -> Rgb {
    (regs[0], regs[1], regs[2])
}

/// Hardware-authoritative Super-IO LED status (bank 8 regs 0x00, 0x02–0x04, 0x22).
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SioLedStatus {
    /// Bit 7 of reg 0x00 (`0x80`): engine active.
    pub engine_enabled: bool,
    /// Bit 4 of reg 0x00 (`0x10`): 0 = software control engaged.
    pub sw_control: bool,
    /// Bit 3 of reg 0x00 (`0x08`): output enabled.
    pub output_enabled: bool,
    /// Bits 0-1 of reg 0x00: effect mode (0=Static, 1=Rainbow, 2=Breathing).
    pub mode: u8,
    /// Color registers 0x02, 0x03, 0x04.
    pub color: Rgb,
    /// Bit 7 of reg 0x22: 0 = HDD activity LED enabled, 0x80/128 = disabled.
    pub hdd_led_enabled: bool,
    /// Raw register 0x00 value.
    pub reg0: u8,
    /// Raw register 0x22 value.
    pub reg22: u8,
}

impl SioLedStatus {
    /// RGB is considered ON if the hardware engine is enabled and color is non-zero.
    pub fn is_rgb_on(&self) -> bool {
        self.engine_enabled && self.color != (0, 0, 0)
    }
}

/// Parameters for programming a hardware SmartFan curve slot.
#[derive(Debug, Clone, PartialEq, Eq)]
pub struct SmartFanConfig<'a> {
    pub ci: u8,
    pub temps: &'a [u8],
    pub duties: &'a [u8],
    pub tolerance: u8,
    pub crit_temp: u8,
    pub crit_tol: u8,
}

/// An opened Super-IO port handle (`/dev/port`).
pub struct Sio {
    file: File,
    _lock: Option<HardwareLock>,
}

impl Sio {
    /// Open `/dev/port`. Fails without root (permission denied from the OS).
    /// Acquires an exclusive `HardwareLock` to prevent concurrent cross-process register interleaving.
    pub fn open() -> std::io::Result<Self> {
        let lock = HardwareLock::acquire()?;
        let mut sio = Self::open_path(Path::new("/dev/port"))?;
        sio._lock = Some(lock);
        Ok(sio)
    }

    /// Same as [`open`] with an explicit node (for tests).
    pub fn open_path(node: &Path) -> std::io::Result<Self> {
        let file = std::fs::OpenOptions::new()
            .read(true)
            .write(true)
            .open(node)?;
        Ok(Sio { file, _lock: None })
    }

    fn outb(&mut self, port: u64, val: u8) -> std::io::Result<()> {
        self.file.seek(SeekFrom::Start(port))?;
        self.file.write_all(&[val])
    }

    fn inb(&mut self, port: u64) -> std::io::Result<u8> {
        self.file.seek(SeekFrom::Start(port))?;
        let mut buf = [0u8; 1];
        self.file.read_exact(&mut buf)?;
        Ok(buf[0])
    }

    /// Bank-select sequence for an explicit bank (LED bank is 8, fan bank 1).
    pub fn select_bank(&mut self, bank: u8) -> std::io::Result<()> {
        self.outb(PORT_SELECT, 0xFF)?;
        self.outb(PORT_SELECT, bank)
    }

    /// Bank-select sequence shared by every LED access (bank 8).
    pub fn bank_select(&mut self) -> std::io::Result<()> {
        self.select_bank(8)
    }

    /// Restore the bank-select port (as the vendor code does after access).
    pub fn bank_restore(&mut self) -> std::io::Result<()> {
        self.outb(PORT_SELECT, 0xFF)
    }

    /// Read one bank-8 controller register (LED path).
    pub fn read_reg(&mut self, reg: u8) -> std::io::Result<u8> {
        self.read_bank_reg(8, reg)
    }

    /// Read one register from an explicit bank (non-mutating apart from
    /// index ports).
    pub fn read_bank_reg(&mut self, bank: u8, reg: u8) -> std::io::Result<u8> {
        self.select_bank(bank)?;
        self.outb(PORT_INDEX, reg)?;
        let val = self.inb(PORT_DATA)?;
        self.bank_restore()?;
        Ok(val)
    }

    /// Fan tach bank (vendor `IOControllerNCT6685D.GetFanRpmByFanIndex`).
    pub const FAN_BANK: u8 = 1;
    /// First tach register: `0x40 + 2*index` (8 channels, index 0–7).
    pub const FAN_TACH_BASE: u8 = 0x40;
    /// PWM duty register: `0x60 + index`.
    pub const FAN_PWM_BASE: u8 = 0x60;
    /// Fan channels on this chip.
    pub const FAN_CHANNELS: u8 = 8;

    /// Read a fan tach count, replicating the vendor sequence exactly:
    /// bank 1, read `0x40+2i`, dummy `W(index,0xFF)`, read `0x41+2i`,
    /// count = `(first << 8) | second`. Returns `None` for index > 7
    /// (vendor rejects those before touching hardware).
    pub fn read_fan_count(&mut self, index: u8) -> std::io::Result<Option<u16>> {
        if index >= Self::FAN_CHANNELS {
            return Ok(None);
        }
        self.select_bank(Self::FAN_BANK)?;
        self.outb(PORT_INDEX, Self::FAN_TACH_BASE + 2 * index)?;
        let first = self.inb(PORT_DATA)?;
        self.outb(PORT_INDEX, 0xFF)?;
        self.outb(PORT_INDEX, Self::FAN_TACH_BASE + 2 * index + 1)?;
        let second = self.inb(PORT_DATA)?;
        self.bank_restore()?;
        Ok(Some(((first as u16) << 8) | second as u16))
    }

    /// Read a fan PWM duty byte (bank 1, `0x60+index`). `None` for index > 7.
    pub fn read_fan_pwm(&mut self, index: u8) -> std::io::Result<Option<u8>> {
        if index >= Self::FAN_CHANNELS {
            return Ok(None);
        }
        self.select_bank(Self::FAN_BANK)?;
        self.outb(PORT_INDEX, Self::FAN_PWM_BASE + index)?;
        let val = self.inb(PORT_DATA)?;
        self.bank_restore()?;
        Ok(Some(val))
    }

    /// Write one register in an explicit bank. Requires [`WriteGate`].
    pub fn write_bank_reg(
        &mut self,
        gate: WriteGate,
        bank: u8,
        reg: u8,
        val: u8,
    ) -> Result<(), SioError> {
        gate.check("fan.smartfan.write").map_err(SioError::Safety)?;
        self.select_bank(bank).map_err(SioError::Io)?;
        self.outb(PORT_INDEX, reg).map_err(SioError::Io)?;
        self.outb(PORT_DATA, val).map_err(SioError::Io)?;
        self.bank_restore().map_err(SioError::Io)?;
        Ok(())
    }

    /// SmartFan curve-table stride per control index (bank 11).
    pub const SMARTFAN_STRIDE: u8 = 24;
    /// SmartFan per-control flag reg (bank 9): bit 6 = enabled.
    pub const SMARTFAN_ENABLE_BIT: u8 = 0x40;

    /// Bank-11 temperature register for control `ci`, point `j`.
    pub fn smartfan_temp_reg(ci: u8, j: u8) -> u8 {
        Self::SMARTFAN_STRIDE.wrapping_mul(ci).wrapping_add(j)
    }

    /// Bank-11 duty register for control `ci`, point `j`.
    pub fn smartfan_duty_reg(ci: u8, j: u8) -> u8 {
        Self::SMARTFAN_STRIDE
            .wrapping_mul(ci)
            .wrapping_add(8)
            .wrapping_add(2 * j)
    }

    /// Bank-9 temperature-tolerance register for control `ci`.
    pub fn smartfan_tol_reg(ci: u8) -> u8 {
        224 + ci
    }

    /// Bank-9 critical-temperature register for control `ci`.
    pub fn smartfan_crit_reg(ci: u8) -> u8 {
        160 + ci
    }

    /// Bank-9 critical-tolerance register for control `ci`.
    pub fn smartfan_crit_tol_reg(ci: u8) -> u8 {
        176 + ci
    }

    /// Program one SmartFan control slot, replicating vendor
    /// `SetSmartFanData` order: bank-10 prologue (`W(reg1,128)` + bounded
    /// poll of bank-12 reg 248 bit 6), bank-11 curve tables, bank-9 params
    /// (tolerance, enable bit 6, critical temp/tolerance), bank-10 epilogue
    /// (`W(reg1,192)`) + bounded status poll. Poll results are REPORTED, not
    /// thrown on (live hardware shows different status bits than the vendor
    /// branch expects, yet runs fine). Returns the observed status bits.
    ///
    /// `temps`/`duties` are per-point bytes (duty already in 0–255 chip
    /// scale); at most 8 points (table geometry).
    pub fn smartfan_program(
        &mut self,
        gate: WriteGate,
        cfg: &SmartFanConfig<'_>,
    ) -> Result<SmartFanStatus, SioError> {
        let (ci, temps, duties, tolerance, crit_temp, crit_tol) = (
            cfg.ci,
            cfg.temps,
            cfg.duties,
            cfg.tolerance,
            cfg.crit_temp,
            cfg.crit_tol,
        );
        // Pure validation before gate or IO.
        if temps.len() != duties.len() || temps.is_empty() || temps.len() > 8 {
            return Err(SioError::BadCurve(temps.len(), duties.len()));
        }
        gate.check("fan.smartfan.write").map_err(SioError::Safety)?;
        let ready = self.smartfan_begin(gate)?;
        // Bank-11 curve tables.
        for (j, (&t, &d)) in temps.iter().zip(duties.iter()).enumerate() {
            let j = j as u8;
            self.bank_write(11, Self::smartfan_temp_reg(ci, j), t)
                .map_err(SioError::Io)?;
            self.bank_write(11, Self::smartfan_duty_reg(ci, j), d)
                .map_err(SioError::Io)?;
        }
        // Bank-9 params.
        self.bank_write(9, Self::smartfan_tol_reg(ci), tolerance)
            .map_err(SioError::Io)?;
        self.bank_rmw_or(9, ci, Self::SMARTFAN_ENABLE_BIT)
            .map_err(SioError::Io)?;
        self.bank_write(9, Self::smartfan_crit_reg(ci), crit_temp)
            .map_err(SioError::Io)?;
        self.bank_write(9, Self::smartfan_crit_tol_reg(ci), crit_tol)
            .map_err(SioError::Io)?;
        let mut st = self.smartfan_commit(gate)?;
        st.ready_bit6 = ready;
        Ok(st)
    }

    /// Begin a SmartFan transaction (vendor prologue): bank 10 `W(reg 1,
    /// 128)` + bounded poll of bank-12 reg 248 bit 6. Table writes outside
    /// this envelope are ignored by the chip — every writer must use it.
    pub fn smartfan_begin(&mut self, gate: WriteGate) -> Result<bool, SioError> {
        gate.check("fan.smartfan.write").map_err(SioError::Safety)?;
        self.bank_write(10, 1, 128).map_err(SioError::Io)?;
        self.poll_status(12, 248, 6, false).map_err(SioError::Io)
    }

    /// Commit a SmartFan transaction (vendor epilogue): bank 10 `W(reg 1,
    /// 192)` + bounded polls of bank-12 reg 248 bits 5/4. Reported, not
    /// thrown on.
    pub fn smartfan_commit(&mut self, gate: WriteGate) -> Result<SmartFanStatus, SioError> {
        gate.check("fan.smartfan.write").map_err(SioError::Safety)?;
        self.bank_write(10, 1, 192).map_err(SioError::Io)?;
        let s5 = self.poll_status(12, 248, 5, true).map_err(SioError::Io)?;
        let s4 = self.poll_status_bit(12, 248, 4).map_err(SioError::Io)?;
        Ok(SmartFanStatus {
            ready_bit6: false,
            busy_bit5: s5,
            done_bit4: s4,
        })
    }

    /// Raw bank write without gate check (callers must have checked first).
    fn bank_write(&mut self, bank: u8, reg: u8, val: u8) -> std::io::Result<()> {
        self.select_bank(bank)?;
        self.outb(PORT_INDEX, reg)?;
        self.outb(PORT_DATA, val)?;
        self.bank_restore()?;
        Ok(())
    }

    /// Read-modify-write OR on a bank register (no gate check; see above).
    fn bank_rmw_or(&mut self, bank: u8, reg: u8, mask: u8) -> std::io::Result<()> {
        self.select_bank(bank)?;
        self.outb(PORT_INDEX, reg)?;
        let val = self.inb(PORT_DATA)?;
        self.outb(PORT_DATA, val | mask)?;
        self.bank_restore()?;
        Ok(())
    }

    /// Bounded status poll: up to 3 tries × 200 ms waiting for `bit` of
    /// bank-12-style status reg to equal `want`. Returns the final bit value.
    /// (Vendor throws on mismatch; we report — live hardware disagrees with
    /// the vendor branch yet runs fine.)
    fn poll_status(&mut self, bank: u8, reg: u8, bit: u8, want: bool) -> std::io::Result<bool> {
        let mut val = false;
        for _ in 0..3 {
            std::thread::sleep(std::time::Duration::from_millis(200));
            val = self.poll_status_bit(bank, reg, bit)?;
            if val == want {
                break;
            }
        }
        Ok(val)
    }

    fn poll_status_bit(&mut self, bank: u8, reg: u8, bit: u8) -> std::io::Result<bool> {
        self.select_bank(bank)?;
        self.outb(PORT_INDEX, reg)?;
        let val = self.inb(PORT_DATA)?;
        self.bank_restore()?;
        Ok(val & (1 << bit) != 0)
    }

    /// Snapshot one SmartFan control slot (bank-11 table window + bank-9
    /// params + bank-10 reg 1) for failsafe restore. Read-only.
    pub fn smartfan_snapshot(&mut self, ci: u8) -> std::io::Result<SmartFanSlot> {
        let mut table = Vec::new();
        for j in 0..Self::SMARTFAN_STRIDE {
            table.push(
                self.read_bank_reg(11, Self::SMARTFAN_STRIDE.wrapping_mul(ci).wrapping_add(j))?,
            );
        }
        Ok(SmartFanSlot {
            ci,
            table,
            flag: self.read_bank_reg(9, ci)?,
            tolerance: self.read_bank_reg(9, Self::smartfan_tol_reg(ci))?,
            crit_temp: self.read_bank_reg(9, Self::smartfan_crit_reg(ci))?,
            crit_tol: self.read_bank_reg(9, Self::smartfan_crit_tol_reg(ci))?,
        })
    }

    /// Restore a snapshot (curve tables + params) inside the same trigger
    /// envelope the vendor uses — table writes outside it are ignored.
    pub fn smartfan_restore(
        &mut self,
        gate: WriteGate,
        snap: &SmartFanSlot,
    ) -> Result<SmartFanStatus, SioError> {
        gate.check("fan.smartfan.write").map_err(SioError::Safety)?;
        let ready = self.smartfan_begin(gate)?;
        for (j, &t) in snap.table.iter().enumerate() {
            self.bank_write(
                11,
                Self::SMARTFAN_STRIDE
                    .wrapping_mul(snap.ci)
                    .wrapping_add(j as u8),
                t,
            )
            .map_err(SioError::Io)?;
        }
        // Duty window lives inside the same stride at +8+2j; the snapshot
        // `table` covers the whole 24-byte stride, so one pass restores both.
        self.bank_write(9, Self::smartfan_tol_reg(snap.ci), snap.tolerance)
            .map_err(SioError::Io)?;
        self.bank_write(9, snap.ci, snap.flag)
            .map_err(SioError::Io)?;
        self.bank_write(9, Self::smartfan_crit_reg(snap.ci), snap.crit_temp)
            .map_err(SioError::Io)?;
        self.bank_write(9, Self::smartfan_crit_tol_reg(snap.ci), snap.crit_tol)
            .map_err(SioError::Io)?;
        let mut st = self.smartfan_commit(gate)?;
        st.ready_bit6 = ready;
        Ok(st)
    }

    /// Probe standard Super-IO config ports (`0x2E`, `0x4E`) for chip IDs.
    /// Enter-key + ID reads + exit-key only; leaves no state behind.
    /// (Same class of access as `led probe`: index-port writes, never data.)
    pub fn detect_chips(&mut self) -> std::io::Result<Vec<SioChip>> {
        let mut out = Vec::new();
        for &cfg in &[0x2Eu64, 0x4Eu64] {
            // Enter config mode (harmless if no Nuvoton SIO answers here).
            self.outb(cfg, CFG_ENTER)?;
            self.outb(cfg, CFG_ENTER)?;
            let high = self.cfg_read(cfg, 0x20)?;
            let low = self.cfg_read(cfg, 0x21)?;
            self.outb(cfg, CFG_EXIT)?;
            // 0xFF/0xFF = floating bus (nothing there); 0x00/0x00 = unlikely ID.
            if (high, low) != (0xFF, 0xFF) && (high, low) != (0x00, 0x00) {
                out.push(SioChip {
                    cfg_port: cfg as u16,
                    id_high: high,
                    id_low: low,
                });
            }
        }
        Ok(out)
    }

    fn cfg_read(&mut self, cfg: u64, index: u8) -> std::io::Result<u8> {
        self.outb(cfg, index)?;
        self.inb(cfg + 1)
    }

    /// Write one controller register. Requires [`WriteGate`] approval.
    pub fn write_reg(&mut self, gate: WriteGate, reg: u8, val: u8) -> Result<(), SioError> {
        gate.check("led.superio.write").map_err(SioError::Safety)?;
        self.bank_select()?;
        self.outb(PORT_INDEX, reg).map_err(SioError::Io)?;
        self.outb(PORT_DATA, val).map_err(SioError::Io)?;
        self.bank_restore().map_err(SioError::Io)?;
        Ok(())
    }

    /// Vendor `HDDLEDUtil.SetHDDLEDEnable` (row 10): bank 8, index reg
    /// `0x22`, data `0` (on) or `128` (off, bit 7 = disable). The vendor UI
    /// is inverted the same way: `BtnHDDLEDOn_Click` passes 0,
    /// `BtnHDDLEDOff_Click` passes 1.
    pub fn set_hdd_led(&mut self, gate: WriteGate, on: bool) -> Result<(), SioError> {
        gate.check("led.superio.write").map_err(SioError::Safety)?;
        self.bank_select().map_err(SioError::Io)?;
        self.outb(PORT_INDEX, 0x22).map_err(SioError::Io)?;
        self.outb(PORT_DATA, if on { 0 } else { 128 })
            .map_err(SioError::Io)?;
        self.bank_restore().map_err(SioError::Io)?;
        Ok(())
    }

    /// Vendor `EnableSWControl`: bank 8, index reg 0, read-modify-write
    /// clearing bit 4 (`AND 0xEF`). The vendor runs this before any color
    /// write; without it the color latches may not take.
    pub fn enable_sw_control(&mut self, gate: WriteGate) -> Result<(), SioError> {
        gate.check("led.superio.write").map_err(SioError::Safety)?;
        self.bank_select()?;
        self.outb(PORT_INDEX, 0).map_err(SioError::Io)?;
        let val = self.inb(PORT_DATA).map_err(SioError::Io)?;
        self.outb(PORT_DATA, sw_control_cleared(val))
            .map_err(SioError::Io)?;
        self.bank_restore().map_err(SioError::Io)?;
        Ok(())
    }

    /// Read the current color (vendor `GetColor`: regs 2,3,4).
    pub fn read_color(&mut self) -> std::io::Result<Rgb> {
        let mut regs = [0u8; 3];
        for (i, reg) in [COLOR_REGS.0, COLOR_REGS.1, COLOR_REGS.2]
            .into_iter()
            .enumerate()
        {
            regs[i] = self.read_reg(reg)?;
        }
        Ok(color_from_regs(&regs))
    }

    /// Read full LED status from hardware registers (bank 8 regs 0x00, 0x02–0x04, 0x22).
    /// Read-only probe; does not mutate hardware state.
    pub fn read_led_status(&mut self) -> std::io::Result<SioLedStatus> {
        let reg0 = self.read_reg(0)?;
        let color = self.read_color()?;
        let reg22 = self.read_reg(0x22)?;

        let engine_enabled = (reg0 & 0x80) != 0;
        let sw_control = (reg0 & 0x10) == 0;
        let output_enabled = (reg0 & 0x08) != 0;
        let mode = reg0 & 0x03;
        let hdd_led_enabled = (reg22 & 0x80) == 0;

        Ok(SioLedStatus {
            engine_enabled,
            sw_control,
            output_enabled,
            mode,
            color,
            hdd_led_enabled,
            reg0,
            reg22,
        })
    }

    /// Set bit 3 of bank-8 reg 0 (vendor `SetS3Mode(true)` output-enable
    /// half). Read-modify-write, preserves all other bits — and clears bit 4
    /// in the same write so the output takes effect even when the firmware
    /// (or the last warm boot) still owns the LED block: without software
    /// control active, the output bit is ignored by the hardware engine.
    pub fn output_on(&mut self, gate: WriteGate) -> Result<(), SioError> {
        gate.check("led.superio.write").map_err(SioError::Safety)?;
        self.bank_select()?;
        self.outb(PORT_INDEX, 0).map_err(SioError::Io)?;
        let val = self.inb(PORT_DATA).map_err(SioError::Io)?;
        self.outb(PORT_DATA, sw_output_enabled(sw_control_cleared(val)))
            .map_err(SioError::Io)?;
        self.bank_restore().map_err(SioError::Io)?;
        Ok(())
    }

    /// Clear bit 3 of bank-8 reg 0 — the inverse of `output_on` (vendor
    /// `SetS3Mode(false)` heading). Read-modify-write, preserves all other
    /// bits, so `output_on` afterwards brings the same effect/color back.
    /// Clears bit 4 in the same write for the same reason as `output_on`:
    /// with the firmware owning the block, the output bit would be ignored.
    pub fn output_off(&mut self, gate: WriteGate) -> Result<(), SioError> {
        gate.check("led.superio.write").map_err(SioError::Safety)?;
        self.bank_select()?;
        self.outb(PORT_INDEX, 0).map_err(SioError::Io)?;
        let val = self.inb(PORT_DATA).map_err(SioError::Io)?;
        self.outb(PORT_DATA, sw_output_disabled(sw_control_cleared(val)))
            .map_err(SioError::Io)?;
        self.bank_restore().map_err(SioError::Io)?;
        Ok(())
    }

    /// Vendor `LEDoff #54` — the UI's runtime "lights off": zero the color
    /// regs (2,3,4) and mask reg 0 with `AND 104` (0x68), clearing bit 7
    /// (engine enable) and the mode bits 0–1 while keeping bit 3 (the
    /// `SetS3Mode` pair, which the vendor leaves untouched here) and bits
    /// 5–6; bit 4 stays cleared, so software control remains engaged.
    ///
    /// Order matters (live 2026-11-01: reg0-first left colors at FF,00,00
    /// with lights still on): enable SW control, zero colors via the proven
    /// per-reg sequence, then mask reg 0 last.
    ///
    /// Live evidence (2026-10-20, B908): toggling only bit 3 (reg0 `0xaa ↔
    /// 0xa2`, read-back verified) left the LEDs visibly breathing — bit 3 is
    /// *not* the runtime power gate.
    pub fn led_off(&mut self, gate: WriteGate) -> Result<(), SioError> {
        gate.check("led.superio.write").map_err(SioError::Safety)?;
        self.enable_sw_control(gate)?;
        for reg in [COLOR_REGS.0, COLOR_REGS.1, COLOR_REGS.2] {
            self.write_reg(gate, reg, 0)?;
        }
        self.bank_select().map_err(SioError::Io)?;
        self.outb(PORT_INDEX, 0).map_err(SioError::Io)?;
        let val = self.inb(PORT_DATA).map_err(SioError::Io)?;
        self.outb(PORT_DATA, led_off_masked(val))
            .map_err(SioError::Io)?;
        self.bank_restore().map_err(SioError::Io)?;
        Ok(())
    }

    /// Vendor `SWControl_SwitchMode` (NuvotonLED #51): bank 8, index reg 0,
    /// read-modify-write `(val AND 0xE8) OR (0x80 + mode)`. Bit 7 set, effect
    /// in bits 0–1 (0 = static). The mask also clears bit 4, subsuming the
    /// enable step; bit 3 (output-on) is preserved by the mask.
    pub fn apply_mode(&mut self, gate: WriteGate, mode: u8) -> Result<(), SioError> {
        if mode > 2 {
            return Err(SioError::InvalidMode(mode));
        }
        gate.check("led.superio.write").map_err(SioError::Safety)?;
        self.bank_select()?;
        self.outb(PORT_INDEX, 0).map_err(SioError::Io)?;
        let val = self.inb(PORT_DATA).map_err(SioError::Io)?;
        self.outb(PORT_DATA, sw_mode_selected(val, mode))
            .map_err(SioError::Io)?;
        self.bank_restore().map_err(SioError::Io)?;
        Ok(())
    }

    /// Set the color (vendor `SetColor`: regs 2,3,4). Runs `EnableSWControl`,
    /// output-enable, and `SWControl_SwitchMode(mode)` first, in vendor order.
    pub fn set_color(&mut self, gate: WriteGate, rgb: Rgb, mode: u8) -> Result<(), SioError> {
        if mode > 2 {
            return Err(SioError::InvalidMode(mode));
        }
        self.enable_sw_control(gate)?;
        self.output_on(gate)?;
        self.apply_mode(gate, mode)?;
        for (reg, val) in [COLOR_REGS.0, COLOR_REGS.1, COLOR_REGS.2]
            .into_iter()
            .zip([rgb.0, rgb.1, rgb.2])
        {
            self.write_reg(gate, reg, val)?;
        }
        Ok(())
    }
}

/// Bit operation from vendor `EnableSWControl`: clear bit 4 of bank-8 reg 0.
pub fn sw_control_cleared(val: u8) -> u8 {
    val & 0xEF
}

/// Effect/mode selector from vendor `SWControl_SwitchMode`: keep bits
/// 3,5,6,7, set bit 7, put `mode` (0–2) in bits 0–1.
pub fn sw_mode_selected(val: u8, mode: u8) -> u8 {
    (val & 0xE8) | (0x80 + mode)
}

/// Bit operation from vendor `SetS3Mode(true)`: set bit 3 of bank-8 reg 0
/// (output enable).
pub fn sw_output_enabled(val: u8) -> u8 {
    val | 0x08
}

/// Mask from vendor `LEDoff #54`: reg 0 `AND 104` (0x68) — drop bit 7
/// (engine enable) and the mode bits, keep bit 3 (S3 output) and bits 5–6.
pub fn led_off_masked(val: u8) -> u8 {
    val & 0x68
}

/// Inverse of `sw_output_enabled`: clear bit 3 only (LED output gate off
/// while keeping the effect/color state in reg 0).
pub fn sw_output_disabled(val: u8) -> u8 {
    val & !0x08
}

/// A saved SmartFan control slot (bank-11 24-byte table window + bank-9
/// params + bank-10 trigger reg) for failsafe restore.
#[derive(Debug, PartialEq, Eq)]
pub struct SmartFanSlot {
    pub ci: u8,
    /// Bank-11 bytes `24*ci .. 24*ci+24` (temps and duties).
    pub table: Vec<u8>,
    /// Bank-9 flag reg `ci` (enable bit 6).
    pub flag: u8,
    /// Bank-9 regs `224+ci`, `160+ci`, `176+ci`.
    pub tolerance: u8,
    pub crit_temp: u8,
    pub crit_tol: u8,
}

/// Observed SmartFan status bits after programming (reported, not thrown).
#[derive(Debug, PartialEq, Eq)]
pub struct SmartFanStatus {
    /// Bank-12 reg 248 bit 6 after prologue poll (vendor waits for clear).
    pub ready_bit6: bool,
    /// Bank-12 reg 248 bit 5 after epilogue (vendor: busy, wants clear).
    pub busy_bit5: bool,
    /// Bank-12 reg 248 bit 4 after epilogue (vendor: done, wants set).
    pub done_bit4: bool,
}

/// Super-IO operation failures.
#[derive(Debug, Error)]
pub enum SioError {
    #[error("{0}")]
    Safety(#[from] SafetyError),
    #[error("refused: superio effect mode {0} out of range 0-2")]
    InvalidMode(u8),
    /// Curve point lists must be non-empty, equal-length, ≤ 8 points.
    #[error("refused: smartfan curve needs 1-8 paired points (got {0} temps, {1} duties)")]
    BadCurve(usize, usize),
    #[error("{}", format_sio_io_error(.0))]
    Io(#[from] std::io::Error),
}

fn format_sio_io_error(e: &std::io::Error) -> String {
    if e.kind() == std::io::ErrorKind::PermissionDenied {
        "refused: /dev/port needs root (run as root for hardware access)".to_string()
    } else {
        format!("port io failed: {e}")
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn color_mapping_matches_re() {
        // NuvotonLED SetColor/GetColor: R->0x02, G->0x03, B->0x04.
        assert_eq!(color_from_regs(&[10, 20, 30]), (10, 20, 30));
        assert_eq!(COLOR_REGS, (0x02, 0x03, 0x04));
    }

    #[test]
    fn writes_refused_without_gate_before_touching_hardware() {
        // open_path accepts any file: use a temp regular file as a fake
        // port node, then prove write_reg refuses BEFORE any IO by
        // checking the file is still empty afterwards.
        let mut path = std::env::temp_dir();
        path.push(format!("msi-gc-sio-test-{}", std::process::id()));
        let _ = std::fs::remove_file(&path);
        std::fs::write(&path, []).unwrap();
        let mut sio = Sio::open_path(&path).unwrap();
        let err = sio
            .write_reg(WriteGate::read_only(), 0x12, 0xFF)
            .unwrap_err();
        assert!(matches!(err, SioError::Safety(SafetyError::WritesDisabled)));
        assert_eq!(
            std::fs::read(&path).unwrap().len(),
            0,
            "refused write must not touch IO"
        );
        let _ = std::fs::remove_file(&path);
    }

    #[test]
    fn missing_port_node_is_io_error() {
        let missing = std::path::PathBuf::from(format!("/dev/no-such-port-{}", std::process::id()));
        assert!(Sio::open_path(&missing).is_err());
    }

    #[test]
    fn sw_control_clears_bit4_only() {
        assert_eq!(sw_control_cleared(0xFF), 0xEF);
        assert_eq!(sw_control_cleared(0x00), 0x00);
        assert_eq!(sw_control_cleared(0x10), 0x00);
        assert_eq!(sw_control_cleared(0x0F), 0x0F);
    }

    #[test]
    fn sw_output_sets_bit3_only() {
        assert_eq!(sw_output_enabled(0x00), 0x08);
        assert_eq!(sw_output_enabled(0xEF), 0xEF);
        assert_eq!(sw_output_enabled(0xF0), 0xF8);
    }

    #[test]
    fn sw_output_off_clears_bit3_only() {
        assert_eq!(sw_output_disabled(0x88), 0x80);
        assert_eq!(sw_output_disabled(0x89), 0x81);
        assert_eq!(sw_output_disabled(0xAA), 0xA2);
        assert_eq!(sw_output_disabled(0x00), 0x00);
        assert_eq!(sw_output_disabled(0xFF), 0xF7);
        // round-trip with the on-side
        assert_eq!(sw_output_enabled(sw_output_disabled(0xA2)), 0xAA);
    }

    #[test]
    fn led_off_mask_matches_vendor_and104() {
        // LEDoff #54 keeps bit 3 (S3) + bits 5–6, drops bit 7 + mode bits.
        assert_eq!(led_off_masked(0xAA), 0x28); // breathing stays parked after off
        assert_eq!(led_off_masked(0xA2), 0x20); // live off-state seen 2026-10-20 (bit3 already clear)
        assert_eq!(led_off_masked(0x88), 0x08); // static
        assert_eq!(led_off_masked(0xFF), 0x68);
        assert_eq!(led_off_masked(0x00), 0x00);
    }

    #[test]
    fn chip_id_combines_bytes() {
        let c = SioChip {
            cfg_port: 0x2E,
            id_high: 0xD5,
            id_low: 0x92,
        };
        assert_eq!(c.id(), 0xD592);
    }

    #[test]
    fn sw_mode_select_matches_vendor_mask() {
        // (val AND 232) OR (128+mode); 232 = 0xE8 keeps bits 3,5,6,7.
        assert_eq!(sw_mode_selected(0x08, 0), 0x88);
        assert_eq!(sw_mode_selected(0x00, 0), 0x80);
        assert_eq!(sw_mode_selected(0xFF, 2), 0xEA);
        assert_eq!(sw_mode_selected(0x10, 1), 0x81); // bit4 cleared by mask
    }

    #[test]
    fn hdd_led_refused_without_gate() {
        let mut path = std::env::temp_dir();
        path.push(format!("msi-gc-sio-hdd-{}", std::process::id()));
        let _ = std::fs::remove_file(&path);
        std::fs::write(&path, []).unwrap();
        let mut sio = Sio::open_path(&path).unwrap();
        for on in [true, false] {
            let err = sio.set_hdd_led(WriteGate::read_only(), on).unwrap_err();
            assert!(matches!(err, SioError::Safety(SafetyError::WritesDisabled)));
        }
        assert_eq!(
            std::fs::read(&path).unwrap().len(),
            0,
            "refused hdd write must not touch IO"
        );
        let _ = std::fs::remove_file(&path);
    }

    #[test]
    fn led_output_refused_without_gate() {
        // output_on/output_off must check the WriteGate before any port IO:
        // read-only gate refuses with WritesDisabled, an opened gate under a
        // non-root test user refuses with RequiresRoot — IO stays untouched.
        let mut path = std::env::temp_dir();
        path.push(format!("msi-gc-sio-ledout-{}", std::process::id()));
        let _ = std::fs::remove_file(&path);
        std::fs::write(&path, []).unwrap();
        let mut sio = Sio::open_path(&path).unwrap();
        let ro_err = sio.output_off(WriteGate::read_only()).unwrap_err();
        assert!(matches!(
            ro_err,
            SioError::Safety(SafetyError::WritesDisabled)
        ));
        let ro_err = sio.output_on(WriteGate::read_only()).unwrap_err();
        assert!(matches!(
            ro_err,
            SioError::Safety(SafetyError::WritesDisabled)
        ));
        let ro_err = sio.led_off(WriteGate::read_only()).unwrap_err();
        assert!(matches!(
            ro_err,
            SioError::Safety(SafetyError::WritesDisabled)
        ));
        // Opened gate: RequiresRoot for unprivileged users, Ok() when euid 0
        // (test runs as root) or CAP_SYS_RAWIO file caps are present.
        // Read-only refusals above must never touch IO; an allowed write
        // under privilege may touch it by design.
        let mut allowed = false;
        match sio.output_off(WriteGate::with_writes_allowed(true)) {
            Ok(()) => allowed = true,
            Err(SioError::Safety(SafetyError::RequiresRoot)) => {}
            Err(e) => panic!("unexpected error: {e:?}"),
        }
        match sio.led_off(WriteGate::with_writes_allowed(true)) {
            Ok(()) => allowed = true,
            Err(SioError::Safety(SafetyError::RequiresRoot)) => {}
            Err(e) => panic!("unexpected error: {e:?}"),
        }
        if !allowed {
            assert_eq!(
                std::fs::read(&path).unwrap().len(),
                0,
                "refused led write must not touch IO"
            );
        }
        let _ = std::fs::remove_file(&path);
    }

    #[test]
    fn enable_refused_without_gate_before_touching_hardware() {
        let mut path = std::env::temp_dir();
        path.push(format!("msi-gc-sio-enable-{}", std::process::id()));
        let _ = std::fs::remove_file(&path);
        std::fs::write(&path, []).unwrap();
        let mut sio = Sio::open_path(&path).unwrap();
        let err = sio.enable_sw_control(WriteGate::read_only()).unwrap_err();
        assert!(matches!(err, SioError::Safety(SafetyError::WritesDisabled)));
        assert_eq!(
            std::fs::read(&path).unwrap().len(),
            0,
            "refused enable must not touch IO"
        );
        let _ = std::fs::remove_file(&path);
    }

    #[test]
    fn smartfan_reg_math_matches_vendor() {
        // tempReg = 24*ci + j; dutyReg = 24*ci + 8 + 2j.
        assert_eq!(Sio::smartfan_temp_reg(1, 0), 24);
        assert_eq!(Sio::smartfan_temp_reg(1, 6), 30);
        assert_eq!(Sio::smartfan_duty_reg(1, 0), 32);
        assert_eq!(Sio::smartfan_duty_reg(1, 6), 44);
        assert_eq!(Sio::smartfan_duty_reg(0, 7), 22);
        assert_eq!(Sio::smartfan_tol_reg(1), 225);
        assert_eq!(Sio::smartfan_crit_reg(1), 161);
        assert_eq!(Sio::smartfan_crit_tol_reg(1), 177);
    }

    #[test]
    fn smartfan_rejects_bad_curves_before_gate() {
        let mut path = std::env::temp_dir();
        path.push(format!("msi-gc-sio-sf-{}", std::process::id()));
        let _ = std::fs::remove_file(&path);
        std::fs::write(&path, []).unwrap();
        let mut sio = Sio::open_path(&path).unwrap();
        // Pure validation runs before the gate: BadCurve even read-only.
        let cfg_empty = SmartFanConfig {
            ci: 1,
            temps: &[],
            duties: &[],
            tolerance: 0,
            crit_temp: 95,
            crit_tol: 0,
        };
        let err = sio
            .smartfan_program(WriteGate::read_only(), &cfg_empty)
            .unwrap_err();
        assert!(matches!(err, SioError::BadCurve(0, 0)));
        let cfg_mismatch = SmartFanConfig {
            ci: 1,
            temps: &[50],
            duties: &[51, 52],
            tolerance: 0,
            crit_temp: 95,
            crit_tol: 0,
        };
        let err = sio
            .smartfan_program(WriteGate::read_only(), &cfg_mismatch)
            .unwrap_err();
        assert!(matches!(err, SioError::BadCurve(1, 2)));
        assert_eq!(
            std::fs::read(&path).unwrap().len(),
            0,
            "rejected curve must not touch IO"
        );
        let _ = std::fs::remove_file(&path);
    }

    #[test]
    fn hardware_lock_acquire_and_release() {
        let lock1 = HardwareLock::acquire();
        assert!(lock1.is_ok());
        drop(lock1);
        let lock2 = HardwareLock::acquire();
        assert!(lock2.is_ok());
    }

    #[test]
    fn smartfan_snapshot_reads_fake_port() {
        // Pre-sized fake port file: snapshot is read-only (no gate needed).
        let mut path = std::env::temp_dir();
        path.push(format!("msi-gc-sio-snap-{}", std::process::id()));
        let _ = std::fs::remove_file(&path);
        std::fs::write(&path, vec![0xABu8; 0xC00]).unwrap();
        let mut sio = Sio::open_path(&path).unwrap();
        let snap = sio.smartfan_snapshot(1).unwrap();
        assert_eq!(snap.ci, 1);
        assert_eq!(snap.table.len(), 24);
        assert!(snap.table.iter().all(|&b| b == 0xAB));
        assert_eq!(snap.flag, 0xAB);
        let _ = std::fs::remove_file(&path);
    }

    #[test]
    fn led_status_is_rgb_on_and_hdd_logic() {
        // Engine enabled + non-zero color = ON
        let st1 = SioLedStatus {
            engine_enabled: true,
            sw_control: true,
            output_enabled: true,
            mode: 0,
            color: (64, 0, 0),
            hdd_led_enabled: true,
            reg0: 0xa8,
            reg22: 0x00,
        };
        assert!(st1.is_rgb_on());
        assert!(st1.hdd_led_enabled);

        // Engine disabled + non-zero color = OFF
        let st2 = SioLedStatus {
            engine_enabled: false,
            sw_control: true,
            output_enabled: true,
            mode: 0,
            color: (64, 0, 0),
            hdd_led_enabled: false,
            reg0: 0x28,
            reg22: 0x80,
        };
        assert!(!st2.is_rgb_on());
        assert!(!st2.hdd_led_enabled);

        // Engine enabled + zero color = OFF
        let st3 = SioLedStatus {
            engine_enabled: true,
            sw_control: true,
            output_enabled: true,
            mode: 0,
            color: (0, 0, 0),
            hdd_led_enabled: true,
            reg0: 0x88,
            reg22: 0x00,
        };
        assert!(!st3.is_rgb_on());
        assert!(st3.hdd_led_enabled);

        // Engine disabled + zero color = OFF
        let st4 = SioLedStatus {
            engine_enabled: false,
            sw_control: false,
            output_enabled: false,
            mode: 2,
            color: (0, 0, 0),
            hdd_led_enabled: false,
            reg0: 0x12,
            reg22: 0x80,
        };
        assert!(!st4.is_rgb_on());
        assert!(!st4.hdd_led_enabled);
    }

    #[test]
    fn read_led_status_parses_registers_correctly() {
        // Pre-size fake port file with 0x00 at 0xA02
        let mut path = std::env::temp_dir();
        path.push(format!("msi-gc-sio-led-status-{}", std::process::id()));
        let _ = std::fs::remove_file(&path);
        let mut fake_port = vec![0u8; 0xC00];
        fake_port[0xA02] = 0xA8; // reg0: engine_enabled=true, sw_control=true (bit4=0), output_enabled=true, mode=0
        std::fs::write(&path, fake_port).unwrap();
        let mut sio = Sio::open_path(&path).unwrap();
        let status = sio.read_led_status().unwrap();
        assert_eq!(status.reg0, 0xA8);
        assert!(status.engine_enabled);
        assert!(status.sw_control);
        assert!(status.output_enabled);
        assert_eq!(status.mode, 0);
        assert_eq!(status.color, (0xA8, 0xA8, 0xA8));
        assert!(!status.hdd_led_enabled); // reg22 byte at 0xA02 is 0xA8 -> bit 7 set -> disabled
        let _ = std::fs::remove_file(&path);
    }
}

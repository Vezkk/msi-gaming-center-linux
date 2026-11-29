// SPDX-License-Identifier: MIT
//! MSI LED bar HID protocol, recovered by reverse engineering
//! (archived RE notes).
//!
//! - MCU path (`msileddll.dll`): USB HID `VID 0x2C42 / PID 0x1205`.
//! - Super-IO path (`mesioctrl.exe`): `VID 0x0BB4 / PID 0x2C87` and
//!   `VID 0x2833 / PID 0x0031`.
//! - `_SetType(type, R, G, B)` sends a 32-byte report
//!   `[0,0,0,type,R,G,B,0…]` (colors bitwise-inverted when `type == 2`),
//!   preceded by an 18-byte preamble (`72 0E`, length `0x20`, `"HIDC"`
//!   magic, 14-byte additive checksum), as a 33-byte HID write
//!   (report-ID `0x00` prefix).
//!
//! Every hardware write goes through [`msi_gc_core::safety::WriteGate`].

use msi_gc_core::safety::{SafetyError, WriteGate};
use std::io::Write;
use std::path::{Path, PathBuf};
use thiserror::Error;

/// A known MSI LED controller (RE: msileddll init, mesioctrl SupportDevList).
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct KnownDevice {
    pub vid: u16,
    pub pid: u16,
    pub label: &'static str,
}

/// Controllers recovered so far.
pub const KNOWN_DEVICES: &[KnownDevice] = &[
    KnownDevice {
        vid: 0x2C42,
        pid: 0x1205,
        label: "MCU LED bar (msileddll)",
    },
    KnownDevice {
        vid: 0x0BB4,
        pid: 0x2C87,
        label: "Super-IO LED (mesioctrl #1)",
    },
    KnownDevice {
        vid: 0x2833,
        pid: 0x0031,
        label: "Super-IO LED (mesioctrl #2)",
    },
];

/// A HID LED controller found on this machine.
#[derive(Debug, PartialEq, Eq)]
pub struct HidDevice {
    /// e.g. `/dev/hidraw0`.
    pub node: PathBuf,
    pub vid: u16,
    pub pid: u16,
    /// `HID_NAME`, e.g. `SEMICO USB Keyboard`.
    pub name: String,
}

impl HidDevice {
    /// True when this device is one of [`KNOWN_DEVICES`].
    pub fn is_msi_led(&self) -> bool {
        KNOWN_DEVICES
            .iter()
            .any(|k| k.vid == self.vid && k.pid == self.pid)
    }
}

/// Scan `/sys/class/hidraw` (read-only).
pub fn scan() -> Vec<HidDevice> {
    scan_from(Path::new("/sys/class/hidraw"))
}

/// Same as [`scan`] but rooted at `base` (for tests).
/// Expects `<base>/hidrawN/device/uevent` files with `HID_ID=` and `HID_NAME=`.
pub fn scan_from(base: &Path) -> Vec<HidDevice> {
    let mut out = Vec::new();
    let entries: Vec<_> = std::fs::read_dir(base)
        .map(|rd| rd.filter_map(|e| e.ok()).collect())
        .unwrap_or_default();
    let mut entries = entries;
    entries.sort_by_key(|e| e.file_name());
    for entry in entries {
        let name = entry.file_name().to_string_lossy().into_owned();
        if !name.starts_with("hidraw") {
            continue;
        }
        let uevent = entry.path().join("device").join("uevent");
        let text = match std::fs::read_to_string(&uevent) {
            Ok(t) => t,
            Err(_) => continue,
        };
        let mut vid = None;
        let mut pid = None;
        let mut devname = String::new();
        for line in text.lines() {
            if let Some(rest) = line.strip_prefix("HID_ID=") {
                // format: bus:vid:pid
                let parts: Vec<_> = rest.split(':').collect();
                if parts.len() == 3 {
                    vid = u16::from_str_radix(parts[1].trim_start_matches('0').max("0"), 16).ok();
                    pid = u16::from_str_radix(parts[2].trim_start_matches('0').max("0"), 16).ok();
                }
            } else if let Some(rest) = line.strip_prefix("HID_NAME=") {
                devname = rest.trim().to_string();
            }
        }
        if let (Some(vid), Some(pid)) = (vid, pid) {
            out.push(HidDevice {
                node: PathBuf::from(format!("/dev/{name}")),
                vid,
                pid,
                name: devname,
            });
        }
    }
    out
}

/// Build the 32-byte `_SetType` report: `[0,0,0,type,R,G,B,0…]`.
/// `type == 2` inverts the color bytes (RE: `local = -1 - param`).
pub fn build_report(mode: u8, r: u8, g: u8, b: u8) -> [u8; 32] {
    let mut report = [0u8; 32];
    report[3] = mode;
    if mode == 2 {
        report[4] = !r;
        report[5] = !g;
        report[6] = !b;
    } else {
        report[4] = r;
        report[5] = g;
        report[6] = b;
    }
    report
}

/// Additive 8-bit checksum over bytes (RE: `FUN_004012c4`).
pub fn checksum(data: &[u8]) -> u32 {
    data.iter().fold(0u32, |acc, &b| acc.wrapping_add(b as u32))
}

/// Build the 18-byte send preamble: `72 0E 00 00 00 00 20 00 "HIDC"`
/// plus a 32-bit checksum of the first 14 bytes. Bytes 16–17 read as
/// uninitialized stack in the original; we send zeros (device ignores them —
/// the checksum only covers bytes 0–13).
pub fn build_preamble() -> [u8; 18] {
    let mut p = [0u8; 18];
    p[0] = 0x72;
    p[1] = 0x0E;
    p[6] = 0x20; // report length
    p[8..12].copy_from_slice(b"HIDC");
    let sum = checksum(&p[..14]);
    p[12..16].copy_from_slice(&sum.to_le_bytes());
    p
}

/// HID write payload: report-ID `0x00` prefix + 32-byte report (RE: 0x21-byte
/// `WriteFile` buffer in `FUN_004014a4`).
pub fn build_hid_write(report: &[u8; 32]) -> [u8; 33] {
    let mut out = [0u8; 33];
    out[1..].copy_from_slice(report);
    out
}

/// An opened LED controller. Writes require an open [`WriteGate`].
pub struct LedController {
    gate: WriteGate,
    device: HidDevice,
}

impl LedController {
    pub fn open(gate: WriteGate, device: HidDevice) -> Self {
        LedController { gate, device }
    }

    /// Send a color (`mode`, RGB). Performs preamble + report writes.
    /// NOTE: the post-open init handshake (`0x5555`/`0xAAAA`, RE §12) is not
    /// yet reconstructed — on hardware that requires it this returns the
    /// device error instead of silently succeeding.
    pub fn set_color(&self, mode: u8, r: u8, g: u8, b: u8) -> Result<(), LedError> {
        self.gate.check("led.apply").map_err(LedError::Safety)?;
        let node = std::fs::OpenOptions::new()
            .read(true)
            .write(true)
            .open(&self.device.node)?;
        let mut node = node;
        node.write_all(&build_preamble())?;
        node.write_all(&build_hid_write(&build_report(mode, r, g, b)))?;
        node.flush()?;
        Ok(())
    }
}

/// LED operation failures.
#[derive(Debug, Error)]
pub enum LedError {
    #[error("{0}")]
    Safety(#[from] SafetyError),
    #[error("device io failed: {0}")]
    Io(#[from] std::io::Error),
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn report_layout_mode1() {
        let r = build_report(1, 0x10, 0x20, 0x30);
        assert_eq!(&r[..8], &[0, 0, 0, 1, 0x10, 0x20, 0x30, 0]);
        assert!(r[8..].iter().all(|&b| b == 0));
    }

    #[test]
    fn report_layout_mode2_inverts() {
        let r = build_report(2, 0x10, 0x20, 0x30);
        assert_eq!(&r[..7], &[0, 0, 0, 2, !0x10, !0x20, !0x30]);
    }

    #[test]
    fn preamble_matches_re() {
        let p = build_preamble();
        assert_eq!(&p[..8], &[0x72, 0x0E, 0, 0, 0, 0, 0x20, 0]);
        assert_eq!(&p[8..12], b"HIDC");
        // 0x72+0x0E+0x20+'H'+'I'+'D'+'C' = 114+14+32+72+68+73+67 = 440
        assert_eq!(u32::from_le_bytes(p[12..16].try_into().unwrap()), 440);
        assert_eq!(&p[16..], &[0, 0]);
    }

    #[test]
    fn hid_write_prefixes_report_id() {
        let w = build_hid_write(&build_report(1, 1, 2, 3));
        assert_eq!(w.len(), 33);
        assert_eq!(w[0], 0);
        assert_eq!(&w[1..8], &[0, 0, 0, 1, 1, 2, 3]);
    }

    #[test]
    fn writes_blocked_without_gate() {
        let gate = WriteGate::read_only();
        let dev = HidDevice {
            node: "/dev/hidraw9".into(),
            vid: 0x2C42,
            pid: 0x1205,
            name: String::new(),
        };
        assert!(dev.is_msi_led());
        let ctl = LedController::open(gate, dev);
        match ctl.set_color(1, 255, 0, 0) {
            Err(LedError::Safety(SafetyError::WritesDisabled)) => {}
            other => panic!("expected WritesDisabled, got {other:?}"),
        }
    }

    #[test]
    fn scans_uevent_fixtures() {
        let mut base = std::env::temp_dir();
        base.push(format!("msi-gc-led-test-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let d0 = base.join("hidraw0").join("device");
        std::fs::create_dir_all(&d0).unwrap();
        std::fs::write(
            d0.join("uevent"),
            "HID_ID=0003:00002C42:00001205\nHID_NAME=MSI LED Bar Controller\n",
        )
        .unwrap();
        let d1 = base.join("hidraw1").join("device");
        std::fs::create_dir_all(&d1).unwrap();
        std::fs::write(
            d1.join("uevent"),
            "HID_ID=0003:00001A2C:00004C5E\nHID_NAME=SEMICO USB Keyboard\n",
        )
        .unwrap();
        let devs = scan_from(&base);
        assert_eq!(devs.len(), 2);
        assert!(devs[0].is_msi_led());
        assert_eq!(devs[0].vid, 0x2C42);
        assert_eq!(devs[0].pid, 0x1205);
        assert!(!devs[1].is_msi_led());
        let _ = std::fs::remove_dir_all(&base);
    }
}

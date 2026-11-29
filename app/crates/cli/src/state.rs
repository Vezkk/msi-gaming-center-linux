// SPDX-License-Identifier: MIT
//! State persistence for LED settings and SmartFan curve backups.

use msi_gc_superio as sio;
use std::path::PathBuf;

/// Path to the stash file used for `led off` -> `led on` color+mode restoration.
pub fn led_state_path() -> Option<PathBuf> {
    if let Ok(p) = std::env::var("MSI_GC_STATE") {
        if !p.is_empty() {
            return Some(PathBuf::from(p));
        }
    }
    let base = std::env::var("XDG_CACHE_HOME")
        .ok()
        .filter(|v| !v.is_empty())
        .or_else(|| std::env::var("HOME").ok().map(|h| format!("{h}/.cache")))?;
    Some(PathBuf::from(base).join("msi-gc/led-state"))
}

/// Save color+mode before `led off`. Best-effort: a failure only downgrades
/// a later `led on` to a closed failure. Never clobbers a good stash with
/// black: a redundant `led off` when already `(0,0,0)` keeps the previous
/// restore color.
pub fn led_state_save(sio: &mut sio::Sio) -> bool {
    let Some(path) = led_state_path() else {
        return false;
    };
    let (Ok((r, g, b)), Ok(reg0)) = (sio.read_color(), sio.read_bank_reg(8, 0x00)) else {
        return false;
    };
    if (r, g, b) == (0, 0, 0) {
        return std::fs::read(&path).is_ok();
    }
    let mode = reg0 & 0x03;
    if mode > 2 {
        return false;
    }
    let Some(dir) = path.parent() else {
        return false;
    };
    if std::fs::create_dir_all(dir).is_err() {
        return false;
    }
    std::fs::write(&path, format!("rgb={r:02x}{g:02x}{b:02x}\nmode={mode}\n")).is_ok()
}

/// Load the stashed color+mode for `led on`.
pub fn led_state_load() -> Option<((u8, u8, u8), u8)> {
    let text = std::fs::read_to_string(led_state_path()?).ok()?;
    parse_led_state_text(&text)
}

/// Parse the `led-state` file format. Invalid or out-of-range values drop
/// the whole stash (caller falls back to the bit-3 path).
pub fn parse_led_state_text(text: &str) -> Option<((u8, u8, u8), u8)> {
    let mut rgb = None;
    let mut mode = None;
    for line in text.lines() {
        if let Some(v) = line.strip_prefix("rgb=") {
            if v.len() == 6 && v.bytes().all(|b| b.is_ascii_hexdigit()) {
                let byte = |i: usize| u8::from_str_radix(&v[i..i + 2], 16).unwrap_or(0);
                rgb = Some((byte(0), byte(2), byte(4)));
            }
        } else if let Some(v) = line.strip_prefix("mode=") {
            mode = v.parse::<u8>().ok().filter(|m| *m <= 2);
        }
    }
    rgb.zip(mode)
}

pub fn format_superio_status(st: &sio::SioLedStatus) -> String {
    format!(
        "bus=superio rgb_on={} mode={} rgb={:02x}{:02x}{:02x} hdd_on={} reg0=0x{:02x} reg22=0x{:02x}\n",
        st.is_rgb_on(),
        st.mode,
        st.color.0,
        st.color.1,
        st.color.2,
        st.hdd_led_enabled,
        st.reg0,
        st.reg22
    )
}

pub fn format_hid_status(rgb: (u8, u8, u8), mode: u8, hdd_on: bool) -> String {
    let rgb_on = rgb != (0, 0, 0);
    format!(
        "bus=hid rgb_on={} mode={} rgb={:02x}{:02x}{:02x} hdd_on={}\n",
        rgb_on, mode, rgb.0, rgb.1, rgb.2, hdd_on
    )
}

/// Backup path for a SmartFan slot snapshot.
pub fn backup_path(ci: u8) -> PathBuf {
    let mut dir = std::env::var("XDG_CACHE_HOME")
        .map(PathBuf::from)
        .unwrap_or_else(|_| {
            let mut h = PathBuf::from(std::env::var("HOME").unwrap_or_else(|_| "/tmp".into()));
            h.push(".cache");
            h
        });
    dir.push("msi-gc");
    dir.push(format!("smartfan-slot{ci}.bak"));
    dir
}

pub fn write_backup(ci: u8, snap: &sio::SmartFanSlot) -> std::io::Result<()> {
    let p = backup_path(ci);
    if let Some(parent) = p.parent() {
        std::fs::create_dir_all(parent)?;
    }
    let mut bytes = Vec::with_capacity(1 + snap.table.len() + 4);
    bytes.push(snap.flag);
    bytes.extend_from_slice(&snap.table);
    bytes.push(snap.tolerance);
    bytes.push(snap.crit_temp);
    bytes.push(snap.crit_tol);
    std::fs::write(p, bytes)
}

pub fn read_backup(ci: u8) -> std::io::Result<sio::SmartFanSlot> {
    let bytes = std::fs::read(backup_path(ci))?;
    if bytes.len() != 1 + 24 + 3 {
        return Err(std::io::Error::new(
            std::io::ErrorKind::InvalidData,
            format!("corrupt backup (expected 28 bytes, got {})", bytes.len()),
        ));
    }
    Ok(sio::SmartFanSlot {
        ci,
        flag: bytes[0],
        table: bytes[1..25].to_vec(),
        tolerance: bytes[25],
        crit_temp: bytes[26],
        crit_tol: bytes[27],
    })
}

/// Space-separated lowercase hex of a byte slice (for --dry-run output).
pub fn hex_string(data: &[u8]) -> String {
    use std::fmt::Write;
    let mut out = String::with_capacity(data.len() * 3);
    for (i, byte) in data.iter().enumerate() {
        if i > 0 {
            out.push(' ');
        }
        let _ = write!(out, "{byte:02x}");
    }
    out
}

#[cfg(test)]
mod tests {
    use super::hex_string;

    #[test]
    fn hex_string_formats_empty_one_and_many_bytes() {
        assert_eq!(hex_string(&[]), "");
        assert_eq!(hex_string(&[0xab]), "ab");
        assert_eq!(hex_string(&[0x00, 0x0f, 0x10, 0xff]), "00 0f 10 ff");
    }
}

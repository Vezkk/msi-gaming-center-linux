// SPDX-License-Identifier: MIT
//! Read-only hwmon sensor scan via sysfs (`/sys/class/hwmon`).
//!
//! Never writes. Each `hwmonN` directory contributes its `name` plus any
//! `tempN_input` (millidegree Celsius), `fanN_input` (RPM), and `pwmN` readings.

use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};

/// One temperature input in Celsius.
#[derive(Debug, PartialEq, Clone, Serialize, Deserialize)]
pub struct TempSensor {
    pub label: String,
    pub celsius: f64,
}

/// One fan input in RPM.
#[derive(Debug, PartialEq, Eq, Clone, Serialize, Deserialize)]
pub struct FanSensor {
    pub label: String,
    pub rpm: u32,
}

/// One fan PWM control/sensor input (0–255).
#[derive(Debug, PartialEq, Eq, Clone, Serialize, Deserialize)]
pub struct PwmSensor {
    pub label: String,
    pub pwm: u8,
    pub enable: Option<u8>,
}

/// All readings from a single hwmon chip.
#[derive(Debug, PartialEq, Clone, Serialize, Deserialize)]
pub struct SensorChip {
    pub name: String,
    pub path: PathBuf,
    pub temps: Vec<TempSensor>,
    pub fans: Vec<FanSensor>,
    pub pwms: Vec<PwmSensor>,
}

/// Scan `/sys/class/hwmon`.
pub fn scan() -> Vec<SensorChip> {
    scan_from(Path::new("/sys/class/hwmon"))
}

/// Same as [`scan`] but rooted at `base` (for tests).
pub fn scan_from(base: &Path) -> Vec<SensorChip> {
    let mut chips = Vec::new();
    let entries = std::fs::read_dir(base).map(|rd| rd.filter_map(|e| e.ok()).collect::<Vec<_>>());
    let mut entries = match entries {
        Ok(v) => v,
        Err(_) => return chips,
    };
    entries.sort_by_key(|e| e.file_name());
    for entry in entries {
        let dir = entry.path();
        if !dir.is_dir() {
            continue;
        }
        let name = std::fs::read_to_string(dir.join("name"))
            .map(|s| s.trim().to_string())
            .unwrap_or_else(|_| {
                dir.file_name()
                    .unwrap_or_default()
                    .to_string_lossy()
                    .into_owned()
            });
        let mut chip = SensorChip {
            name,
            path: dir.clone(),
            temps: Vec::new(),
            fans: Vec::new(),
            pwms: Vec::new(),
        };
        let files: Vec<_> = std::fs::read_dir(&dir)
            .map(|rd| rd.filter_map(|e| e.ok()).collect())
            .unwrap_or_default();
        for f in files {
            let fname = f.file_name().to_string_lossy().into_owned();
            if let Some(rest) = fname.strip_suffix("_input") {
                if let Some(idx) = rest.strip_prefix("temp") {
                    if let Ok(raw) = std::fs::read_to_string(f.path()) {
                        if let Ok(milli) = raw.trim().parse::<i64>() {
                            let celsius = milli as f64 / 1000.0;
                            // Ignore physically impossible readings / disconnected sensors
                            // (e.g. -128°C, 127°C, -273.15°C absolute zero)
                            if (-40.0..=135.0).contains(&celsius) {
                                let label = read_label(&dir, &format!("temp{idx}_label"))
                                    .unwrap_or_else(|| format!("temp{idx}"));
                                chip.temps.push(TempSensor { label, celsius });
                            }
                        }
                    }
                } else if let Some(idx) = rest.strip_prefix("fan") {
                    if let Ok(raw) = std::fs::read_to_string(f.path()) {
                        if let Ok(rpm) = raw.trim().parse::<u32>() {
                            let label = read_label(&dir, &format!("fan{idx}_label"))
                                .unwrap_or_else(|| format!("fan{idx}"));
                            chip.fans.push(FanSensor { label, rpm });
                        }
                    }
                }
            } else if fname.starts_with("pwm") && !fname.contains('_') {
                if let Some(idx_str) = fname.strip_prefix("pwm") {
                    if let Ok(_idx) = idx_str.parse::<u32>() {
                        if let Ok(raw) = std::fs::read_to_string(f.path()) {
                            if let Ok(pwm_val) = raw.trim().parse::<u8>() {
                                let enable =
                                    std::fs::read_to_string(dir.join(format!("{fname}_enable")))
                                        .ok()
                                        .and_then(|s| s.trim().parse::<u8>().ok());
                                let label = read_label(&dir, &format!("{fname}_label"))
                                    .unwrap_or_else(|| fname.clone());
                                chip.pwms.push(PwmSensor {
                                    label,
                                    pwm: pwm_val,
                                    enable,
                                });
                            }
                        }
                    }
                }
            }
        }
        chip.temps
            .sort_by(|a, b| natural_sort_cmp(&a.label, &b.label));
        chip.fans
            .sort_by(|a, b| natural_sort_cmp(&a.label, &b.label));
        chip.pwms
            .sort_by(|a, b| natural_sort_cmp(&a.label, &b.label));
        chips.push(chip);
    }
    chips
}

fn read_label(dir: &Path, file: &str) -> Option<String> {
    std::fs::read_to_string(dir.join(file))
        .map(|s| s.trim().to_string())
        .ok()
        .filter(|s| !s.is_empty())
}

/// Natural sort comparator for sensor labels:
/// Correctly orders numeric indices while preserving prefix grouping
/// (e.g. "Core 0", "Core 1", "Package id 0", "temp2", "temp10").
fn natural_sort_cmp(a: &str, b: &str) -> std::cmp::Ordering {
    let mut a_chars = a.chars().peekable();
    let mut b_chars = b.chars().peekable();

    loop {
        match (a_chars.peek(), b_chars.peek()) {
            (None, None) => return std::cmp::Ordering::Equal,
            (None, Some(_)) => return std::cmp::Ordering::Less,
            (Some(_), None) => return std::cmp::Ordering::Greater,
            (Some(&ca), Some(&cb)) => {
                if ca.is_ascii_digit() && cb.is_ascii_digit() {
                    let mut na: u64 = 0;
                    while let Some(&c) = a_chars.peek() {
                        if let Some(d) = c.to_digit(10) {
                            na = na.saturating_mul(10).saturating_add(d as u64);
                            a_chars.next();
                        } else {
                            break;
                        }
                    }
                    let mut nb: u64 = 0;
                    while let Some(&c) = b_chars.peek() {
                        if let Some(d) = c.to_digit(10) {
                            nb = nb.saturating_mul(10).saturating_add(d as u64);
                            b_chars.next();
                        } else {
                            break;
                        }
                    }
                    if na != nb {
                        return na.cmp(&nb);
                    }
                } else {
                    if ca != cb {
                        return ca.cmp(&cb);
                    }
                    a_chars.next();
                    b_chars.next();
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fixture_tree() -> PathBuf {
        let mut base = std::env::temp_dir();
        base.push(format!("msi-gc-hwmon-test-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let chip = base.join("hwmon0");
        std::fs::create_dir_all(&chip).unwrap();
        std::fs::write(chip.join("name"), "coretemp\n").unwrap();
        std::fs::write(chip.join("temp1_input"), "45000\n").unwrap();
        std::fs::write(chip.join("temp1_label"), "Package id 0\n").unwrap();
        std::fs::write(chip.join("fan1_input"), "1200\n").unwrap();
        std::fs::write(chip.join("pwm1"), "180\n").unwrap();
        std::fs::write(chip.join("pwm1_enable"), "2\n").unwrap();
        // Spurious disconnected / invalid temperatures should be skipped:
        std::fs::write(chip.join("temp3_input"), "-128000\n").unwrap();
        // Malformed entries must be skipped, not crash the scan:
        std::fs::write(chip.join("temp2_input"), "N/A\n").unwrap();
        base
    }

    #[test]
    fn scans_temps_and_fans() {
        let base = fixture_tree();
        let chips = scan_from(&base);
        assert_eq!(chips.len(), 1);
        assert_eq!(chips[0].name, "coretemp");
        assert_eq!(
            chips[0].temps,
            vec![TempSensor {
                label: "Package id 0".into(),
                celsius: 45.0
            }]
        );
        assert_eq!(
            chips[0].fans,
            vec![FanSensor {
                label: "fan1".into(),
                rpm: 1200
            }]
        );
        assert_eq!(
            chips[0].pwms,
            vec![PwmSensor {
                label: "pwm1".into(),
                pwm: 180,
                enable: Some(2)
            }]
        );
        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn missing_sysfs_yields_empty_without_panic() {
        let mut missing = std::env::temp_dir();
        missing.push(format!("msi-gc-hwmon-missing-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&missing);
        assert!(scan_from(&missing).is_empty());
    }

    #[test]
    fn natural_sort_orders_numeric_labels() {
        assert_eq!(
            natural_sort_cmp("temp2", "temp10"),
            std::cmp::Ordering::Less
        );
        assert_eq!(natural_sort_cmp("fan1", "fan2"), std::cmp::Ordering::Less);
        assert_eq!(
            natural_sort_cmp("fan10", "fan2"),
            std::cmp::Ordering::Greater
        );
        assert_eq!(
            natural_sort_cmp("Core 0", "Package id 0"),
            std::cmp::Ordering::Less
        );
        assert_eq!(
            natural_sort_cmp("Core 1", "Package id 0"),
            std::cmp::Ordering::Less
        );
        assert_eq!(
            natural_sort_cmp("Core 0", "Core 1"),
            std::cmp::Ordering::Less
        );
    }
}

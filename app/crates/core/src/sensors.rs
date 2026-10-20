//! Read-only hwmon sensor scan via sysfs (`/sys/class/hwmon`).
//!
//! Never writes. Each `hwmonN` directory contributes its `name` plus any
//! `tempN_input` (millidegree Celsius) and `fanN_input` (RPM) readings.

use std::path::{Path, PathBuf};

/// One temperature input in Celsius.
#[derive(Debug, PartialEq)]
pub struct TempSensor {
    pub label: String,
    pub celsius: f64,
}

/// One fan input in RPM.
#[derive(Debug, PartialEq, Eq)]
pub struct FanSensor {
    pub label: String,
    pub rpm: u32,
}

/// All readings from a single hwmon chip.
#[derive(Debug, PartialEq)]
pub struct SensorChip {
    pub name: String,
    pub path: PathBuf,
    pub temps: Vec<TempSensor>,
    pub fans: Vec<FanSensor>,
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
            .unwrap_or_else(|_| dir.file_name().unwrap_or_default().to_string_lossy().into_owned());
        let mut chip = SensorChip {
            name,
            path: dir.clone(),
            temps: Vec::new(),
            fans: Vec::new(),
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
                            let label = read_label(&dir, &format!("temp{idx}_label"))
                                .unwrap_or_else(|| format!("temp{idx}"));
                            chip.temps.push(TempSensor {
                                label,
                                celsius: milli as f64 / 1000.0,
                            });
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
            }
        }
        chip.temps.sort_by(|a, b| a.label.cmp(&b.label));
        chip.fans.sort_by(|a, b| a.label.cmp(&b.label));
        chips.push(chip);
    }
    chips
}

fn read_label(dir: &Path, file: &str) -> Option<String> {
    std::fs::read_to_string(dir.join(file)).map(|s| s.trim().to_string()).ok().filter(|s| !s.is_empty())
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
        // Malformed entries must be skipped, not crash the scan.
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
        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn missing_sysfs_yields_empty_without_panic() {
        let mut missing = std::env::temp_dir();
        missing.push(format!("msi-gc-hwmon-missing-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&missing);
        assert!(scan_from(&missing).is_empty());
    }
}

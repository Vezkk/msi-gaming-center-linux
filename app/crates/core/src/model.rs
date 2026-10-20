//! Machine identification via DMI sysfs (read-only).

use std::path::{Path, PathBuf};

/// Identified machine.
#[derive(Debug, PartialEq, Eq)]
pub struct Machine {
    /// e.g. "Micro-Star International Co., Ltd."
    pub vendor: String,
    /// e.g. "B250 Gaming Nightblade MI3 (MS-B908)"
    pub product: String,
}

impl Machine {
    /// True when the vendor string looks like MSI (case-insensitive).
    pub fn is_msi(&self) -> bool {
        let v = self.vendor.to_lowercase();
        v.contains("micro-star") || v.contains("msi")
    }
}

/// Detect the current machine from `/sys/class/dmi/id`.
pub fn detect() -> std::io::Result<Machine> {
    detect_from(Path::new("/sys/class/dmi/id"))
}

/// Same as [`detect`] but rooted at `base` (for tests).
/// Reads `<base>/sys_vendor` and `<base>/product_name`.
pub fn detect_from(base: &Path) -> std::io::Result<Machine> {
    let vendor = read_trimmed(&base.join("sys_vendor"))?;
    let product = read_trimmed(&base.join("product_name"))?;
    Ok(Machine { vendor, product })
}

fn read_trimmed(path: &PathBuf) -> std::io::Result<String> {
    Ok(std::fs::read_to_string(path)?.trim().to_string())
}

#[cfg(test)]
mod tests {
    use super::*;

    fn fixture_dir(suffix: &str) -> std::path::PathBuf {
        let mut dir = std::env::temp_dir();
        dir.push(format!("msi-gc-model-test-{}-{suffix}", std::process::id()));
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        dir
    }

    #[test]
    fn parses_vendor_and_product() {
        let dir = fixture_dir("msi");
        std::fs::write(dir.join("sys_vendor"), "Micro-Star International Co., Ltd.\n").unwrap();
        std::fs::write(dir.join("product_name"), "B250 Gaming Nightblade MI3 (MS-B908)\n").unwrap();
        let m = detect_from(&dir).unwrap();
        assert!(m.is_msi());
        assert_eq!(m.product, "B250 Gaming Nightblade MI3 (MS-B908)");
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn non_msi_vendor_detected() {
        let dir = fixture_dir("qemu");
        std::fs::write(dir.join("sys_vendor"), "QEMU\n").unwrap();
        std::fs::write(dir.join("product_name"), "Standard PC\n").unwrap();
        let m = detect_from(&dir).unwrap();
        assert!(!m.is_msi());
        let _ = std::fs::remove_dir_all(&dir);
    }
}

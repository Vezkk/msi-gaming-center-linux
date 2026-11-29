// SPDX-License-Identifier: MIT
//! Machine identification via DMI sysfs (read-only).

use serde::{Deserialize, Serialize};
use std::path::{Path, PathBuf};
use thiserror::Error;

/// Error during machine identification.
#[derive(Debug, Error, PartialEq, Eq)]
pub enum ModelError {
    #[error("failed to read DMI sysfs entry '{path}': {message}")]
    ReadFailed { path: PathBuf, message: String },
    #[error("DMI information is missing at '{base}'")]
    MissingDmi { base: PathBuf },
}

impl From<ModelError> for std::io::Error {
    fn from(err: ModelError) -> Self {
        match &err {
            ModelError::ReadFailed { path, message } => {
                std::io::Error::new(std::io::ErrorKind::NotFound, format!("{path:?}: {message}"))
            }
            ModelError::MissingDmi { base } => std::io::Error::new(
                std::io::ErrorKind::NotFound,
                format!("missing DMI at {base:?}"),
            ),
        }
    }
}

/// Identified machine.
#[derive(Debug, PartialEq, Eq, Clone, Serialize, Deserialize)]
pub struct Machine {
    /// e.g. "Micro-Star International Co., Ltd."
    pub vendor: String,
    /// e.g. "B250 Gaming Nightblade MI3 (MS-B908)"
    pub product: String,
    /// Motherboard name if present, e.g. "MS-B908"
    pub board_name: Option<String>,
}

impl Machine {
    /// True when the vendor or board string looks like MSI (case-insensitive).
    pub fn is_msi(&self) -> bool {
        let v = self.vendor.to_lowercase();
        if v.contains("micro-star") || v.contains("msi") {
            return true;
        }
        if let Some(ref bn) = self.board_name {
            let b = bn.to_lowercase();
            if b.starts_with("ms-") || b.contains("msi") {
                return true;
            }
        }
        false
    }
}

/// Detect the current machine from `/sys/class/dmi/id`.
pub fn detect() -> Result<Machine, ModelError> {
    detect_from(Path::new("/sys/class/dmi/id"))
}

/// Same as [`detect`] but rooted at `base` (for tests).
/// Reads `<base>/sys_vendor`, `<base>/product_name`, and optionally
/// `<base>/board_vendor` and `<base>/board_name`.
pub fn detect_from(base: &Path) -> Result<Machine, ModelError> {
    if !base.exists() {
        return Err(ModelError::MissingDmi {
            base: base.to_path_buf(),
        });
    }

    let sys_vendor = read_trimmed(&base.join("sys_vendor")).ok();
    let board_vendor = read_trimmed(&base.join("board_vendor")).ok();

    let vendor = match (sys_vendor, board_vendor) {
        (Some(v), _) if !is_generic_placeholder(&v) => v,
        (_, Some(bv)) if !is_generic_placeholder(&bv) => bv,
        (Some(v), _) => v,
        (_, Some(bv)) => bv,
        (None, None) => {
            return Err(ModelError::ReadFailed {
                path: base.join("sys_vendor"),
                message: "neither sys_vendor nor board_vendor could be read".to_string(),
            });
        }
    };

    let product_name = read_trimmed(&base.join("product_name")).ok();
    let board_name = read_trimmed(&base.join("board_name")).ok();

    let product = match (&product_name, &board_name) {
        (Some(p), _) if !is_generic_placeholder(p) => p.clone(),
        (_, Some(b)) if !is_generic_placeholder(b) => b.clone(),
        (Some(p), _) => p.clone(),
        (_, Some(b)) => b.clone(),
        (None, None) => {
            return Err(ModelError::ReadFailed {
                path: base.join("product_name"),
                message: "neither product_name nor board_name could be read".to_string(),
            });
        }
    };

    Ok(Machine {
        vendor,
        product,
        board_name,
    })
}

fn is_generic_placeholder(s: &str) -> bool {
    let lower = s.to_lowercase();
    lower.is_empty()
        || lower.contains("to be filled")
        || lower.contains("default string")
        || lower.contains("system manufacturer")
        || lower.contains("system product name")
}

fn read_trimmed(path: &Path) -> std::io::Result<String> {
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
        std::fs::write(
            dir.join("sys_vendor"),
            "Micro-Star International Co., Ltd.\n",
        )
        .unwrap();
        std::fs::write(
            dir.join("product_name"),
            "B250 Gaming Nightblade MI3 (MS-B908)\n",
        )
        .unwrap();
        let m = detect_from(&dir).unwrap();
        assert!(m.is_msi());
        assert_eq!(m.product, "B250 Gaming Nightblade MI3 (MS-B908)");
        assert_eq!(m.board_name, None);
        let _ = std::fs::remove_dir_all(&dir);
    }

    #[test]
    fn parses_with_board_fallback_when_system_is_generic() {
        let dir = fixture_dir("fallback");
        std::fs::write(dir.join("sys_vendor"), "System manufacturer\n").unwrap();
        std::fs::write(dir.join("board_vendor"), "MSI\n").unwrap();
        std::fs::write(dir.join("product_name"), "System Product Name\n").unwrap();
        std::fs::write(dir.join("board_name"), "MS-7B98\n").unwrap();
        let m = detect_from(&dir).unwrap();
        assert!(m.is_msi());
        assert_eq!(m.vendor, "MSI");
        assert_eq!(m.product, "MS-7B98");
        assert_eq!(m.board_name, Some("MS-7B98".to_string()));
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

    #[test]
    fn missing_dir_returns_error() {
        let dir = std::path::PathBuf::from("/nonexistent/dmi/path/12345");
        let err = detect_from(&dir).unwrap_err();
        assert!(matches!(err, ModelError::MissingDmi { .. }));
    }
}

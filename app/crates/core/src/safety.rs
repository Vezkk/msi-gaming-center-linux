//! Safety gate: every privileged hardware write must pass through [`WriteGate`].
//!
//! Default is read-only. Callers opt into writes explicitly, and even then
//! only as root. Fan/LED/OC apply paths are stubbed in v1 and return
//! [`SafetyError::WritesDisabled`] unless the gate is opened.

use std::fmt;

/// Why a write was refused.
#[derive(Debug, PartialEq, Eq)]
pub enum SafetyError {
    /// Writes were not explicitly enabled for this session.
    WritesDisabled,
    /// The operation needs root (euid 0) and we are not root.
    RequiresRoot,
}

impl fmt::Display for SafetyError {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            SafetyError::WritesDisabled => {
                write!(f, "refused: hardware writes are disabled (read-only mode)")
            }
            SafetyError::RequiresRoot => write!(f, "refused: this operation requires root"),
        }
    }
}

impl std::error::Error for SafetyError {}

/// Gate for privileged hardware writes. Clone is cheap and copies the policy.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct WriteGate {
    allow_writes: bool,
}

impl WriteGate {
    /// Default policy: read-only, all writes refused.
    pub fn read_only() -> Self {
        WriteGate { allow_writes: false }
    }

    /// Explicitly open or close the gate. Opening still requires root at
    /// check time; this only records intent.
    pub fn with_writes_allowed(allowed: bool) -> Self {
        WriteGate {
            allow_writes: allowed,
        }
    }

    /// Returns true only when writes were explicitly enabled.
    pub fn writes_allowed(&self) -> bool {
        self.allow_writes
    }

    /// Check whether a named privileged operation may proceed.
    pub fn check(&self, _op: &str) -> Result<(), SafetyError> {
        if !self.allow_writes {
            return Err(SafetyError::WritesDisabled);
        }
        if !is_root() {
            return Err(SafetyError::RequiresRoot);
        }
        Ok(())
    }
}

/// euid 0 test without external crates (reads /proc/self/status).
fn is_root() -> bool {
    std::fs::read_to_string("/proc/self/status")
        .ok()
        .and_then(|text| {
            text.lines().find(|l| l.starts_with("Uid:"))?.split_whitespace().nth(1)?.parse::<u32>().ok()
        })
        .map(|uid| uid == 0)
        .unwrap_or(false)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn read_only_gate_blocks_everything() {
        let gate = WriteGate::read_only();
        assert!(!gate.writes_allowed());
        assert_eq!(gate.check("fan.apply"), Err(SafetyError::WritesDisabled));
        assert_eq!(gate.check("led.apply"), Err(SafetyError::WritesDisabled));
        assert_eq!(gate.check("oc.apply"), Err(SafetyError::WritesDisabled));
    }

    #[test]
    fn opened_gate_still_requires_root_for_non_root_users() {
        let gate = WriteGate::with_writes_allowed(true);
        assert!(gate.writes_allowed());
        // Test runner is normally non-root: expect RequiresRoot.
        // If tests ever run as root, the op is allowed — accept either,
        // but never WritesDisabled.
        match gate.check("fan.apply") {
            Ok(()) => assert!(is_root()),
            Err(SafetyError::RequiresRoot) => assert!(!is_root()),
            Err(SafetyError::WritesDisabled) => panic!("opened gate must not report WritesDisabled"),
        }
    }
}

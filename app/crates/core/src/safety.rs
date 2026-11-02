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
    ///
    /// Permits writes when running as root (euid 0, covers `sudo` and
    /// setuid-root) or with file capabilities granting `CAP_SYS_RAWIO`
    /// (needed for `/dev/port` Super-IO access without a full root euid).
    pub fn check(&self, _op: &str) -> Result<(), SafetyError> {
        if !self.allow_writes {
            return Err(SafetyError::WritesDisabled);
        }
        if !is_root() && !has_cap_sys_rawio() {
            return Err(SafetyError::RequiresRoot);
        }
        Ok(())
    }
}

/// euid 0 test without external crates (reads /proc/self/status).
///
/// The `Uid:` line is `Uid: ruid euid suid fsuid`, so the *third* field
/// (index 2) is the effective UID. Checking index 1 (ruid) would miss
/// setuid-root and `sudo` where ruid != 0 but euid == 0.
fn is_root() -> bool {
    effective_uid() == Some(0)
}

/// Effective UID from `/proc/self/status` (`Uid:` third field), if parseable.
fn effective_uid() -> Option<u32> {
    std::fs::read_to_string("/proc/self/status")
        .ok()
        .and_then(|text| parse_effective_uid(&text))
}

/// Parse euid from `/proc/self/status` text. `Uid:` is
/// `Uid: ruid euid suid fsuid` — index 2 is euid.
fn parse_effective_uid(text: &str) -> Option<u32> {
    text.lines()
        .find(|l| l.starts_with("Uid:"))?
        .split_whitespace()
        .nth(2)?
        .parse::<u32>()
        .ok()
}

/// Linux `CAP_SYS_RAWIO` number (see `capability(7)`).
const CAP_SYS_RAWIO: u32 = 17;

/// True when the effective capability set includes `CAP_SYS_RAWIO`.
///
/// Reads the `CapEff:` hex mask from `/proc/self/status` so a binary with
/// file capabilities (`setcap cap_sys_rawio+ep`) passes the gate without
/// a root euid.
fn has_cap_sys_rawio() -> bool {
    std::fs::read_to_string("/proc/self/status")
        .ok()
        .and_then(|text| parse_cap_eff(&text))
        .map(|eff| eff & (1u64 << CAP_SYS_RAWIO) != 0)
        .unwrap_or(false)
}

/// Parse `CapEff:` hex mask from `/proc/self/status` text.
fn parse_cap_eff(text: &str) -> Option<u64> {
    let line = text.lines().find(|l| l.starts_with("CapEff:"))?;
    let hex = line.split_whitespace().nth(1)?;
    u64::from_str_radix(hex.trim_start_matches("0x"), 16).ok()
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
        // Test runner is normally non-root without file caps: expect RequiresRoot.
        // If tests run as root or with CAP_SYS_RAWIO (privileged container,
        // setcap), the op is allowed — accept either, but never WritesDisabled.
        match gate.check("fan.apply") {
            Ok(()) => assert!(is_root() || has_cap_sys_rawio()),
            Err(SafetyError::RequiresRoot) => assert!(!is_root() && !has_cap_sys_rawio()),
            Err(SafetyError::WritesDisabled) => panic!("opened gate must not report WritesDisabled"),
        }
    }

    #[test]
    fn parses_euid_not_ruid() {
        // Uid: ruid euid suid fsuid — sudo/setuid gives ruid != 0, euid == 0.
        let sudo_text = "Name:\tmsi-gc\nUid:\t1000\t0\t0\t0\nCapEff:\t0000000000000000\n";
        assert_eq!(parse_effective_uid(sudo_text), Some(0));
        let user_text = "Name:\tmsi-gc\nUid:\t1000\t1000\t1000\t1000\nCapEff:\t0000000000000000\n";
        assert_eq!(parse_effective_uid(user_text), Some(1000));
        // Regression: old nth(1) code returned ruid (1000) for the sudo case.
        let ruid_would_be: u32 = sudo_text
            .lines()
            .find(|l| l.starts_with("Uid:"))
            .unwrap()
            .split_whitespace()
            .nth(1)
            .unwrap()
            .parse()
            .unwrap();
        assert_eq!(ruid_would_be, 1000);
        assert_eq!(parse_effective_uid(sudo_text), Some(0));
        assert_eq!(parse_effective_uid("no uid line\n"), None);
    }

    #[test]
    fn parses_cap_eff_mask() {
        // Bit 17 == CAP_SYS_RAWIO.
        let with_rawio = "CapEff:\t0000000000020000\n";
        assert_eq!(parse_cap_eff(with_rawio), Some(1u64 << 17));
        assert!(parse_cap_eff(with_rawio).unwrap() & (1u64 << CAP_SYS_RAWIO) != 0);
        let without = "CapEff:\t0000000000000000\n";
        assert_eq!(parse_cap_eff(without), Some(0));
        assert_eq!(parse_cap_eff("no caps line\n"), None);
        assert_eq!(parse_cap_eff("CapEff:\tnot-hex\n"), None);
    }
}

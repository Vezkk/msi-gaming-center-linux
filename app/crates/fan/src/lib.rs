//! Fan service for NCT6685D-class boards
//! (from RE: `ARCHITECTURE.md` section 13).
//!
//! Vendor side (`OCFanKnobLibrary`): curves live in `fanconfig.xml` per model
//! (e.g. B908 → `NCT6685D`), applied via `SetDefinedFanCurve` /
//! `ApplyFanCurvePointList`, persisted to registry/XML. Linux side: the
//! in-kernel `nct6775` driver exposes the same chip through hwmon
//! (`fanN_input` for RPM, `pwmN` + `pwmN_enable` for control).
//!
//! Temperature→duty mapping below is **linear interpolation** between the
//! vendor curve points — a documented assumption, not recovered behavior
//! (the exact `IOControllerNCT*` register sequences were not IL-read).
//! `--dry-run` output always shows the full table so it can be eyeballed.
//!
//! Every hardware write goes through [`msi_gc_core::safety::WriteGate`], and
//! [`PwmGuard`] restores the previous PWM state afterwards (failsafe).

use msi_gc_core::fanconfig::{FanConfig, FanConfigDb, FanCurve, FanCurvePoint};
use msi_gc_core::safety::{SafetyError, WriteGate};
use std::path::{Path, PathBuf};

/// Driver + chip presence (read-only).
#[derive(Debug, PartialEq, Eq)]
pub struct DriverStatus {
    pub module_loaded: bool,
    pub nct_chips: Vec<String>,
}

impl DriverStatus {
    pub fn ready(&self) -> bool {
        self.module_loaded && !self.nct_chips.is_empty()
    }
}

/// Check `/sys/module/nct6775` / `/sys/module/nct6683` and scan hwmon chip
/// names for `nct`.
pub fn driver_status() -> DriverStatus {
    let hwmon = Path::new("/sys/class/hwmon");
    let loaded = Path::new("/sys/module/nct6775").is_dir() || Path::new("/sys/module/nct6683").is_dir();
    driver_status_inner(loaded, hwmon)
}

/// Same as [`driver_status`] with explicit roots (for tests).
pub fn driver_status_from(module: &Path, hwmon: &Path) -> DriverStatus {
    driver_status_inner(module.is_dir(), hwmon)
}

fn driver_status_inner(loaded: bool, hwmon: &Path) -> DriverStatus {
    let mut chips = Vec::new();
    if let Ok(rd) = std::fs::read_dir(hwmon) {
        let mut entries: Vec<_> = rd.filter_map(|e| e.ok()).collect();
        entries.sort_by_key(|e| e.file_name());
        for e in entries {
            let name = std::fs::read_to_string(e.path().join("name"))
                .map(|s| s.trim().to_string())
                .unwrap_or_default();
            if name.to_lowercase().contains("nct") {
                chips.push(format!("{}: {name}", e.file_name().to_string_lossy()));
            }
        }
    }
    DriverStatus { module_loaded: loaded, nct_chips: chips }
}

/// Curve problems that refuse an apply before any hardware is touched.
#[derive(Debug, PartialEq, Eq)]
pub enum CurveError {
    Empty,
    TempsNotAscending,
    DutyOutOfRange(i32),
}

impl std::fmt::Display for CurveError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            CurveError::Empty => write!(f, "curve has no points"),
            CurveError::TempsNotAscending => write!(f, "curve temperatures must ascend strictly"),
            CurveError::DutyOutOfRange(d) => write!(f, "curve duty {d} out of range 0-100"),
        }
    }
}

/// Validate a vendor point list: ≥1 point, strictly ascending temperatures,
///
/// duty within 0–100.
pub fn validate_curve(points: &[FanCurvePoint]) -> Result<(), CurveError> {
    if points.is_empty() {
        return Err(CurveError::Empty);
    }
    for w in points.windows(2) {
        if w[1].temperature <= w[0].temperature {
            return Err(CurveError::TempsNotAscending);
        }
    }
    for p in points {
        if !(0..=100).contains(&p.duty) {
            return Err(CurveError::DutyOutOfRange(p.duty));
        }
    }
    Ok(())
}

/// Duty (%) for a temperature: clamp below/above, linear interpolate between.
///
/// Assumes sorted ascending points (see [`validate_curve`]).
pub fn duty_for_temp(points: &[FanCurvePoint], temp: i32) -> u8 {
    assert!(!points.is_empty(), "duty_for_temp needs a non-empty curve");
    if temp <= points[0].temperature {
        return points[0].duty.clamp(0, 100) as u8;
    }
    if temp >= points[points.len() - 1].temperature {
        return points[points.len() - 1].duty.clamp(0, 100) as u8;
    }
    for w in points.windows(2) {
        let (a, b) = (&w[0], &w[1]);
        if temp >= a.temperature && temp <= b.temperature {
            let span = (b.temperature - a.temperature) as f64;
            let frac = (temp - a.temperature) as f64 / span;
            let duty = a.duty as f64 + frac * (b.duty - a.duty) as f64;
            return duty.round().clamp(0.0, 100.0) as u8;
        }
    }
    unreachable!("temp within bounds must hit a segment");
}

/// Vendor duty % → hwmon `pwmN` 0–255.
pub fn duty_to_pwm(duty: u8) -> u8 {
    ((duty.min(100) as u32 * 255 + 50) / 100) as u8
}

/// Tach count → RPM. Nuvoton tach clock: `RPM = 1_350_000 / count`.
/// Count 0 (no pulses) means stopped/disconnected → 0 RPM, no division.
pub fn rpm_from_count(count: u16) -> u32 {
    if count == 0 {
        0
    } else {
        1_350_000 / count as u32
    }
}

/// PWM duty byte → percent (vendor `Update`: `pwm / 2.55`).
pub fn pwm_to_duty(pwm: u8) -> f64 {
    pwm as f64 / 2.55
}

/// Vendor curve % → chip duty byte (`createSmartFanDataListByFanCurve`:
/// `Round(duty / 100 * 255)`).
pub fn duty_percent_to_byte(duty: i32) -> u8 {
    ((duty.clamp(0, 100) as f64 / 100.0) * 255.0).round() as u8
}

/// Fan channel → SmartFan control index. Live-evidenced on the B908:
/// channel 1 (CPU, spinning) ↔ control 1 (holds the CPU curve),
/// channel 0 ↔ control 0 (flat 60%). Identity mapping assumed.
pub fn control_index(channel: u8) -> u8 {
    channel
}

/// Find the first curve matching model + knob mode + name type in `db`.
/// `name_type` defaults to `"Cpu"` (the only sensor class B908 defines).
/// Returns the owning config (for `FanInfo` channel lookup) and the curve.
pub fn find_curve<'db>(
    db: &'db FanConfigDb,
    model: &str,
    knob: &str,
    name_type: &str,
) -> Option<(&'db FanConfig, &'db FanCurve)> {
    for candidate in model_candidates(model) {
        for cfg in db.for_model(&candidate) {
            for curve in &cfg.curves {
                if curve.knob_mode == knob && curve.name_type == name_type {
                    return Some((cfg, curve));
                }
            }
        }
    }
    None
}

/// Candidate `fanconfig.xml` model keys for a DMI product string.
///
/// The vendor file keys on short board codes (`B908`) while DMI reports the
/// long form (`B250 Gaming Nightblade MI3 (MS-B908)`). Yields, in order:
/// the full string, the parenthesized code (`MS-B908`), and the code with
/// a leading `MS-` stripped (`B908`).
pub fn model_candidates(product: &str) -> Vec<String> {
    let mut out = vec![product.to_string()];
    if let Some(start) = product.rfind('(') {
        if let Some(end) = product[start..].find(')') {
            let code = product[start + 1..start + end].trim().to_string();
            if !code.is_empty() && code != product {
                out.push(code.clone());
                if let Some(short) = code.strip_prefix("MS-") {
                    if short != product {
                        out.push(short.to_string());
                    }
                }
            }
        }
    }
    out
}

/// One controllable PWM output found under hwmon.
#[derive(Debug, PartialEq, Eq)]
pub struct PwmOutput {
    /// e.g. `/sys/class/hwmon/hwmon4`.
    pub chip_dir: PathBuf,
    /// PWM index, e.g. `1` for `pwm1`.
    pub index: u32,
}

/// Find `pwmN` files (without `_enable`/`_mode` suffixes) under hwmon.
pub fn find_pwm_outputs(hwmon: &Path) -> Vec<PwmOutput> {
    let mut out = Vec::new();
    let Ok(rd) = std::fs::read_dir(hwmon) else {
        return out;
    };
    let mut chips: Vec<_> = rd.filter_map(|e| e.ok()).collect();
    chips.sort_by_key(|e| e.file_name());
    for chip in chips {
        let dir = chip.path();
        if !dir.is_dir() {
            continue;
        }
        let Ok(files) = std::fs::read_dir(&dir) else {
            continue;
        };
        let mut names: Vec<String> = files
            .filter_map(|e| e.ok())
            .map(|e| e.file_name().to_string_lossy().into_owned())
            .collect();
        names.sort();
        for name in names {
            if let Some(idx) = name
                .strip_prefix("pwm")
                .filter(|r| !r.contains('_') && !r.is_empty())
            {
                if let Ok(index) = idx.parse::<u32>() {
                    out.push(PwmOutput { chip_dir: dir.clone(), index });
                }
            }
        }
    }
    out
}

/// Saved PWM state for failsafe restore.
#[derive(Debug, PartialEq, Eq)]
struct SavedPwm {
    output: PwmOutput,
    enable: String,
    value: String,
}

/// Applies a fixed PWM value to all outputs and restores the previous state
/// on [`PwmGuard::restore`] (also best-effort on drop).
#[derive(Debug)]
pub struct PwmGuard {
    saved: Vec<SavedPwm>,
}

impl PwmGuard {
    /// Take manual control: save (`pwmN_enable`, `pwmN`), write `enable=1`
    /// (manual) + the fixed `pwm` value. Gate-checked before any IO.
    pub fn apply(gate: WriteGate, hwmon: &Path, pwm: u8) -> Result<Self, FanError> {
        gate.check("fan.apply").map_err(FanError::Safety)?;
        let outputs = find_pwm_outputs(hwmon);
        if outputs.is_empty() {
            return Err(FanError::NoPwmOutputs);
        }
        let mut saved = Vec::new();
        for output in outputs {
            let enable_path = output.chip_dir.join(format!("pwm{}_enable", output.index));
            let value_path = output.chip_dir.join(format!("pwm{}", output.index));
            let enable = std::fs::read_to_string(&enable_path).unwrap_or_default();
            let value = std::fs::read_to_string(&value_path).unwrap_or_default();
            // Order matters: enable-manual first so the value write takes effect.
            std::fs::write(&enable_path, "1")?;
            std::fs::write(&value_path, pwm.to_string())?;
            saved.push(SavedPwm { output, enable, value });
        }
        Ok(PwmGuard { saved })
    }

    /// Restore saved (`enable`, `value`) pairs. Value first, then mode.
    pub fn restore(&self) -> std::io::Result<()> {
        for s in &self.saved {
            let enable_path = s.output.chip_dir.join(format!("pwm{}_enable", s.output.index));
            let value_path = s.output.chip_dir.join(format!("pwm{}", s.output.index));
            std::fs::write(&value_path, &s.value)?;
            std::fs::write(&enable_path, &s.enable)?;
        }
        Ok(())
    }

    pub fn outputs(&self) -> Vec<(PathBuf, u32)> {
        self.saved.iter().map(|s| (s.output.chip_dir.clone(), s.output.index)).collect()
    }
}

impl Drop for PwmGuard {
    fn drop(&mut self) {
        let _ = self.restore();
    }
}

/// Fan operation failures.
#[derive(Debug)]
pub enum FanError {
    Safety(SafetyError),
    Curve(CurveError),
    NoPwmOutputs,
    NoSuchCurve { model: String, knob: String, name_type: String },
    DriverNotReady,
    Io(std::io::Error),
}

impl std::fmt::Display for FanError {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        match self {
            FanError::Safety(e) => write!(f, "{e}"),
            FanError::Curve(e) => write!(f, "invalid fan curve: {e}"),
            FanError::NoPwmOutputs => write!(f, "no pwmN outputs under hwmon (is nct6775 bound?)"),
            FanError::NoSuchCurve { model, knob, name_type } => {
                write!(f, "no {knob}/{name_type} curve for model {model} in fanconfig.xml")
            }
            FanError::DriverNotReady => write!(
                f,
                "nct6775/nct6683 driver not ready (run: modprobe nct6683, as root)"
            ),
            FanError::Io(e) => {
                if e.kind() == std::io::ErrorKind::PermissionDenied {
                    write!(f, "refused: hwmon PWM control needs root")
                } else {
                    write!(f, "fan io failed: {e}")
                }
            }
        }
    }
}

impl std::error::Error for FanError {}

impl From<std::io::Error> for FanError {
    fn from(e: std::io::Error) -> Self {
        FanError::Io(e)
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn pts(pairs: &[(i32, i32)]) -> Vec<FanCurvePoint> {
        pairs.iter().map(|&(t, d)| FanCurvePoint { temperature: t, duty: d }).collect()
    }

    #[test]
    fn interpolates_b908_gaming_curve() {
        // B908 Gaming/Cpu first segments: 50C:20% 66C:40% 82C:45%.
        let p = pts(&[(50, 20), (66, 40), (82, 45)]);
        assert_eq!(duty_for_temp(&p, 20), 20); // clamp below
        assert_eq!(duty_for_temp(&p, 50), 20); // exact point
        assert_eq!(duty_for_temp(&p, 58), 30); // midpoint 50->66
        assert_eq!(duty_for_temp(&p, 66), 40);
        assert_eq!(duty_for_temp(&p, 95), 45); // clamp above
    }

    #[test]
    fn validates_curves() {
        assert_eq!(validate_curve(&[]), Err(CurveError::Empty));
        assert_eq!(
            validate_curve(&pts(&[(60, 20), (50, 30)])),
            Err(CurveError::TempsNotAscending)
        );
        assert_eq!(
            validate_curve(&pts(&[(50, 20), (60, 120)])),
            Err(CurveError::DutyOutOfRange(120))
        );
        assert!(validate_curve(&pts(&[(50, 20), (95, 100)])).is_ok());
    }

    #[test]
    fn duty_to_pwm_endpoints() {
        assert_eq!(duty_to_pwm(0), 0);
        assert_eq!(duty_to_pwm(100), 255);
        assert_eq!(duty_to_pwm(50), 128);
    }

    #[test]
    fn tach_conversions() {
        assert_eq!(rpm_from_count(0), 0);
        assert_eq!(rpm_from_count(1350), 1000);
        assert_eq!(rpm_from_count(675), 2000);
        assert!((pwm_to_duty(255) - 100.0).abs() < 0.01);
        assert!((pwm_to_duty(0) - 0.0).abs() < 0.01);
    }

    #[test]
    fn duty_percent_to_byte_matches_vendor() {
        // Round(duty/100*255): Gaming 20% -> 51 (observed live on fan1).
        assert_eq!(duty_percent_to_byte(20), 51);
        assert_eq!(duty_percent_to_byte(0), 0);
        assert_eq!(duty_percent_to_byte(100), 255);
        assert_eq!(duty_percent_to_byte(75), 191);
    }

    #[test]
    fn model_candidates_bridge_dmi_to_vendor_keys() {
        let c = model_candidates("B250 Gaming Nightblade MI3 (MS-B908)");
        assert_eq!(c, vec!["B250 Gaming Nightblade MI3 (MS-B908)", "MS-B908", "B908"]);
        assert_eq!(model_candidates("B908"), vec!["B908"]);
    }

    #[test]
    fn detects_driver_state_from_fixtures() {
        let mut base = std::env::temp_dir();
        base.push(format!("msi-gc-fan-test-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let module = base.join("module");
        let hwmon = base.join("hwmon");
        let chip = hwmon.join("hwmon0");
        std::fs::create_dir_all(&module).unwrap();
        std::fs::create_dir_all(&chip).unwrap();
        std::fs::write(chip.join("name"), "nct6685\n").unwrap();
        let st = driver_status_from(&module, &hwmon);
        assert!(st.module_loaded);
        assert_eq!(st.nct_chips.len(), 1);
        assert!(st.ready());
        let _ = std::fs::remove_dir_all(&base);
        // Missing roots: not loaded, not ready, no panic.
        let st = driver_status_from(&base.join("no-module"), &base.join("no-hwmon"));
        assert!(!st.ready());
    }

    #[test]
    fn apply_refused_without_gate_before_touching_hardware() {
        let mut base = std::env::temp_dir();
        base.push(format!("msi-gc-fan-guard-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let chip = base.join("hwmon0");
        std::fs::create_dir_all(&chip).unwrap();
        std::fs::write(chip.join("pwm1_enable"), "2\n").unwrap();
        std::fs::write(chip.join("pwm1"), "150\n").unwrap();
        let err = PwmGuard::apply(WriteGate::read_only(), &base, 100).unwrap_err();
        assert!(matches!(err, FanError::Safety(SafetyError::WritesDisabled)));
        // Untouched: refusal precedes IO.
        assert_eq!(std::fs::read_to_string(chip.join("pwm1")).unwrap(), "150\n");
        let _ = std::fs::remove_dir_all(&base);
    }

    #[test]
    fn guard_applies_and_restores_on_fake_hwmon() {
        let mut base = std::env::temp_dir();
        base.push(format!("msi-gc-fan-restore-{}", std::process::id()));
        let _ = std::fs::remove_dir_all(&base);
        let chip = base.join("hwmon0");
        std::fs::create_dir_all(&chip).unwrap();
        std::fs::write(chip.join("pwm1_enable"), "2\n").unwrap();
        std::fs::write(chip.join("pwm1"), "150\n").unwrap();
        // Gate opened, but tests run non-root: PwmGuard::apply on a temp dir
        // is writable, so this exercises the real apply/restore cycle.
        // (Gate still requires root — bypass by testing as root OR accept
        // RequiresRoot. Handle both like the core safety test.)
        let gate = WriteGate::with_writes_allowed(true);
        match gate.check("fan.apply") {
            Ok(()) => {
                let guard = PwmGuard::apply(gate, &base, 100).unwrap();
                assert_eq!(std::fs::read_to_string(chip.join("pwm1")).unwrap(), "100");
                guard.restore().unwrap();
                assert_eq!(std::fs::read_to_string(chip.join("pwm1")).unwrap(), "150\n");
                assert_eq!(std::fs::read_to_string(chip.join("pwm1_enable")).unwrap(), "2\n");
            }
            Err(SafetyError::RequiresRoot) => {
                // Non-root CI: apply must refuse with RequiresRoot.
                assert!(matches!(
                    PwmGuard::apply(gate, &base, 100).unwrap_err(),
                    FanError::Safety(SafetyError::RequiresRoot)
                ));
            }
            Err(SafetyError::WritesDisabled) => panic!("opened gate must not report WritesDisabled"),
        }
        let _ = std::fs::remove_dir_all(&base);
    }
}

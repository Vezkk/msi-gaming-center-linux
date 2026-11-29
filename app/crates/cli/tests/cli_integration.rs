// SPDX-License-Identifier: MIT
use std::process::Command;

#[test]
fn test_cli_model_command() {
    if !std::path::Path::new("/sys/class/dmi/id").exists() {
        return;
    }
    let output = Command::new(env!("CARGO_BIN_EXE_msi-gc"))
        .arg("model")
        .output()
        .expect("failed to execute msi-gc");
    assert!(output.status.success());
    let stdout = String::from_utf8_lossy(&output.stdout);
    assert!(stdout.contains("vendor="));
    assert!(stdout.contains("product="));
}

#[test]
fn test_cli_model_json() {
    if !std::path::Path::new("/sys/class/dmi/id").exists() {
        return;
    }
    let output = Command::new(env!("CARGO_BIN_EXE_msi-gc"))
        .args(["model", "--json"])
        .output()
        .expect("failed to execute msi-gc");
    assert!(output.status.success());
    let stdout = String::from_utf8_lossy(&output.stdout);
    assert!(stdout.contains("\"vendor\""));
    assert!(stdout.contains("\"product\""));
}

#[test]
fn test_cli_sensors_command() {
    let output = Command::new(env!("CARGO_BIN_EXE_msi-gc"))
        .arg("sensors")
        .output()
        .expect("failed to execute msi-gc");
    assert!(output.status.success());
}

#[test]
fn test_cli_fan_curves_json() {
    let output = Command::new(env!("CARGO_BIN_EXE_msi-gc"))
        .args(["fan-curves", "--model=B908", "--json"])
        .output()
        .expect("failed to execute msi-gc");
    assert!(output.status.success());
    let stdout = String::from_utf8_lossy(&output.stdout);
    assert!(stdout.contains("B908"));
}

#[test]
fn test_cli_profiles_json() {
    let output = Command::new(env!("CARGO_BIN_EXE_msi-gc"))
        .args(["profiles", "--json"])
        .output()
        .expect("failed to execute msi-gc");
    assert!(output.status.success());
    let stdout = String::from_utf8_lossy(&output.stdout);
    assert!(stdout.contains("\"settings\""));
    assert!(stdout.contains("\"modes\""));
}

#[test]
fn test_cli_games_json() {
    let output = Command::new(env!("CARGO_BIN_EXE_msi-gc"))
        .args(["games", "--json"])
        .output()
        .expect("failed to execute msi-gc");
    assert!(output.status.success());
    let stdout = String::from_utf8_lossy(&output.stdout);
    assert!(stdout.contains("\"name\""));
    assert!(stdout.contains("\"exe\""));
}

#[test]
fn test_cli_fan_eval() {
    let output = Command::new(env!("CARGO_BIN_EXE_msi-gc"))
        .args(["fan", "eval", "--temp=65", "--preset=Balanced", "--json"])
        .output()
        .expect("failed to execute msi-gc");
    assert!(output.status.success());
    let stdout = String::from_utf8_lossy(&output.stdout);
    assert!(stdout.contains("\"temperature\":65"));
    assert!(stdout.contains("\"duty\":50"));
}

#[test]
fn test_cli_fan_curve_preset() {
    let output = Command::new(env!("CARGO_BIN_EXE_msi-gc"))
        .args(["fan", "curve", "--preset=Silent", "--json"])
        .output()
        .expect("failed to execute msi-gc");
    assert!(output.status.success());
    let stdout = String::from_utf8_lossy(&output.stdout);
    assert!(stdout.contains("normalized_7_points"));
}

#[test]
fn test_cli_led_set_dry_run() {
    let output = Command::new(env!("CARGO_BIN_EXE_msi-gc"))
        .args([
            "led",
            "set",
            "--bus=superio",
            "--rgb=ff2200",
            "--mode=1",
            "--dry-run",
        ])
        .output()
        .expect("failed to execute msi-gc");
    assert!(output.status.success());
    let stdout = String::from_utf8_lossy(&output.stdout);
    assert!(stdout.contains("dry-run superio set"));
}

#[test]
fn test_cli_bad_args_exit_code_2() {
    let output = Command::new(env!("CARGO_BIN_EXE_msi-gc"))
        .args(["led", "set", "--rgb=badhex"])
        .output()
        .expect("failed to execute msi-gc");
    assert_eq!(output.status.code(), Some(2));
}

#[test]
fn test_cli_fan_thermal_safety_refused() {
    let output = Command::new(env!("CARGO_BIN_EXE_msi-gc"))
        .args(["fan", "apply", "--custom-points=30:0,100:10", "--dry-run"])
        .output()
        .expect("failed to execute msi-gc");
    assert!(!output.status.success());
    let stderr = String::from_utf8_lossy(&output.stderr);
    assert!(stderr.contains("thermal safety") || stderr.contains("refused"));
}

#[test]
fn test_cli_fan_status_alias() {
    let output = Command::new(env!("CARGO_BIN_EXE_msi-gc"))
        .args(["fan", "status"])
        .output()
        .expect("failed to execute msi-gc");
    let stderr = String::from_utf8_lossy(&output.stderr);
    assert!(!stderr.contains("unknown fan subcommand: status"));
}

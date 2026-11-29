// SPDX-License-Identifier: MIT
//! `msi-gc` — MSI Gaming Center Linux CLI.

pub mod args;
pub mod commands;
pub mod state;

use args::{parse_args, usage, Command, EXIT_USAGE_ERROR};

fn main() {
    let raw_args: Vec<String> = std::env::args().skip(1).collect();
    if raw_args.is_empty() {
        usage();
    }

    let parsed = match parse_args(raw_args) {
        Ok(p) => p,
        Err(err) => {
            eprintln!("{err}");
            std::process::exit(EXIT_USAGE_ERROR);
        }
    };

    let exit_code = match parsed.command {
        Some(Command::Model) => commands::model::execute(&parsed),
        Some(Command::Sensors) => commands::sensors::execute(&parsed),
        Some(Command::FanCurves) => commands::fan_curves::execute(&parsed),
        Some(Command::Profiles) => commands::profiles::execute(&parsed),
        Some(Command::Games) => commands::games::execute(&parsed),
        Some(Command::Led(ref sub)) => commands::led::execute(&parsed, sub),
        Some(Command::Fan(ref sub)) => commands::fan::execute(&parsed, sub),
        None => usage(),
    };

    std::process::exit(exit_code);
}

#[cfg(test)]
mod tests {
    use super::args::parse_args;
    use super::state::*;
    use msi_gc_core::fanconfig;
    use msi_gc_fan as fan;
    use msi_gc_superio as sio;

    #[test]
    fn led_state_parse_roundtrip() {
        assert_eq!(
            parse_led_state_text("rgb=ff0000\nmode=2\n"),
            Some(((255, 0, 0), 2))
        );
        assert_eq!(
            parse_led_state_text("rgb=00ff00\nmode=0\n"),
            Some(((0, 255, 0), 0))
        );
        assert_eq!(parse_led_state_text("garbage"), None);
        assert_eq!(parse_led_state_text("rgb=zzzzzz\nmode=0\n"), None);
        assert_eq!(parse_led_state_text("rgb=00ff00\nmode=9\n"), None);
    }

    #[test]
    fn led_status_format_matches_spec() {
        let sio_st = sio::SioLedStatus {
            engine_enabled: true,
            sw_control: true,
            output_enabled: true,
            mode: 0,
            color: (0x40, 0x00, 0x00),
            hdd_led_enabled: true,
            reg0: 0xa8,
            reg22: 0x00,
        };
        assert_eq!(
            format_superio_status(&sio_st),
            "bus=superio rgb_on=true mode=0 rgb=400000 hdd_on=true reg0=0xa8 reg22=0x00\n"
        );

        assert_eq!(
            format_hid_status((0x40, 0x00, 0x00), 0, true),
            "bus=hid rgb_on=true mode=0 rgb=400000 hdd_on=true\n"
        );
    }

    #[test]
    fn test_fan_curve_presets_and_custom_serialization() {
        let balanced = fan::preset_balanced();
        assert_eq!(balanced.knob_mode, "Balanced");
        assert_eq!(balanced.points.len(), 7);

        let json = balanced.to_json().unwrap();
        assert!(json.contains("\"knob_mode\": \"Balanced\""));
        let recovered = fanconfig::FanCurve::from_json(&json).unwrap();
        assert_eq!(balanced, recovered);

        let custom_pts = fan::parse_custom_points("30:20,50:40,70:60,85:85,95:100").unwrap();
        assert_eq!(custom_pts.len(), 5);
        let eval_duty = fan::duty_for_temp(&custom_pts, 60);
        assert_eq!(eval_duty, 50);
    }

    #[test]
    fn test_args_parsing() {
        let args = parse_args(vec!["model".into(), "--json".into()]).unwrap();
        assert!(args.format_json);

        let args = parse_args(vec![
            "led".into(),
            "set".into(),
            "--rgb=ff00aa".into(),
            "--bus=superio".into(),
            "--mode=2".into(),
            "--dry-run".into(),
        ])
        .unwrap();
        assert_eq!(args.rgb, Some((255, 0, 170)));
        assert_eq!(args.bus, "superio");
        assert_eq!(args.mode, Some(2));
        assert!(args.dry_run);
    }
}

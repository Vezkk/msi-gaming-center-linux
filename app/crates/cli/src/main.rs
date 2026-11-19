//! `msi-gc` — MSI Gaming Center Linux CLI. v1 is read-only by design:
//! sensors, fan-curve database, profiles, game list. No hardware writes.

use msi_gc_core::{fanconfig, model, profiles, sensors};
use msi_gc_core::safety::WriteGate;
use msi_gc_fan::{self as fan};
use msi_gc_led::{self as led};
use msi_gc_superio::{self as sio};
use std::path::PathBuf;

fn fixture(name: &str) -> PathBuf {
    // Cargo lays out: app/crates/cli -> app/fixtures
    let mut p = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    p.push("../../fixtures");
    p.push(name);
    p
}

fn usage() -> ! {
    eprintln!("usage: msi-gc <model|sensors|fan-curves|profiles|games|led|fan> [--model=NAME] [--allow-writes] [--mode=N] [--rgb=RRGGBB] [--bus=hid|superio] [--dry-run] [--knob=NAME] [--name-type=T] [--custom-points=...] [--curve-file=...] [--preset=...] [--temp=N] [--json]");
    std::process::exit(2);
}

/// Print accumulated output, tolerating a closed pipe (e.g. `msi-gc games | head`).
/// A broken pipe is normal Unix behavior, not a crash.
fn emit(text: &str) {
    use std::io::Write;
    let mut out = std::io::BufWriter::new(std::io::stdout());
    if out.write_all(text.as_bytes()).is_err() {
        return;
    }
    let _ = out.flush();
}

fn main() {
    let mut args = std::env::args().skip(1);
    let cmd = args.next().unwrap_or_else(|| usage());
    // Optional flags accepted after any command.
    let mut model_filter: Option<String> = None;
    let mut allow_writes = false;
    let mut subcommand: Option<String> = None;
    let mut mode: Option<u8> = None;
    let mut rgb: Option<(u8, u8, u8)> = None;
    let mut bus = String::from("hid");
    let mut bus_explicit = false;
    let mut dry_run = false;
    let mut knob = String::from("Gaming");
    let mut name_type = String::from("Cpu");
    let mut channel: Option<u8> = None;
    let mut flat: Option<u8> = None;
    let mut poke_reg: Option<u8> = None;
    let mut poke_val: Option<u8> = None;
    let mut hdd: Option<bool> = None;
    let mut custom_points_str: Option<String> = None;
    let mut curve_file: Option<String> = None;
    let mut preset_name: Option<String> = None;
    let mut eval_temp: Option<i32> = None;
    let mut format_json = false;
    for a in args {
        if let Some(name) = a.strip_prefix("--model=") {
            model_filter = Some(name.to_string());
        } else if a == "--allow-writes" {
            allow_writes = true;
        } else if let Some(n) = a.strip_prefix("--mode=") {
            mode = Some(n.parse().unwrap_or_else(|_| {
                eprintln!("bad --mode (0-255)");
                std::process::exit(2);
            }));
        } else if let Some(hex) = a.strip_prefix("--rgb=") {
            rgb = Some(parse_rgb(hex));
        } else if let Some(b) = a.strip_prefix("--bus=") {
            if b != "hid" && b != "superio" {
                eprintln!("bad --bus (want hid|superio)");
                std::process::exit(2);
            }
            bus = b.to_string();
            bus_explicit = true;
        } else if a == "--dry-run" {
            dry_run = true;
        } else if a == "--on" {
            hdd = Some(true);
        } else if a == "--off" {
            hdd = Some(false);
        } else if let Some(r) = a.strip_prefix("--reg=") {
            poke_reg = Some(parse_u8(r, "--reg"));
        } else if let Some(v) = a.strip_prefix("--val=") {
            poke_val = Some(parse_u8(v, "--val"));
        } else if let Some(k) = a.strip_prefix("--knob=") {
            knob = k.to_string();
        } else if let Some(t) = a.strip_prefix("--name-type=") {
            name_type = t.to_string();
        } else if let Some(c) = a.strip_prefix("--channel=") {
            channel = Some(c.parse().unwrap_or_else(|_| {
                eprintln!("bad --channel (0-7)");
                std::process::exit(2);
            }));
        } else if let Some(d) = a.strip_prefix("--flat=") {
            flat = Some(d.parse().unwrap_or_else(|_| {
                eprintln!("bad --flat (0-100)");
                std::process::exit(2);
            }));
            if flat.unwrap() > 100 {
                eprintln!("bad --flat (0-100)");
                std::process::exit(2);
            }
        } else if let Some(p) = a.strip_prefix("--custom-points=") {
            custom_points_str = Some(p.to_string());
        } else if let Some(cf) = a.strip_prefix("--curve-file=") {
            curve_file = Some(cf.to_string());
        } else if let Some(pr) = a.strip_prefix("--preset=") {
            preset_name = Some(pr.to_string());
        } else if let Some(t) = a.strip_prefix("--temp=") {
            eval_temp = Some(t.parse().unwrap_or_else(|_| {
                eprintln!("bad --temp");
                std::process::exit(2);
            }));
        } else if a == "--json" || a == "--format=json" {
            format_json = true;
        } else if a == "list" || a == "set" || a == "probe" || a == "poke" || a == "hdd" || a == "status" || a == "apply" || a == "detect" || a == "tach" || a == "regs" || a == "restore" || a == "on" || a == "off" || a == "eval" || a == "curve" {
            subcommand = Some(a);
        } else {
            eprintln!("unknown argument: {a}");
            usage();
        }
    }

    match cmd.as_str() {
        "model" => {
            match model::detect() {
                Ok(m) => emit(&format!("vendor={} product={} msi={}\n", m.vendor, m.product, m.is_msi())),
                Err(e) => {
                    eprintln!("model detect failed: {e}");
                    std::process::exit(1);
                }
            }
        }
        "sensors" => {
            let chips = sensors::scan();
            let mut text = String::new();
            if chips.is_empty() {
                text.push_str("no hwmon chips found\n");
            }
            for chip in chips {
                text.push_str(&format!("[{}]\n", chip.name));
                for t in &chip.temps {
                    text.push_str(&format!("  temp {} = {:.1}C\n", t.label, t.celsius));
                }
                for f in &chip.fans {
                    text.push_str(&format!("  fan {} = {} RPM\n", f.label, f.rpm));
                }
            }
            emit(&text);
        }
        "fan-curves" => {
            let xml = std::fs::read_to_string(fixture("fanconfig.xml")).unwrap_or_else(|e| {
                eprintln!("cannot read fixture fanconfig.xml: {e}");
                std::process::exit(1);
            });
            let db = fanconfig::parse(&xml).unwrap_or_else(|e| {
                eprintln!("fanconfig parse failed: {e}");
                std::process::exit(1);
            });
            let show: Vec<&fanconfig::FanConfig> = match &model_filter {
                Some(m) => db.for_model(m),
                None => db.configs.iter().collect(),
            };
            let mut text = format!("fanconfig version={} models={:?}\n", db.version, db.models());
            if show.is_empty() {
                text.push_str("no configs match\n");
            }
            for cfg in show {
                text.push_str(&format!("model={} io={}\n", cfg.model_name, cfg.io_controller));
                for curve in &cfg.curves {
                    let pts: Vec<String> =
                        curve.points.iter().map(|p| format!("{}C:{}%", p.temperature, p.duty)).collect();
                    text.push_str(&format!("  {} / {} : {}\n", curve.knob_mode, curve.name_type, pts.join(" ")));
                }
            }
            emit(&text);
        }
        "profiles" => {
            let xml = std::fs::read_to_string(fixture("gamingprofile.xml")).unwrap_or_else(|e| {
                eprintln!("cannot read fixture gamingprofile.xml: {e}");
                std::process::exit(1);
            });
            let db = profiles::parse_profiles(&xml).unwrap_or_else(|e| {
                eprintln!("profiles parse failed: {e}");
                std::process::exit(1);
            });
            let mut text = String::new();
            for (k, v) in &db.settings {
                text.push_str(&format!("setting {k} = {v}\n"));
            }
            for m in &db.modes {
                text.push_str(&format!(
                    "mode {} scene={} mute={} vol={} oc={} led={}\n",
                    m.name, m.scene, m.mute, m.volume, m.oc, m.led
                ));
            }
            emit(&text);
        }
        "games" => {
            let xml = std::fs::read_to_string(fixture("supports.xml")).unwrap_or_else(|e| {
                eprintln!("cannot read fixture supports.xml: {e}");
                std::process::exit(1);
            });
            let games = profiles::parse_supported_games(&xml).unwrap_or_else(|e| {
                eprintln!("supports parse failed: {e}");
                std::process::exit(1);
            });
            let mut text = String::new();
            for g in &games {
                text.push_str(&format!("{} -> {}\n", g.name, g.exe));
            }
            emit(&text);
        }
        "fan" => match subcommand.as_deref() {
            Some("status") | None => {
                // Read-only: driver state, RPM readings, curve availability.
                let st = fan::driver_status();
                let mut text = String::new();
                text.push_str(&format!(
                    "nct module_loaded={} chips={:?} ready={}\n",
                    st.module_loaded,
                    st.nct_chips,
                    st.ready()
                ));
                if !st.ready() {
                    text.push_str("hint: Super-IO tach works without the driver — run fan tach as root\n");
                }
                let chips = sensors::scan();
                let mut any_fan = false;
                for chip in &chips {
                    for f in &chip.fans {
                        any_fan = true;
                        text.push_str(&format!("{} {} = {} RPM\n", chip.name, f.label, f.rpm));
                    }
                }
                if !any_fan {
                    text.push_str("no fan RPM inputs in hwmon\n");
                }
                // Curve availability for this machine (defaults to detected model).
                let model_name = match &model_filter {
                    Some(m) => m.clone(),
                    None => model::detect().map(|m| m.product).unwrap_or_default(),
                };
                if model_name.is_empty() {
                    text.push_str("model unknown: pass --model=NAME to check curves\n");
                } else {
                    let xml = std::fs::read_to_string(fixture("fanconfig.xml")).unwrap_or_default();
                    match fanconfig::parse(&xml) {
                        Ok(db) => match fan::find_curve(&db, &model_name, &knob, &name_type) {
                            Some((cfg, curve)) => text.push_str(&format!(
                                "curve {model_name} {knob}/{name_type} io={} points={}\n",
                                cfg.io_controller,
                                curve.points.len()
                            )),
                            None => text.push_str(&format!(
                                "no {knob}/{name_type} curve for model {model_name}\n"
                            )),
                        },
                        Err(e) => text.push_str(&format!("fanconfig parse failed: {e}\n")),
                    }
                }
                emit(&text);
            }
            Some("apply") => {
                let custom_pts = if let Some(f) = &curve_file {
                    let content = std::fs::read_to_string(f).unwrap_or_else(|e| {
                        eprintln!("failed to read --curve-file {f}: {e}");
                        std::process::exit(1);
                    });
                    if let Ok(c) = fanconfig::FanCurve::from_json(&content) {
                        Some(c.points)
                    } else {
                        Some(fan::parse_custom_points(&content).unwrap_or_else(|e| {
                            eprintln!("failed to parse curve file points: {e}");
                            std::process::exit(1);
                        }))
                    }
                } else if let Some(pts_str) = &custom_points_str {
                    Some(fan::parse_custom_points(pts_str).unwrap_or_else(|e| {
                        eprintln!("custom points parse failed: {e}");
                        std::process::exit(1);
                    }))
                } else if let Some(pr) = &preset_name {
                    Some(fan::preset_by_name(pr).unwrap_or_else(|| {
                        eprintln!("unknown preset: {pr}");
                        std::process::exit(1);
                    }).points)
                } else {
                    None
                };
                fan_apply(&knob, &name_type, model_filter.as_deref(), allow_writes, dry_run, flat, custom_pts.as_deref());
            }
            Some("curve") => {
                let curve = if let Some(pr) = &preset_name {
                    fan::preset_by_name(pr).unwrap_or_else(|| {
                        eprintln!("unknown preset: {pr} (available: silent, balanced, performance, fullspeed)");
                        std::process::exit(1);
                    })
                } else if let Some(pts_str) = &custom_points_str {
                    let pts = fan::parse_custom_points(pts_str).unwrap_or_else(|e| {
                        eprintln!("custom points parse failed: {e}");
                        std::process::exit(1);
                    });
                    fanconfig::FanCurve {
                        knob_mode: "Custom".to_string(),
                        name_type: name_type.clone(),
                        points: pts,
                        critical: None,
                    }
                } else if let Some(f) = &curve_file {
                    let content = std::fs::read_to_string(f).unwrap_or_else(|e| {
                        eprintln!("failed to read --curve-file {f}: {e}");
                        std::process::exit(1);
                    });
                    if let Ok(c) = fanconfig::FanCurve::from_json(&content) {
                        c
                    } else {
                        let pts = fan::parse_custom_points(&content).unwrap_or_else(|e| {
                            eprintln!("failed to parse curve file points: {e}");
                            std::process::exit(1);
                        });
                        fanconfig::FanCurve {
                            knob_mode: "Custom".to_string(),
                            name_type: name_type.clone(),
                            points: pts,
                            critical: None,
                        }
                    }
                } else {
                    let model_name = match &model_filter {
                        Some(m) => m.clone(),
                        None => model::detect().map(|m| m.product).unwrap_or_else(|_| "B908".to_string()),
                    };
                    let xml = std::fs::read_to_string(fixture("fanconfig.xml")).unwrap_or_default();
                    let db = fanconfig::parse(&xml).unwrap_or_else(|e| {
                        eprintln!("fanconfig parse failed: {e}");
                        std::process::exit(1);
                    });
                    fan::find_curve(&db, &model_name, &knob, &name_type)
                        .map(|(_, c)| c.clone())
                        .unwrap_or_else(|| {
                            eprintln!("no {knob}/{name_type} curve found for {model_name}");
                            std::process::exit(1);
                        })
                };

                if format_json {
                    emit(&format!("{}\n", curve.to_json().unwrap()));
                } else {
                    let pts: Vec<String> = curve.points.iter().map(|p| format!("{}C:{}%", p.temperature, p.duty)).collect();
                    emit(&format!("curve knob={} name_type={} points={}\n", curve.knob_mode, curve.name_type, pts.join(" ")));
                }
            }
            Some("eval") => {
                let temp = eval_temp.unwrap_or(50);
                let points = if let Some(pts_str) = &custom_points_str {
                    fan::parse_custom_points(pts_str).unwrap_or_else(|e| {
                        eprintln!("custom points parse failed: {e}");
                        std::process::exit(1);
                    })
                } else if let Some(pr) = &preset_name {
                    fan::preset_by_name(pr).unwrap_or_else(|| {
                        eprintln!("unknown preset: {pr}");
                        std::process::exit(1);
                    }).points
                } else if let Some(f) = &curve_file {
                    let content = std::fs::read_to_string(f).unwrap_or_else(|e| {
                        eprintln!("failed to read --curve-file {f}: {e}");
                        std::process::exit(1);
                    });
                    if let Ok(c) = fanconfig::FanCurve::from_json(&content) {
                        c.points
                    } else {
                        fan::parse_custom_points(&content).unwrap_or_else(|e| {
                            eprintln!("failed to parse curve file points: {e}");
                            std::process::exit(1);
                        })
                    }
                } else {
                    let model_name = match &model_filter {
                        Some(m) => m.clone(),
                        None => model::detect().map(|m| m.product).unwrap_or_else(|_| "B908".to_string()),
                    };
                    let xml = std::fs::read_to_string(fixture("fanconfig.xml")).unwrap_or_default();
                    let db = fanconfig::parse(&xml).unwrap_or_else(|e| {
                        eprintln!("fanconfig parse failed: {e}");
                        std::process::exit(1);
                    });
                    fan::find_curve(&db, &model_name, &knob, &name_type)
                        .map(|(_, c)| c.points.clone())
                        .unwrap_or_else(|| {
                            eprintln!("no {knob}/{name_type} curve found for {model_name}");
                            std::process::exit(1);
                        })
                };
                let duty = fan::duty_for_temp(&points, temp);
                let approx_rpm = (duty as f64 / 100.0 * 3000.0).round() as u32;
                if format_json {
                    emit(&format!("{{\"temperature\":{temp},\"duty\":{duty},\"approx_rpm\":{approx_rpm}}}\n"));
                } else {
                    emit(&format!("temp={temp}C duty={duty}% approx_rpm={approx_rpm}\n"));
                }
            }
            Some("restore") => {
                let ch = channel.unwrap_or(1);
                fan_restore(fan::control_index(ch), allow_writes);
            }
            Some("regs") => {
                // Raw bank dump for RE (read-only). Defaults: bank 1, 0x00-0x7F.
                // `--reg=`/`--val=` reuse: --reg selects bank, --val selects
                // end register (start is always 0x00).
                let bank = poke_reg.unwrap_or(1);
                let end = poke_val.unwrap_or(0x7F);
                let mut sio = sio::Sio::open().map_err(sio::SioError::from).unwrap_or_else(|e| {
                    eprintln!("fan regs failed: {e}");
                    std::process::exit(1);
                });
                let mut text = format!("bank {bank} regs (read-only):\n");
                for reg in 0x00u8..=end {
                    match sio.read_bank_reg(bank, reg) {
                        Ok(v) => text.push_str(&format!("  0x{reg:02x} = 0x{v:02x} ({v:3})\n")),
                        Err(e) => {
                            eprintln!("fan regs failed at 0x{reg:02x}: {e}");
                            std::process::exit(1);
                        }
                    }
                }
                emit(&text);
            }
            Some("tach") => {                // Read-only fan tach + PWM dump (bank 1, vendor register map).
                let mut sio = sio::Sio::open().map_err(sio::SioError::from).unwrap_or_else(|e| {
                    eprintln!("fan tach failed: {e}");
                    std::process::exit(1);
                });
                let mut text = String::from("fan tach (bank 1, read-only):\n");
                for i in 0..sio::Sio::FAN_CHANNELS {
                    let count = sio.read_fan_count(i).unwrap_or_else(|e| {
                        eprintln!("fan tach failed at channel {i}: {e}");
                        std::process::exit(1);
                    });
                    let pwm = sio.read_fan_pwm(i).unwrap_or_else(|e| {
                        eprintln!("fan tach failed at pwm {i}: {e}");
                        std::process::exit(1);
                    });
                    match (count, pwm) {
                        (Some(c), Some(p)) => text.push_str(&format!(
                            "  fan{i}: count={c:5} rpm={:5} pwm={p:3} ({:.0}%)\n",
                            fan::rpm_from_count(c),
                            fan::pwm_to_duty(p)
                        )),
                        _ => text.push_str(&format!("  fan{i}: absent\n")),
                    }
                }
                emit(&text);
            }
            Some("detect") => {                // Read-only Super-IO chip detect (config ports, no data writes).
                let mut sio = sio::Sio::open().map_err(sio::SioError::from).unwrap_or_else(|e| {
                    eprintln!("fan detect failed: {e}");
                    std::process::exit(1);
                });
                match sio.detect_chips() {
                    Ok(chips) => {
                        let mut text = String::new();
                        if chips.is_empty() {
                            text.push_str("no Super-IO chip answered at 0x2E/0x4E\n");
                        }
                        for c in &chips {
                            text.push_str(&format!(
                                "cfg=0x{:02x} id=0x{:04x}\n",
                                c.cfg_port,
                                c.id()
                            ));
                        }
                        emit(&text);
                    }
                    Err(e) => {
                        eprintln!("fan detect failed: {e}");
                        std::process::exit(1);
                    }
                }
            }
            _ => usage(),
        },
        "led" => match subcommand.as_deref() {
            Some("status") => {
                let effective_bus = if bus_explicit {
                    bus.as_str()
                } else if sio::Sio::open().is_ok() {
                    "superio"
                } else {
                    "hid"
                };

                if effective_bus == "superio" {
                    let mut sio_dev = sio::Sio::open().map_err(sio::SioError::from).unwrap_or_else(|e| {
                        eprintln!("led status failed: {e}");
                        std::process::exit(1);
                    });
                    let st = sio_dev.read_led_status().unwrap_or_else(|e| {
                        eprintln!("led status failed: {e}");
                        std::process::exit(1);
                    });
                    emit(&format_superio_status(&st));
                } else {
                    let (rgb, mode) = led_state_load().unwrap_or(((0, 0, 0), 1));
                    emit(&format_hid_status(rgb, mode, true));
                }
            }
            Some("list") | None => {
                let devs = led::scan();
                let mut text = String::new();
                if devs.is_empty() {
                    text.push_str("no HID devices found\n");
                }
                for d in &devs {
                    text.push_str(&format!(
                        "{} vid={:04x} pid={:04x} msi-led={} name={}\n",
                        d.node.display(),
                        d.vid,
                        d.pid,
                        d.is_msi_led(),
                        d.name
                    ));
                }
                emit(&text);
            }
            Some("set") => {
                let (r, g, b) = rgb.unwrap_or_else(|| {
                    eprintln!("led set needs --rgb=RRGGBB");
                    std::process::exit(2);
                });
                if bus == "superio" {
                    superio_set(r, g, b, mode.unwrap_or(0), allow_writes, dry_run);
                    return;
                }
                let hid_mode = mode.unwrap_or(1);
                if dry_run {
                    // HID dry-run: show the exact bytes without touching hardware.
                    let report = led::build_report(hid_mode, r, g, b);
                    let preamble = led::build_preamble();
                    let write = led::build_hid_write(&report);
                    let mut text = String::from("dry-run hid set (no hardware touched):\n");
                    text.push_str(&format!("  preamble: {}\n", hex(&preamble)));
                    text.push_str(&format!("  report:   {}\n", hex(&report)));
                    text.push_str(&format!("  hid-write (33B): {}\n", hex(&write)));
                    emit(&text);
                    return;
                }
                let devs = led::scan();
                let target = devs.iter().find(|d| d.is_msi_led()).unwrap_or_else(|| {
                    eprintln!("no MSI LED controller found (see: msi-gc led list)");
                    std::process::exit(1);
                });
                let gate = WriteGate::with_writes_allowed(allow_writes);
                let ctl = led::LedController::open(gate, led::HidDevice {
                    node: target.node.clone(),
                    vid: target.vid,
                    pid: target.pid,
                    name: target.name.clone(),
                });
                match ctl.set_color(hid_mode, r, g, b) {
                    Ok(()) => emit("led report sent\n"),
                    Err(e) => {
                        eprintln!("led set failed: {e}");
                        std::process::exit(1);
                    }
                }
            }
            Some("hdd") => {
                // HDD activity LED on/off (bank 8, reg 0x22; bit 7 = disable).
                let on = hdd.unwrap_or_else(|| {
                    eprintln!("led hdd needs --on or --off");
                    std::process::exit(2);
                });
                if dry_run {
                    emit(&format!(
                        "dry-run hdd {} (no hardware touched): W(0xA00,FF); W(0xA00,08); W(0xA01,22); W(0xA02,{})\n",
                        if on { "on" } else { "off" },
                        if on { "00" } else { "80" }
                    ));
                    return;
                }
                let gate = WriteGate::with_writes_allowed(allow_writes);
                if let Err(e) = gate.check("led.superio.write") {
                    eprintln!("led hdd failed: {e}");
                    std::process::exit(1);
                }
                match model::detect() {
                    Ok(m) if m.is_msi() => {}
                    Ok(m) => {
                        eprintln!("led hdd refused: not an MSI machine (vendor={} product={})", m.vendor, m.product);
                        std::process::exit(1);
                    }
                    Err(e) => {
                        eprintln!("led hdd refused: model detect failed: {e}");
                        std::process::exit(1);
                    }
                }
                let mut sio_dev = sio::Sio::open().map_err(sio::SioError::from).unwrap_or_else(|e| {
                    eprintln!("led hdd failed: {e}");
                    std::process::exit(1);
                });
                match sio_dev.set_hdd_led(gate, on) {
                    Ok(()) => emit(&format!("hdd led {}\n", if on { "on" } else { "off" })),
                    Err(e) => {
                        eprintln!("led hdd failed: {e}");
                        std::process::exit(1);
                    }
                }
            }
            Some("on") | Some("off") => {
                // `led off` = vendor `LEDoff`: enable SW control, zero colors,
                // mask reg 0 with AND 0x68. `led on` restores the stashed
                // color+mode via the SetColor sequence (fallback: bit-3 only).
                // Super-IO only; Super-IO path requires `--bus=superio`
                // (the HID MCU wants its own protocol).
                if bus != "superio" {
                    eprintln!("led on/off needs --bus=superio (hid path: use led set --rgb=000000)");
                    std::process::exit(2);
                }
                let on = subcommand.as_deref() == Some("on");
                if dry_run {
                    emit(&format!(
                        "dry-run superio led {} (no hardware touched): {}\n",
                        if on { "on" } else { "off" },
                        if on {
                            "restore stashed color+mode via SetColor sequence (fails closed with no stash)"
                        } else {
                            "LEDoff: enable SW ctl; W(0xA01,02..04)=0; W(0xA01,00); R(0xA02) AND 68"
                        }
                    ));
                    return;
                }
                let gate = WriteGate::with_writes_allowed(allow_writes);
                if let Err(e) = gate.check("led.superio.write") {
                    eprintln!("led {} failed: {}", if on { "on" } else { "off" }, e);
                    std::process::exit(1);
                }
                match model::detect() {
                    Ok(m) if m.is_msi() => {}
                    Ok(m) => {
                        eprintln!(
                            "led {} refused: not an MSI machine (vendor={} product={})",
                            if on { "on" } else { "off" },
                            m.vendor,
                            m.product
                        );
                        std::process::exit(1);
                    }
                    Err(e) => {
                        eprintln!("led {} refused: model detect failed: {e}", if on { "on" } else { "off" });
                        std::process::exit(1);
                    }
                }
                let mut sio_dev = sio::Sio::open().map_err(sio::SioError::from).unwrap_or_else(|e| {
                    eprintln!("led {} failed: {}", if on { "on" } else { "off" }, e);
                    std::process::exit(1);
                });
                if on {
                    // Vendor "on" is a restore: re-apply the color+mode the
                    // last `led off` stashed. Without a stash there is nothing
                    // verified to restore (bit 3 alone is not the power gate),
                    // so fail closed and point at `led set`.
                    match led_state_load() {
                        Some(((r, g, b), mode)) => {
                            if let Err(e) = sio_dev.set_color(gate, (r, g, b), mode) {
                                eprintln!("led on failed: {e}");
                                std::process::exit(1);
                            }
                            match (sio_dev.read_bank_reg(8, 0x00), sio_dev.read_color()) {
                                (Ok(v), Ok((vr, vg, vb))) => {
                                    if (vr, vg, vb) != (r, g, b) {
                                        eprintln!("led on incomplete: colors not restored (want {r},{g},{b} got {vr},{vg},{vb}), reg0=0x{v:02x}");
                                        std::process::exit(1);
                                    }
                                    if (v & 0x80) == 0 || (v & 0x03) != mode {
                                        eprintln!("led on incomplete: mode/engine bits wrong (want mode={mode} engine=1 got reg0=0x{v:02x})");
                                        std::process::exit(1);
                                    }
                                    emit(&format!(
                                        "superio led on ok, restored rgb=({r},{g},{b}) mode={mode}, reg0=0x{v:02x} verify_colors_match=true\n"
                                    ));
                                }
                                _ => {
                                    eprintln!("led on applied but read-back failed");
                                    std::process::exit(1);
                                }
                            }
                        }
                        None => {
                            eprintln!("led on failed: no stored color to restore (never offed on this machine); run `led set --bus=superio --rgb=RRGGBB --mode=N --allow-writes`");
                            std::process::exit(1);
                        }
                    }
                    return;
                }
                // off: stash the current color+mode first, then vendor `LEDoff`.
                let stashed = led_state_save(&mut sio_dev);
                if let Err(e) = sio_dev.led_off(gate) {
                    eprintln!("led off failed: {e}");
                    std::process::exit(1);
                }
                match (sio_dev.read_bank_reg(8, 0x00), sio_dev.read_color()) {
                    (Ok(v), Ok((vr, vg, vb))) => {
                        if (vr, vg, vb) != (0, 0, 0) {
                            eprintln!("led off incomplete: colors not zeroed (want 0,0,0 got {vr},{vg},{vb}), reg0=0x{v:02x}");
                            std::process::exit(1);
                        }
                        if (v & 0x80) != 0 || (v & 0x03) != 0 {
                            eprintln!("led off incomplete: mode/engine bits not parked (want engine=0 mode=0 got reg0=0x{v:02x})");
                            std::process::exit(1);
                        }
                        emit(&format!(
                            "superio led off ok, reg0=0x{v:02x} rgb=({vr},{vg},{vb}) verify_colors_zeroed=true{}\n",
                            if stashed { ", color+mode stashed for led on" } else { "" }
                        ));
                    }
                    _ => {
                        eprintln!("led off applied but read-back failed");
                        std::process::exit(1);
                    }
                }
            }
            Some("poke") => {                // Expert diagnostics: raw bank-8 register write + read-back.
                // Same gates as set (write intent, root, MSI model).
                let reg = poke_reg.unwrap_or_else(|| {
                    eprintln!("led poke needs --reg=0xNN");
                    std::process::exit(2);
                });
                let val = poke_val.unwrap_or_else(|| {
                    eprintln!("led poke needs --val=0xMM");
                    std::process::exit(2);
                });
                if dry_run {
                    emit(&format!("dry-run poke reg=0x{reg:02x} val=0x{val:02x} (no hardware touched)\n"));
                    return;
                }
                let gate = WriteGate::with_writes_allowed(allow_writes);
                if let Err(e) = gate.check("led.superio.write") {
                    eprintln!("led poke failed: {e}");
                    std::process::exit(1);
                }
                match model::detect() {
                    Ok(m) if m.is_msi() => {}
                    Ok(m) => {
                        eprintln!("led poke refused: not an MSI machine (vendor={} product={})", m.vendor, m.product);
                        std::process::exit(1);
                    }
                    Err(e) => {
                        eprintln!("led poke refused: model detect failed: {e}");
                        std::process::exit(1);
                    }
                }
                let mut sio_dev = sio::Sio::open().map_err(sio::SioError::from).unwrap_or_else(|e| {
                    eprintln!("led poke failed: {e}");
                    std::process::exit(1);
                });
                match sio_dev.write_reg(gate, reg, val) {
                    Ok(()) => {}
                    Err(e) => {
                        eprintln!("led poke failed: {e}");
                        std::process::exit(1);
                    }
                }
                match sio_dev.read_reg(reg) {
                    Ok(back) => emit(&format!("poke ok: reg=0x{reg:02x} wrote=0x{val:02x} readback=0x{back:02x}\n")),
                    Err(e) => {
                        eprintln!("led poke applied but read-back failed: {e}");
                        std::process::exit(1);
                    }
                }
            }
            Some("probe") => {                // Read-only Super-IO LED register dump. Never writes.
                let mut sio = sio::Sio::open().map_err(sio::SioError::from).unwrap_or_else(|e| {
                    eprintln!("led probe failed: {e}");
                    std::process::exit(1);
                });
                let mut text = String::from("superio led regs (0x00-0x1f, read-only):\n");
                for reg in 0x00u8..=0x1Fu8 {
                    match sio.read_reg(reg) {
                        Ok(v) => text.push_str(&format!("  0x{reg:02x} = 0x{v:02x} ({v:3})\n")),
                        Err(e) => {
                            eprintln!("led probe failed at 0x{reg:02x}: {e}");
                            std::process::exit(1);
                        }
                    }
                }
                match sio.read_color() {
                    Ok((r, g, b)) => text.push_str(&format!("led color rgb=({r},{g},{b}) (regs 0x02-0x04)\n")),
                    Err(e) => {
                        eprintln!("led probe zones failed: {e}");
                        std::process::exit(1);
                    }
                }
                emit(&text);
            }
            _ => usage(),
        },
        _ => usage(),
    }
}

fn parse_rgb(hex: &str) -> (u8, u8, u8) {
    let h = hex.trim_start_matches('#');
    if h.len() != 6 || !h.bytes().all(|b| b.is_ascii_hexdigit()) {
        eprintln!("bad --rgb (want RRGGBB hex)");
        std::process::exit(2);
    }
    let v = u32::from_str_radix(h, 16).unwrap();
    (((v >> 16) & 0xFF) as u8, ((v >> 8) & 0xFF) as u8, (v & 0xFF) as u8)
}

/// Parse a `0xNN` or decimal byte for `--reg`/`--val`.
fn parse_u8(text: &str, flag: &str) -> u8 {
    let t = text.strip_prefix("0x").or(text.strip_prefix("0X")).unwrap_or(text);
    u8::from_str_radix(t, if text.starts_with("0x") || text.starts_with("0X") { 16 } else { 10 })
        .unwrap_or_else(|_| {
            eprintln!("bad {flag} (want 0x00-0xFF or 0-255)");
            std::process::exit(2);
        })
}

/// Space-separated lowercase hex of a byte slice (for --dry-run output).
fn hex(data: &[u8]) -> String {
    data.iter().map(|b| format!("{b:02x}")).collect::<Vec<_>>().join(" ")
}

/// Stash for `led off` → `led on` color+mode restore. Cache file written by
/// the root CLI; path overridable with `MSI_GC_STATE`.
fn led_state_path() -> Option<std::path::PathBuf> {
    if let Ok(p) = std::env::var("MSI_GC_STATE") {
        if !p.is_empty() {
            return Some(std::path::PathBuf::from(p));
        }
    }
    let base = std::env::var("XDG_CACHE_HOME").ok().filter(|v| !v.is_empty())
        .or_else(|| std::env::var("HOME").ok().map(|h| format!("{h}/.cache")))?;
    Some(std::path::PathBuf::from(base).join("msi-gc/led-state"))
}

/// Save color+mode before `led off`. Best-effort: a failure only downgrades
/// a later `led on` to a closed failure. Never clobbers a good stash with
/// black: a redundant `led off` when already `(0,0,0)` keeps the previous
/// restore color.
fn led_state_save(sio: &mut sio::Sio) -> bool {
    let Some(path) = led_state_path() else { return false };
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
    let Some(dir) = path.parent() else { return false };
    if std::fs::create_dir_all(dir).is_err() {
        return false;
    }
    std::fs::write(&path, format!("rgb={r:02x}{g:02x}{b:02x}\nmode={mode}\n")).is_ok()
}

/// Load the stashed color+mode for `led on`.
fn led_state_load() -> Option<((u8, u8, u8), u8)> {
    let text = std::fs::read_to_string(led_state_path()?).ok()?;
    parse_led_state_text(&text)
}

/// Parse the `led-state` file format. Invalid or out-of-range values drop
/// the whole stash (caller falls back to the bit-3 path).
fn parse_led_state_text(text: &str) -> Option<((u8, u8, u8), u8)> {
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

fn format_superio_status(st: &sio::SioLedStatus) -> String {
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

fn format_hid_status(rgb: (u8, u8, u8), mode: u8, hdd_on: bool) -> String {
    let rgb_on = rgb != (0, 0, 0);
    format!(
        "bus=hid rgb_on={} mode={} rgb={:02x}{:02x}{:02x} hdd_on={}\n",
        rgb_on,
        mode,
        rgb.0,
        rgb.1,
        rgb.2,
        hdd_on
    )
}

#[test]
fn led_state_parse_roundtrip() {
    assert_eq!(parse_led_state_text("rgb=ff0000\nmode=2\n"), Some(((255, 0, 0), 2)));
    assert_eq!(parse_led_state_text("rgb=00ff00\nmode=0\n"), Some(((0, 255, 0), 0)));
    assert_eq!(parse_led_state_text("garbage"), None);
    assert_eq!(parse_led_state_text("rgb=zzzzzz\nmode=0\n"), None);
    assert_eq!(parse_led_state_text("rgb=00ff00\nmode=9\n"), None, "mode>2 drops the stash");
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
    assert_eq!(eval_duty, 50); // midpoint between (50, 40) and (70, 60)
}

/// Fan curve apply path. Safety order: curve validation first (pure), then
/// gate (incl. root), then MSI model match, then driver readiness, then PWM
/// IO under [`fan::PwmGuard`] (failsafe restore). `--dry-run` prints the
/// temp→duty→pwm table without any gate, model, or IO requirement.
fn fan_apply(
    knob: &str,
    name_type: &str,
    model_override: Option<&str>,
    allow_writes: bool,
    dry_run: bool,
    flat: Option<u8>,
    custom_points: Option<&[fanconfig::FanCurvePoint]>,
) {
    let xml = std::fs::read_to_string(fixture("fanconfig.xml")).unwrap_or_else(|e| {
        eprintln!("cannot read fixture fanconfig.xml: {e}");
        std::process::exit(1);
    });
    let db = fanconfig::parse(&xml).unwrap_or_else(|e| {
        eprintln!("fanconfig parse failed: {e}");
        std::process::exit(1);
    });
    let detected_model = model::detect().map(|m| m.product).ok();
    let model_name = match model_override {
        Some(m) => m.to_string(),
        None => detected_model.clone().unwrap_or_else(|| "B908".to_string()),
    };

    let (channel, io, curve_points, label) = if let Some(pts) = custom_points {
        let norm_pts = fan::normalize_to_hardware_points(pts, 7).unwrap_or_else(|e| {
            eprintln!("fan apply refused: {e}");
            std::process::exit(1);
        });
        let ch = db
            .for_model(&model_name)
            .first()
            .and_then(|cfg| cfg.infos.iter().find(|i| i.name_type == name_type))
            .and_then(|i| i.first_channel())
            .unwrap_or(1);
        let io_ctrl = db
            .for_model(&model_name)
            .first()
            .map(|c| c.io_controller.as_str())
            .unwrap_or("NCT6685D");
        (ch, io_ctrl, norm_pts, format!("{model_name} custom/{name_type}"))
    } else {
        let (cfg, curve) = fan::find_curve(&db, &model_name, knob, name_type).unwrap_or_else(|| {
            eprintln!("fan apply failed: no {knob}/{name_type} curve for model {model_name}");
            std::process::exit(1);
        });
        let norm_pts = fan::normalize_to_hardware_points(&curve.points, 7).unwrap_or_else(|e| {
            eprintln!("fan apply refused: {e}");
            std::process::exit(1);
        });
        let ch = cfg
            .infos
            .iter()
            .find(|i| i.name_type == name_type)
            .and_then(|i| i.first_channel())
            .unwrap_or_else(|| {
                eprintln!("fan apply failed: no FanInfo channel for {name_type}");
                std::process::exit(1);
            });
        (ch, cfg.io_controller.as_str(), norm_pts, format!("{model_name} {knob}/{name_type}"))
    };

    let ci = fan::control_index(channel);
    // Chip-scale curve bytes (vendor: Round(duty/100*255)). `--flat=N`
    // overrides every point (synthetic flat curve = effective manual mode).
    let temps: Vec<u8> = curve_points.iter().map(|p| p.temperature.clamp(0, 255) as u8).collect();
    let duties: Vec<u8> = match flat {
        Some(f) => vec![fan::duty_percent_to_byte(f as i32); curve_points.len()],
        None => curve_points.iter().map(|p| fan::duty_percent_to_byte(p.duty)).collect(),
    };
    // Live-hardware params (bank 9): tolerance 0, critical 95 (Gaming max;
    // vendor default would be 99 — 95 matches the programmed tables).
    let (tolerance, crit_temp, crit_tol) = (0u8, 95u8, 0u8);
    if dry_run {
        let mut text = if let Some(f) = flat {
            format!("dry-run fan apply FLAT {f}% {label} io={io} channel={channel} ci={ci} (no hardware touched):\n")
        } else {
            format!("dry-run fan apply {label} io={io} channel={channel} ci={ci} (no hardware touched):\n")
        };
        for (j, (&t, &d)) in temps.iter().zip(duties.iter()).enumerate() {
            text.push_str(&format!(
                "  point{j}: temp {t}C -> bank11[0x{:02x}], duty {d} -> bank11[0x{:02x}]\n",
                sio::Sio::smartfan_temp_reg(ci, j as u8),
                sio::Sio::smartfan_duty_reg(ci, j as u8)
            ));
        }
        text.push_str(&format!(
            "  bank9: tol[0x{:02x}]={tolerance} enable[0x{ci:02x}]|=0x40 crit[0x{:02x}]={crit_temp} crit-tol[0x{:02x}]={crit_tol}\n",
            sio::Sio::smartfan_tol_reg(ci),
            sio::Sio::smartfan_crit_reg(ci),
            sio::Sio::smartfan_crit_tol_reg(ci)
        ));
        emit(&text);
        return;
    }
    let gate = WriteGate::with_writes_allowed(allow_writes);
    if let Err(e) = gate.check("fan.smartfan.write") {
        eprintln!("fan apply failed: {e}");
        std::process::exit(1);
    }
    match model::detect() {
        Ok(m) if m.is_msi() => {}
        Ok(m) => {
            eprintln!("fan apply refused: not an MSI machine (vendor={} product={})", m.vendor, m.product);
            std::process::exit(1);
        }
        Err(e) => {
            eprintln!("fan apply refused: model detect failed: {e}");
            std::process::exit(1);
        }
    }
    let mut sio_dev = sio::Sio::open().map_err(sio::SioError::from).unwrap_or_else(|e| {
        eprintln!("fan apply failed: {e}");
        std::process::exit(1);
    });
    // Snapshot live slot first, persist for `fan restore`.
    let snap = sio_dev.smartfan_snapshot(ci).unwrap_or_else(|e| {
        eprintln!("fan apply failed: snapshot failed: {e}");
        std::process::exit(1);
    });
    if let Err(e) = write_backup(ci, &snap) {
        eprintln!("fan apply failed: backup failed: {e}");
        std::process::exit(1);
    }
    match sio_dev.smartfan_program(gate, ci, &temps, &duties, tolerance, crit_temp, crit_tol) {
        Ok(st) => {
            // Verify: read back the programmed window + live tach.
            let back = sio_dev.smartfan_snapshot(ci).unwrap_or_else(|e| {
                eprintln!("fan apply: programmed but verify failed: {e}");
                std::process::exit(1);
            });
            let tach = sio_dev.read_fan_count(channel).unwrap_or(None);
            emit(&format!(
                "fan apply ok: channel={channel} ci={ci} points={} status ready6={} busy5={} done4={} verify_table_match={} tach={tach:?} (backup saved; fan restore to revert)\n",
                temps.len(),
                st.ready_bit6,
                st.busy_bit5,
                st.done_bit4,
                back.table == programmed_table(ci, &temps, &duties, &snap.table),
            ));
        }
        Err(e) => {
            eprintln!("fan apply failed: {e}");
            std::process::exit(1);
        }
    }
}

/// Expected bank-11 window after programming (temps/duties overlaid on the
/// previous snapshot for untouched slots).
fn programmed_table(ci: u8, temps: &[u8], duties: &[u8], prev: &[u8]) -> Vec<u8> {
    let mut out = prev.to_vec();
    for (j, (&t, &d)) in temps.iter().zip(duties.iter()).enumerate() {
        let j = j as u8;
        let tr = sio::Sio::smartfan_temp_reg(ci, j) as usize - sio::Sio::SMARTFAN_STRIDE as usize * ci as usize;
        let dr = sio::Sio::smartfan_duty_reg(ci, j) as usize - sio::Sio::SMARTFAN_STRIDE as usize * ci as usize;
        if tr < out.len() {
            out[tr] = t;
        }
        if dr < out.len() {
            out[dr] = d;
        }
    }
    out
}

/// Backup path for a SmartFan slot snapshot.
fn backup_path(ci: u8) -> std::path::PathBuf {
    let mut dir = std::env::var("XDG_CACHE_HOME")
        .map(std::path::PathBuf::from)
        .unwrap_or_else(|_| {
            let mut h = std::path::PathBuf::from(std::env::var("HOME").unwrap_or_else(|_| "/tmp".into()));
            h.push(".cache");
            h
        });
    dir.push("msi-gc");
    dir.push(format!("smartfan-ci{ci}.bin"));
    dir
}

/// Persist a snapshot (magic `MSF1` + ci + table + flag/tol/crit/crit_tol).
fn write_backup(ci: u8, snap: &sio::SmartFanSlot) -> std::io::Result<()> {
    let path = backup_path(ci);
    if let Some(parent) = path.parent() {
        std::fs::create_dir_all(parent)?;
    }
    let mut buf = vec![b'M', b'S', b'F', b'1', ci, snap.table.len() as u8];
    buf.extend_from_slice(&snap.table);
    buf.extend_from_slice(&[snap.flag, snap.tolerance, snap.crit_temp, snap.crit_tol]);
    std::fs::write(&path, buf)
}

/// Load a backup written by [`write_backup`].
fn read_backup(ci: u8) -> std::io::Result<sio::SmartFanSlot> {
    let buf = std::fs::read(backup_path(ci))?;
    if buf.len() < 6 || &buf[0..4] != b"MSF1" || buf[4] != ci {
        return Err(std::io::Error::new(std::io::ErrorKind::InvalidData, "bad backup file"));
    }
    let n = buf[5] as usize;
    if buf.len() != 6 + n + 4 {
        return Err(std::io::Error::new(std::io::ErrorKind::InvalidData, "bad backup length"));
    }
    Ok(sio::SmartFanSlot {
        ci,
        table: buf[6..6 + n].to_vec(),
        flag: buf[6 + n],
        tolerance: buf[6 + n + 1],
        crit_temp: buf[6 + n + 2],
        crit_tol: buf[6 + n + 3],
    })
}

/// `fan restore`: write back the slot snapshot saved by `fan apply`.
fn fan_restore(ci: u8, allow_writes: bool) {
    let snap = read_backup(ci).unwrap_or_else(|e| {
        eprintln!("fan restore failed: no backup for ci{ci} ({e})");
        std::process::exit(1);
    });
    let gate = WriteGate::with_writes_allowed(allow_writes);
    if let Err(e) = gate.check("fan.smartfan.write") {
        eprintln!("fan restore failed: {e}");
        std::process::exit(1);
    }
    match model::detect() {
        Ok(m) if m.is_msi() => {}
        Ok(m) => {
            eprintln!("fan restore refused: not an MSI machine (vendor={} product={})", m.vendor, m.product);
            std::process::exit(1);
        }
        Err(e) => {
            eprintln!("fan restore refused: model detect failed: {e}");
            std::process::exit(1);
        }
    }
    let mut sio_dev = sio::Sio::open().map_err(sio::SioError::from).unwrap_or_else(|e| {
        eprintln!("fan restore failed: {e}");
        std::process::exit(1);
    });
    match sio_dev.smartfan_restore(gate, &snap) {
        Ok(st) => {
            let back = sio_dev.smartfan_snapshot(ci).unwrap_or_else(|e| {
                eprintln!("fan restore: wrote but verify failed: {e}");
                std::process::exit(1);
            });
            emit(&format!(
                "fan restore ok: ci{ci} from {} verify_table_match={} status ready6={} busy5={} done4={}\n",
                backup_path(ci).display(),
                back.table == snap.table
                    && back.flag == snap.flag
                    && back.tolerance == snap.tolerance
                    && back.crit_temp == snap.crit_temp
                    && back.crit_tol == snap.crit_tol,
                st.ready_bit6,
                st.busy_bit5,
                st.done_bit4
            ));
        }
        Err(e) => {
            eprintln!("fan restore failed: {e}");
            std::process::exit(1);
        }
    }
}

/// Super-IO LED set path (this PC's boards). Safety order: gate (incl. root)
/// first, then MSI model match, then hardware IO. `--dry-run` prints the
/// planned register writes without any gate, model, or IO requirement.
/// `mode` (0–2, default 0 = static) selects the vendor effect via
/// `SWControl_SwitchMode`.
fn superio_set(r: u8, g: u8, b: u8, mode: u8, allow_writes: bool, dry_run: bool) {
    if mode > 2 {
        eprintln!("refused: superio effect mode {mode} out of range 0-2");
        std::process::exit(2);
    }
    // Planned writes, mirroring Sio::set_color register order.
    if dry_run {
        let mut text = String::from("dry-run superio set (no hardware touched):\n");
        text.push_str("  enable: W(0xA00,FF); W(0xA00,08); W(0xA01,00); R(0xA02) AND EF; W(0xA02,val)\n");
        text.push_str("  output-on: W(0xA00,FF); W(0xA00,08); W(0xA01,00); R(0xA02) OR 08; W(0xA02,val)\n");
        text.push_str(&format!("  mode: W(0xA00,FF); W(0xA00,08); W(0xA01,00); R(0xA02) AND E8 OR {:02x}; W(0xA02,val)\n", 0x80 + mode));
        for (reg, val) in [0x02u8, 0x03, 0x04].into_iter().zip([r, g, b]) {
            text.push_str(&format!("  W(0xA00,FF); W(0xA00,08); W(0xA01,{reg:02x}); W(0xA02,{val:02x})\n"));
        }
        emit(&text);
        return;
    }
    let gate = WriteGate::with_writes_allowed(allow_writes);
    if let Err(e) = gate.check("led.superio.write") {
        eprintln!("led set failed: {e}");
        std::process::exit(1);
    }
    match model::detect() {
        Ok(m) if m.is_msi() => {}
        Ok(m) => {
            eprintln!("led set refused: not an MSI machine (vendor={} product={})", m.vendor, m.product);
            std::process::exit(1);
        }
        Err(e) => {
            eprintln!("led set refused: model detect failed: {e}");
            std::process::exit(1);
        }
    }
    let mut sio_dev = sio::Sio::open().map_err(sio::SioError::from).unwrap_or_else(|e| {
        eprintln!("led set failed: {e}");
        std::process::exit(1);
    });
    match sio_dev.set_color(gate, (r, g, b), mode) {
        Ok(()) => {}
        Err(e) => {
            eprintln!("led set failed: {e}");
            std::process::exit(1);
        }
    }
    match sio_dev.read_color() {
        Ok((vr, vg, vb)) => emit(&format!("superio led set ok, verify rgb=({vr},{vg},{vb})\n")),
        Err(e) => {
            eprintln!("led set applied but verify read failed: {e}");
            std::process::exit(1);
        }
    }
}

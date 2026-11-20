use crate::args::{
    emit, CliArgs, LedSubcommand, EXIT_RUNTIME_ERROR, EXIT_SAFETY_REFUSED, EXIT_SUCCESS,
    EXIT_USAGE_ERROR,
};
use crate::state::{
    format_hid_status, format_superio_status, hex_string, led_state_load, led_state_save,
};
use msi_gc_core::model;
use msi_gc_core::safety::WriteGate;
use msi_gc_led as led;
use msi_gc_superio as sio;

pub fn execute(args: &CliArgs, subcmd: &LedSubcommand) -> i32 {
    match subcmd {
        LedSubcommand::List => execute_list(args),
        LedSubcommand::Status => execute_status(args),
        LedSubcommand::Set => execute_set(args),
        LedSubcommand::Off => execute_power(args, false),
        LedSubcommand::On => execute_power(args, true),
        LedSubcommand::Hdd(on) => execute_hdd(args, *on),
        LedSubcommand::Probe => execute_probe(),
        LedSubcommand::Poke { reg, val } => execute_poke(args, *reg, *val),
    }
}

fn execute_list(args: &CliArgs) -> i32 {
    let devs = led::scan();
    if args.format_json {
        let json_list: Vec<_> = devs
            .iter()
            .map(|d| {
                serde_json::json!({
                    "node": d.node.to_string_lossy(),
                    "vid": format!("0x{:04x}", d.vid),
                    "pid": format!("0x{:04x}", d.pid),
                    "msi_led": d.is_msi_led(),
                    "name": d.name,
                })
            })
            .collect();
        if let Ok(json) = serde_json::to_string_pretty(&json_list) {
            emit(&format!("{json}\n"));
            return EXIT_SUCCESS;
        }
    }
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
    EXIT_SUCCESS
}

fn execute_status(args: &CliArgs) -> i32 {
    let effective_bus = if args.bus_explicit {
        args.bus.as_str()
    } else if sio::Sio::open().is_ok() {
        "superio"
    } else {
        "hid"
    };

    if effective_bus == "superio" {
        let mut sio_dev = match sio::Sio::open().map_err(sio::SioError::from) {
            Ok(s) => s,
            Err(e) => {
                eprintln!("led status failed: {e}");
                return EXIT_RUNTIME_ERROR;
            }
        };
        let st = match sio_dev.read_led_status() {
            Ok(s) => s,
            Err(e) => {
                eprintln!("led status failed: {e}");
                return EXIT_RUNTIME_ERROR;
            }
        };
        if args.format_json {
            let json = serde_json::json!({
                "bus": "superio",
                "rgb_on": st.is_rgb_on(),
                "mode": st.mode,
                "rgb": format!("{:02x}{:02x}{:02x}", st.color.0, st.color.1, st.color.2),
                "hdd_on": st.hdd_led_enabled,
                "reg0": format!("0x{:02x}", st.reg0),
                "reg22": format!("0x{:02x}", st.reg22),
            });
            emit(&format!("{json}\n"));
            return EXIT_SUCCESS;
        }
        emit(&format_superio_status(&st));
    } else {
        let (rgb, mode) = led_state_load().unwrap_or(((0, 0, 0), 1));
        if args.format_json {
            let json = serde_json::json!({
                "bus": "hid",
                "rgb_on": rgb != (0, 0, 0),
                "mode": mode,
                "rgb": format!("{:02x}{:02x}{:02x}", rgb.0, rgb.1, rgb.2),
                "hdd_on": true,
            });
            emit(&format!("{json}\n"));
            return EXIT_SUCCESS;
        }
        emit(&format_hid_status(rgb, mode, true));
    }
    EXIT_SUCCESS
}

fn execute_set(args: &CliArgs) -> i32 {
    let (r, g, b) = match args.rgb {
        Some(c) => c,
        None => {
            eprintln!("led set needs --rgb=RRGGBB");
            return EXIT_USAGE_ERROR;
        }
    };

    if args.bus == "superio" {
        return superio_set(
            r,
            g,
            b,
            args.mode.unwrap_or(0),
            args.allow_writes,
            args.dry_run,
        );
    }

    let hid_mode = args.mode.unwrap_or(1);
    if args.dry_run {
        let report = led::build_report(hid_mode, r, g, b);
        let preamble = led::build_preamble();
        let write = led::build_hid_write(&report);
        let mut text = String::from("dry-run hid set (no hardware touched):\n");
        text.push_str(&format!("  preamble: {}\n", hex_string(&preamble)));
        text.push_str(&format!("  report:   {}\n", hex_string(&report)));
        text.push_str(&format!("  hid-write (33B): {}\n", hex_string(&write)));
        emit(&text);
        return EXIT_SUCCESS;
    }

    let devs = led::scan();
    let target = match devs.iter().find(|d| d.is_msi_led()) {
        Some(t) => t,
        None => {
            eprintln!("no MSI LED controller found (see: msi-gc led list)");
            return EXIT_RUNTIME_ERROR;
        }
    };
    let gate = WriteGate::with_writes_allowed(args.allow_writes);
    let ctl = led::LedController::open(
        gate,
        led::HidDevice {
            node: target.node.clone(),
            vid: target.vid,
            pid: target.pid,
            name: target.name.clone(),
        },
    );
    match ctl.set_color(hid_mode, r, g, b) {
        Ok(()) => {
            emit("led report sent\n");
            EXIT_SUCCESS
        }
        Err(e) => {
            eprintln!("led set failed: {e}");
            EXIT_RUNTIME_ERROR
        }
    }
}

fn superio_set(r: u8, g: u8, b: u8, mode: u8, allow_writes: bool, dry_run: bool) -> i32 {
    if mode > 2 {
        eprintln!("refused: superio effect mode {mode} out of range 0-2");
        return EXIT_USAGE_ERROR;
    }
    if dry_run {
        let mut text = String::from("dry-run superio set (no hardware touched):\n");
        text.push_str(
            "  enable: W(0xA00,FF); W(0xA00,08); W(0xA01,00); R(0xA02) AND EF; W(0xA02,val)\n",
        );
        text.push_str(
            "  output-on: W(0xA00,FF); W(0xA00,08); W(0xA01,00); R(0xA02) OR 08; W(0xA02,val)\n",
        );
        text.push_str(&format!(
            "  mode: W(0xA00,FF); W(0xA00,08); W(0xA01,00); R(0xA02) AND E8 OR {:02x}; W(0xA02,val)\n",
            0x80 + mode
        ));
        for (reg, val) in [0x02u8, 0x03, 0x04].into_iter().zip([r, g, b]) {
            text.push_str(&format!(
                "  W(0xA00,FF); W(0xA00,08); W(0xA01,{reg:02x}); W(0xA02,{val:02x})\n"
            ));
        }
        emit(&text);
        return EXIT_SUCCESS;
    }

    let gate = WriteGate::with_writes_allowed(allow_writes);
    if let Err(e) = gate.check("led.superio.write") {
        eprintln!("led set failed: {e}");
        return EXIT_SAFETY_REFUSED;
    }
    match model::detect() {
        Ok(m) if m.is_msi() => {}
        Ok(m) => {
            eprintln!(
                "led set refused: not an MSI machine (vendor={} product={})",
                m.vendor, m.product
            );
            return EXIT_SAFETY_REFUSED;
        }
        Err(e) => {
            eprintln!("led set refused: model detect failed: {e}");
            return EXIT_SAFETY_REFUSED;
        }
    }
    let mut sio_dev = match sio::Sio::open().map_err(sio::SioError::from) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("led set failed: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    if let Err(e) = sio_dev.set_color(gate, (r, g, b), mode) {
        eprintln!("led set failed: {e}");
        return EXIT_RUNTIME_ERROR;
    }
    match (sio_dev.read_bank_reg(8, 0x00), sio_dev.read_color()) {
        (Ok(v), Ok((vr, vg, vb))) => {
            if (vr, vg, vb) != (r, g, b) {
                eprintln!(
                    "led set incomplete: color mismatch (want {r},{g},{b} got {vr},{vg},{vb}), reg0=0x{v:02x}"
                );
                return EXIT_RUNTIME_ERROR;
            }
            if (v & 0x80) == 0 || (v & 0x03) != mode {
                eprintln!(
                    "led set incomplete: mode/engine bits wrong (want mode={mode} engine=1 got reg0=0x{v:02x})"
                );
                return EXIT_RUNTIME_ERROR;
            }
            emit(&format!(
                "superio led set ok, rgb=({r},{g},{b}) mode={mode}, reg0=0x{v:02x} verify_colors_match=true\n"
            ));
            EXIT_SUCCESS
        }
        _ => {
            eprintln!("led set applied but read-back failed");
            EXIT_RUNTIME_ERROR
        }
    }
}

fn execute_power(args: &CliArgs, on: bool) -> i32 {
    if args.bus != "superio" {
        eprintln!("led on/off needs --bus=superio (hid path: use led set --rgb=000000)");
        return EXIT_USAGE_ERROR;
    }
    if args.dry_run {
        emit(&format!(
            "dry-run superio led {} (no hardware touched): {}\n",
            if on { "on" } else { "off" },
            if on {
                "restore stashed color+mode via SetColor sequence (fails closed with no stash)"
            } else {
                "LEDoff: enable SW ctl; W(0xA01,02..04)=0; W(0xA01,00); R(0xA02) AND 68"
            }
        ));
        return EXIT_SUCCESS;
    }
    let gate = WriteGate::with_writes_allowed(args.allow_writes);
    if let Err(e) = gate.check("led.superio.write") {
        eprintln!("led {} failed: {}", if on { "on" } else { "off" }, e);
        return EXIT_SAFETY_REFUSED;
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
            return EXIT_SAFETY_REFUSED;
        }
        Err(e) => {
            eprintln!(
                "led {} refused: model detect failed: {e}",
                if on { "on" } else { "off" }
            );
            return EXIT_SAFETY_REFUSED;
        }
    }
    let mut sio_dev = match sio::Sio::open().map_err(sio::SioError::from) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("led {} failed: {}", if on { "on" } else { "off" }, e);
            return EXIT_RUNTIME_ERROR;
        }
    };
    if on {
        match led_state_load() {
            Some(((r, g, b), mode)) => {
                if let Err(e) = sio_dev.set_color(gate, (r, g, b), mode) {
                    eprintln!("led on failed: {e}");
                    return EXIT_RUNTIME_ERROR;
                }
                match (sio_dev.read_bank_reg(8, 0x00), sio_dev.read_color()) {
                    (Ok(v), Ok((vr, vg, vb))) => {
                        if (vr, vg, vb) != (r, g, b) {
                            eprintln!("led on incomplete: colors not restored (want {r},{g},{b} got {vr},{vg},{vb}), reg0=0x{v:02x}");
                            return EXIT_RUNTIME_ERROR;
                        }
                        if (v & 0x80) == 0 || (v & 0x03) != mode {
                            eprintln!("led on incomplete: mode/engine bits wrong (want mode={mode} engine=1 got reg0=0x{v:02x})");
                            return EXIT_RUNTIME_ERROR;
                        }
                        emit(&format!(
                            "superio led on ok, restored rgb=({r},{g},{b}) mode={mode}, reg0=0x{v:02x} verify_colors_match=true\n"
                        ));
                        EXIT_SUCCESS
                    }
                    _ => {
                        eprintln!("led on applied but read-back failed");
                        EXIT_RUNTIME_ERROR
                    }
                }
            }
            None => {
                eprintln!("led on failed: no stored color to restore (never offed on this machine); run `led set --bus=superio --rgb=RRGGBB --mode=N --allow-writes`");
                EXIT_RUNTIME_ERROR
            }
        }
    } else {
        let stashed = led_state_save(&mut sio_dev);
        if let Err(e) = sio_dev.led_off(gate) {
            eprintln!("led off failed: {e}");
            return EXIT_RUNTIME_ERROR;
        }
        match (sio_dev.read_bank_reg(8, 0x00), sio_dev.read_color()) {
            (Ok(v), Ok((vr, vg, vb))) => {
                if (vr, vg, vb) != (0, 0, 0) {
                    eprintln!("led off incomplete: colors not zeroed (want 0,0,0 got {vr},{vg},{vb}), reg0=0x{v:02x}");
                    return EXIT_RUNTIME_ERROR;
                }
                if (v & 0x80) != 0 || (v & 0x03) != 0 {
                    eprintln!("led off incomplete: mode/engine bits not parked (want engine=0 mode=0 got reg0=0x{v:02x})");
                    return EXIT_RUNTIME_ERROR;
                }
                emit(&format!(
                    "superio led off ok, reg0=0x{v:02x} rgb=({vr},{vg},{vb}) verify_colors_zeroed=true{}\n",
                    if stashed { ", color+mode stashed for led on" } else { "" }
                ));
                EXIT_SUCCESS
            }
            _ => {
                eprintln!("led off applied but read-back failed");
                EXIT_RUNTIME_ERROR
            }
        }
    }
}

fn execute_hdd(args: &CliArgs, on: bool) -> i32 {
    if args.dry_run {
        emit(&format!(
            "dry-run hdd {} (no hardware touched): W(0xA00,FF); W(0xA00,08); W(0xA01,22); W(0xA02,{})\n",
            if on { "on" } else { "off" },
            if on { "00" } else { "80" }
        ));
        return EXIT_SUCCESS;
    }
    let gate = WriteGate::with_writes_allowed(args.allow_writes);
    if let Err(e) = gate.check("led.superio.write") {
        eprintln!("led hdd failed: {e}");
        return EXIT_SAFETY_REFUSED;
    }
    match model::detect() {
        Ok(m) if m.is_msi() => {}
        Ok(m) => {
            eprintln!(
                "led hdd refused: not an MSI machine (vendor={} product={})",
                m.vendor, m.product
            );
            return EXIT_SAFETY_REFUSED;
        }
        Err(e) => {
            eprintln!("led hdd refused: model detect failed: {e}");
            return EXIT_SAFETY_REFUSED;
        }
    }
    let mut sio_dev = match sio::Sio::open().map_err(sio::SioError::from) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("led hdd failed: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    match sio_dev.set_hdd_led(gate, on) {
        Ok(()) => {
            emit(&format!("hdd led {}\n", if on { "on" } else { "off" }));
            EXIT_SUCCESS
        }
        Err(e) => {
            eprintln!("led hdd failed: {e}");
            EXIT_RUNTIME_ERROR
        }
    }
}

fn execute_probe() -> i32 {
    let mut sio = match sio::Sio::open().map_err(sio::SioError::from) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("led probe failed: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    let mut text = String::from("superio led regs (0x00-0x1f, read-only):\n");
    for reg in 0x00u8..=0x1Fu8 {
        match sio.read_reg(reg) {
            Ok(v) => text.push_str(&format!("  0x{reg:02x} = 0x{v:02x} ({v:3})\n")),
            Err(e) => {
                eprintln!("led probe failed at 0x{reg:02x}: {e}");
                return EXIT_RUNTIME_ERROR;
            }
        }
    }
    emit(&text);
    EXIT_SUCCESS
}

fn execute_poke(args: &CliArgs, reg: u8, val: u8) -> i32 {
    if args.dry_run {
        emit(&format!(
            "dry-run poke reg=0x{reg:02x} val=0x{val:02x} (no hardware touched)\n"
        ));
        return EXIT_SUCCESS;
    }
    let gate = WriteGate::with_writes_allowed(args.allow_writes);
    if let Err(e) = gate.check("led.superio.write") {
        eprintln!("led poke failed: {e}");
        return EXIT_SAFETY_REFUSED;
    }
    match model::detect() {
        Ok(m) if m.is_msi() => {}
        Ok(m) => {
            eprintln!(
                "led poke refused: not an MSI machine (vendor={} product={})",
                m.vendor, m.product
            );
            return EXIT_SAFETY_REFUSED;
        }
        Err(e) => {
            eprintln!("led poke refused: model detect failed: {e}");
            return EXIT_SAFETY_REFUSED;
        }
    }
    let mut sio_dev = match sio::Sio::open().map_err(sio::SioError::from) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("led poke failed: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    if let Err(e) = sio_dev.write_reg(gate, reg, val) {
        eprintln!("led poke failed: {e}");
        return EXIT_RUNTIME_ERROR;
    }
    match sio_dev.read_reg(reg) {
        Ok(back) => {
            emit(&format!(
                "poke ok: reg=0x{reg:02x} wrote=0x{val:02x} readback=0x{back:02x}\n"
            ));
            EXIT_SUCCESS
        }
        Err(e) => {
            eprintln!("led poke applied but read-back failed: {e}");
            EXIT_RUNTIME_ERROR
        }
    }
}

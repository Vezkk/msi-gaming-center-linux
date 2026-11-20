use crate::args::{
    emit, fixture_path, CliArgs, FanSubcommand, EXIT_RUNTIME_ERROR, EXIT_SAFETY_REFUSED,
    EXIT_SUCCESS, EXIT_USAGE_ERROR,
};
use crate::state::{read_backup, write_backup};
use msi_gc_core::fanconfig::{self, FanCurvePoint};
use msi_gc_core::model;
use msi_gc_core::safety::WriteGate;
use msi_gc_fan as fan;
use msi_gc_superio as sio;

pub fn execute(args: &CliArgs, subcmd: &FanSubcommand) -> i32 {
    match subcmd {
        FanSubcommand::Detect => execute_detect(args),
        FanSubcommand::Tach => execute_tach(args),
        FanSubcommand::Regs => execute_regs(args),
        FanSubcommand::Eval => execute_eval(args),
        FanSubcommand::Curve => execute_curve(args),
        FanSubcommand::Apply => execute_apply(args),
        FanSubcommand::Restore => execute_restore(args),
    }
}

fn execute_detect(args: &CliArgs) -> i32 {
    let mut sio = match sio::Sio::open().map_err(sio::SioError::from) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("fan detect failed: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    match sio.detect_chips() {
        Ok(chips) => {
            if args.format_json {
                let json_list: Vec<_> = chips
                    .iter()
                    .map(|c| {
                        serde_json::json!({
                            "cfg_port": format!("0x{:02x}", c.cfg_port),
                            "id": format!("0x{:04x}", c.id()),
                        })
                    })
                    .collect();
                if let Ok(json) = serde_json::to_string_pretty(&json_list) {
                    emit(&format!("{json}\n"));
                    return EXIT_SUCCESS;
                }
            }
            let mut text = String::new();
            if chips.is_empty() {
                text.push_str("no Super-IO chip answered at 0x2E/0x4E\n");
            }
            for c in &chips {
                text.push_str(&format!("cfg=0x{:02x} id=0x{:04x}\n", c.cfg_port, c.id()));
            }
            emit(&text);
            EXIT_SUCCESS
        }
        Err(e) => {
            eprintln!("fan detect failed: {e}");
            EXIT_RUNTIME_ERROR
        }
    }
}

fn execute_tach(args: &CliArgs) -> i32 {
    let mut sio = match sio::Sio::open().map_err(sio::SioError::from) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("fan tach failed: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    if args.format_json {
        let mut list = Vec::new();
        for i in 0..sio::Sio::FAN_CHANNELS {
            let count = sio.read_fan_count(i).unwrap_or(None);
            let pwm = sio.read_fan_pwm(i).unwrap_or(None);
            if let (Some(c), Some(p)) = (count, pwm) {
                list.push(serde_json::json!({
                    "channel": i,
                    "count": c,
                    "rpm": fan::rpm_from_count(c),
                    "pwm": p,
                    "duty_percent": fan::pwm_to_duty(p),
                }));
            }
        }
        if let Ok(json) = serde_json::to_string_pretty(&list) {
            emit(&format!("{json}\n"));
            return EXIT_SUCCESS;
        }
    }

    let mut text = String::from("fan tach (bank 1, read-only):\n");
    for i in 0..sio::Sio::FAN_CHANNELS {
        let count = match sio.read_fan_count(i) {
            Ok(c) => c,
            Err(e) => {
                eprintln!("fan tach failed at channel {i}: {e}");
                return EXIT_RUNTIME_ERROR;
            }
        };
        let pwm = match sio.read_fan_pwm(i) {
            Ok(p) => p,
            Err(e) => {
                eprintln!("fan tach failed at pwm {i}: {e}");
                return EXIT_RUNTIME_ERROR;
            }
        };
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
    EXIT_SUCCESS
}

fn execute_regs(args: &CliArgs) -> i32 {
    let bank = args.channel.unwrap_or(1);
    let end = 0x7Fu8;
    let mut sio = match sio::Sio::open().map_err(sio::SioError::from) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("fan regs failed: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    let mut text = format!("bank {bank} regs (read-only):\n");
    for reg in 0x00u8..=end {
        match sio.read_bank_reg(bank, reg) {
            Ok(v) => text.push_str(&format!("  0x{reg:02x} = 0x{v:02x} ({v:3})\n")),
            Err(e) => {
                eprintln!("fan regs failed at 0x{reg:02x}: {e}");
                return EXIT_RUNTIME_ERROR;
            }
        }
    }
    emit(&text);
    EXIT_SUCCESS
}

fn resolve_points(args: &CliArgs) -> Result<(Vec<FanCurvePoint>, String), (String, i32)> {
    if let Some(ref cf) = args.curve_file {
        let text = std::fs::read_to_string(cf).map_err(|e| {
            (
                format!("cannot read curve-file {cf}: {e}"),
                EXIT_RUNTIME_ERROR,
            )
        })?;
        if text.trim().starts_with('{') {
            let curve = fanconfig::FanCurve::from_json(&text).map_err(|e| {
                (
                    format!("invalid JSON curve in {cf}: {e}"),
                    EXIT_RUNTIME_ERROR,
                )
            })?;
            fan::validate_curve(&curve.points)
                .map_err(|e| (format!("invalid curve: {e}"), EXIT_RUNTIME_ERROR))?;
            return Ok((curve.points, format!("{cf} ({})", curve.knob_mode)));
        } else {
            let pts = fan::parse_custom_points(&text)
                .map_err(|e| (format!("invalid points in {cf}: {e}"), EXIT_RUNTIME_ERROR))?;
            return Ok((pts, cf.clone()));
        }
    }
    if let Some(ref p) = args.custom_points_str {
        let pts = fan::parse_custom_points(p)
            .map_err(|e| (format!("bad --custom-points: {e}"), EXIT_RUNTIME_ERROR))?;
        return Ok((pts, "custom".to_string()));
    }
    if let Some(ref pr) = args.preset_name {
        let curve = fan::preset_by_name(pr)
            .ok_or_else(|| (format!("unknown preset: {pr}"), EXIT_RUNTIME_ERROR))?;
        return Ok((curve.points, pr.clone()));
    }

    let xml = std::fs::read_to_string(fixture_path("fanconfig.xml")).map_err(|e| {
        (
            format!("cannot read fixture fanconfig.xml: {e}"),
            EXIT_RUNTIME_ERROR,
        )
    })?;
    let db = fanconfig::parse(&xml)
        .map_err(|e| (format!("fanconfig parse failed: {e}"), EXIT_RUNTIME_ERROR))?;
    let model_name = match &args.model_filter {
        Some(m) => m.clone(),
        None => model::detect()
            .map(|m| m.product)
            .unwrap_or_else(|_| "B908".to_string()),
    };
    let (_cfg, curve) =
        fan::find_curve(&db, &model_name, &args.knob, &args.name_type).ok_or_else(|| {
            (
                format!(
                    "no {}/{} curve for model {model_name}",
                    args.knob, args.name_type
                ),
                EXIT_RUNTIME_ERROR,
            )
        })?;
    Ok((
        curve.points.clone(),
        format!("{model_name} {}/{}", args.knob, args.name_type),
    ))
}

fn execute_curve(args: &CliArgs) -> i32 {
    let (pts, label) = match resolve_points(args) {
        Ok(res) => res,
        Err((msg, code)) => {
            eprintln!("{msg}");
            return code;
        }
    };
    let norm = match fan::normalize_to_hardware_points(&pts, 7) {
        Ok(n) => n,
        Err(e) => {
            eprintln!("curve normalization error: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };

    if args.format_json {
        let json = serde_json::json!({
            "label": label,
            "raw_points": pts,
            "normalized_7_points": norm,
        });
        if let Ok(s) = serde_json::to_string_pretty(&json) {
            emit(&format!("{s}\n"));
            return EXIT_SUCCESS;
        }
    }

    let mut text = format!(
        "curve {label} ({} points -> 7 hardware points):\n",
        pts.len()
    );
    for (i, p) in norm.iter().enumerate() {
        text.push_str(&format!("  point{i}: {}C -> {}%\n", p.temperature, p.duty));
    }
    emit(&text);
    EXIT_SUCCESS
}

fn execute_eval(args: &CliArgs) -> i32 {
    let temp = match args.eval_temp {
        Some(t) => t,
        None => {
            eprintln!("fan eval needs --temp=N");
            return EXIT_USAGE_ERROR;
        }
    };
    let (pts, _label) = match resolve_points(args) {
        Ok(res) => res,
        Err((msg, code)) => {
            eprintln!("{msg}");
            return code;
        }
    };
    let duty = fan::duty_for_temp(&pts, temp);
    let approx_rpm = (duty as f64 / 100.0 * 3000.0).round() as u32;

    if args.format_json {
        emit(&format!(
            "{{\"temperature\":{temp},\"duty\":{duty},\"approx_rpm\":{approx_rpm}}}\n"
        ));
    } else {
        emit(&format!(
            "temp={temp}C duty={duty}% approx_rpm={approx_rpm}\n"
        ));
    }
    EXIT_SUCCESS
}

fn execute_apply(args: &CliArgs) -> i32 {
    let (pts, label) = match resolve_points(args) {
        Ok(res) => res,
        Err((msg, code)) => {
            eprintln!("{msg}");
            return code;
        }
    };
    let norm_pts = match fan::normalize_to_hardware_points(&pts, 7) {
        Ok(n) => n,
        Err(e) => {
            eprintln!("fan apply refused: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    if let Err(e) = fan::check_thermal_safety(&norm_pts) {
        eprintln!("fan apply refused: thermal safety invariant violated: {e}");
        return EXIT_RUNTIME_ERROR;
    }

    let xml = match std::fs::read_to_string(fixture_path("fanconfig.xml")) {
        Ok(x) => x,
        Err(e) => {
            eprintln!("cannot read fixture fanconfig.xml: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    let db = match fanconfig::parse(&xml) {
        Ok(d) => d,
        Err(e) => {
            eprintln!("fanconfig parse failed: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    let detected_model = model::detect().map(|m| m.product).ok();
    let model_name = match &args.model_filter {
        Some(m) => m.clone(),
        None => detected_model.clone().unwrap_or_else(|| "B908".to_string()),
    };

    let channel = args.channel.unwrap_or_else(|| {
        db.for_model(&model_name)
            .first()
            .and_then(|cfg| cfg.infos.iter().find(|i| i.name_type == args.name_type))
            .and_then(|i| i.first_channel())
            .unwrap_or(1)
    });
    let io = db
        .for_model(&model_name)
        .first()
        .map(|c| c.io_controller.as_str())
        .unwrap_or("NCT6685D");

    let ci = fan::control_index(channel);
    let temps: Vec<u8> = norm_pts
        .iter()
        .map(|p| p.temperature.clamp(0, 255) as u8)
        .collect();
    let duties: Vec<u8> = match args.flat {
        Some(f) => vec![fan::duty_percent_to_byte(f as i32); norm_pts.len()],
        None => norm_pts
            .iter()
            .map(|p| fan::duty_percent_to_byte(p.duty))
            .collect(),
    };
    let (tolerance, crit_temp, crit_tol) = (0u8, 95u8, 0u8);

    if args.dry_run {
        let mut text = if let Some(f) = args.flat {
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
        return EXIT_SUCCESS;
    }

    let gate = WriteGate::with_writes_allowed(args.allow_writes);
    if let Err(e) = gate.check("fan.smartfan.write") {
        eprintln!("fan apply failed: {e}");
        return EXIT_SAFETY_REFUSED;
    }
    match model::detect() {
        Ok(m) if m.is_msi() => {}
        Ok(m) => {
            eprintln!(
                "fan apply refused: not an MSI machine (vendor={} product={})",
                m.vendor, m.product
            );
            return EXIT_SAFETY_REFUSED;
        }
        Err(e) => {
            eprintln!("fan apply refused: model detect failed: {e}");
            return EXIT_SAFETY_REFUSED;
        }
    }
    let mut sio_dev = match sio::Sio::open().map_err(sio::SioError::from) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("fan apply failed: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    let snap = match sio_dev.smartfan_snapshot(ci) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("fan apply failed: snapshot failed: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    if let Err(e) = write_backup(ci, &snap) {
        eprintln!("fan apply failed: backup failed: {e}");
        return EXIT_RUNTIME_ERROR;
    }
    let sf_cfg = sio::SmartFanConfig {
        ci,
        temps: &temps,
        duties: &duties,
        tolerance,
        crit_temp,
        crit_tol,
    };
    match sio_dev.smartfan_program(gate, &sf_cfg) {
        Ok(st) => {
            let back = match sio_dev.smartfan_snapshot(ci) {
                Ok(b) => b,
                Err(e) => {
                    eprintln!("fan apply: programmed but verify failed: {e}");
                    return EXIT_RUNTIME_ERROR;
                }
            };
            let tach = sio_dev.read_fan_count(channel).unwrap_or(None);
            emit(&format!(
                "fan apply ok: channel={channel} ci={ci} points={} status ready6={} busy5={} done4={} verify_table_match={} tach={tach:?} (backup saved; fan restore to revert)\n",
                temps.len(),
                st.ready_bit6,
                st.busy_bit5,
                st.done_bit4,
                back.table == programmed_table(ci, &temps, &duties, &snap.table),
            ));
            EXIT_SUCCESS
        }
        Err(e) => {
            eprintln!("fan apply failed: {e}");
            EXIT_RUNTIME_ERROR
        }
    }
}

fn execute_restore(args: &CliArgs) -> i32 {
    let ch = args.channel.unwrap_or(1);
    let ci = fan::control_index(ch);
    let snap = match read_backup(ci) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("fan restore: cannot read backup for control {ci}: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    let gate = WriteGate::with_writes_allowed(args.allow_writes);
    if let Err(e) = gate.check("fan.smartfan.write") {
        eprintln!("fan restore failed: {e}");
        return EXIT_SAFETY_REFUSED;
    }
    match model::detect() {
        Ok(m) if m.is_msi() => {}
        Ok(m) => {
            eprintln!(
                "fan restore refused: not an MSI machine (vendor={} product={})",
                m.vendor, m.product
            );
            return EXIT_SAFETY_REFUSED;
        }
        Err(e) => {
            eprintln!("fan restore refused: model detect failed: {e}");
            return EXIT_SAFETY_REFUSED;
        }
    }
    let mut sio_dev = match sio::Sio::open().map_err(sio::SioError::from) {
        Ok(s) => s,
        Err(e) => {
            eprintln!("fan restore failed: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    let mut temps = Vec::new();
    let mut duties = Vec::new();
    for j in 0..8 {
        let tr = (sio::Sio::smartfan_temp_reg(ci, j) as usize)
            .saturating_sub(sio::Sio::SMARTFAN_STRIDE as usize * ci as usize);
        let dr = (sio::Sio::smartfan_duty_reg(ci, j) as usize)
            .saturating_sub(sio::Sio::SMARTFAN_STRIDE as usize * ci as usize);
        if tr < snap.table.len() && dr < snap.table.len() {
            temps.push(snap.table[tr]);
            duties.push(snap.table[dr]);
        }
    }
    let sf_cfg = sio::SmartFanConfig {
        ci,
        temps: &temps,
        duties: &duties,
        tolerance: snap.tolerance,
        crit_temp: snap.crit_temp,
        crit_tol: snap.crit_tol,
    };
    match sio_dev.smartfan_program(gate, &sf_cfg) {
        Ok(_) => {
            emit(&format!("fan restore ok: restored control slot {ci}\n"));
            EXIT_SUCCESS
        }
        Err(e) => {
            eprintln!("fan restore failed: {e}");
            EXIT_RUNTIME_ERROR
        }
    }
}

fn programmed_table(ci: u8, temps: &[u8], duties: &[u8], prev: &[u8]) -> Vec<u8> {
    let mut out = prev.to_vec();
    for (j, (&t, &d)) in temps.iter().zip(duties.iter()).enumerate() {
        let j = j as u8;
        let tr = sio::Sio::smartfan_temp_reg(ci, j) as usize
            - sio::Sio::SMARTFAN_STRIDE as usize * ci as usize;
        let dr = sio::Sio::smartfan_duty_reg(ci, j) as usize
            - sio::Sio::SMARTFAN_STRIDE as usize * ci as usize;
        if tr < out.len() {
            out[tr] = t;
        }
        if dr < out.len() {
            out[dr] = d;
        }
    }
    out
}

// SPDX-License-Identifier: MIT
//! Typed CLI argument definitions and parser for `msi-gc`.

use std::io::Write;
use std::path::PathBuf;

pub const EXIT_SUCCESS: i32 = 0;
pub const EXIT_RUNTIME_ERROR: i32 = 1;
pub const EXIT_USAGE_ERROR: i32 = 2;
pub const EXIT_SAFETY_REFUSED: i32 = 3;

#[derive(Debug, PartialEq, Eq, Clone)]
pub enum LedSubcommand {
    List,
    Status,
    Set,
    Off,
    On,
    Hdd(bool),
    Probe,
    Poke { reg: u8, val: u8 },
}

#[derive(Debug, PartialEq, Eq, Clone)]
pub enum FanSubcommand {
    Detect,
    Tach,
    Regs,
    Eval,
    Curve,
    Apply,
    Restore,
}

#[derive(Debug, PartialEq, Eq, Clone)]
pub enum Command {
    Model,
    Sensors,
    FanCurves,
    Profiles,
    Games,
    Led(LedSubcommand),
    Fan(FanSubcommand),
}

#[derive(Debug, PartialEq, Eq, Clone, Default)]
pub struct CliArgs {
    pub command: Option<Command>,
    pub model_filter: Option<String>,
    pub allow_writes: bool,
    pub mode: Option<u8>,
    pub rgb: Option<(u8, u8, u8)>,
    pub bus: String,
    pub bus_explicit: bool,
    pub dry_run: bool,
    pub knob: String,
    pub name_type: String,
    pub channel: Option<u8>,
    pub flat: Option<u8>,
    pub custom_points_str: Option<String>,
    pub curve_file: Option<String>,
    pub preset_name: Option<String>,
    pub eval_temp: Option<i32>,
    pub format_json: bool,
}

pub fn usage() -> ! {
    eprintln!(
        "usage: msi-gc <model|sensors|fan-curves|profiles|games|led|fan> \
[--model=NAME] [--allow-writes] [--mode=N] [--rgb=RRGGBB] [--bus=hid|superio] \
[--dry-run] [--knob=NAME] [--name-type=T] [--channel=N] [--flat=N] \
[--custom-points=...] [--curve-file=...] [--preset=...] [--temp=N] [--json]"
    );
    std::process::exit(EXIT_USAGE_ERROR);
}

pub fn parse_rgb(hex: &str) -> Result<(u8, u8, u8), String> {
    let h = hex.trim_start_matches('#');
    if h.len() != 6 || !h.bytes().all(|b| b.is_ascii_hexdigit()) {
        return Err("bad --rgb (want RRGGBB hex)".to_string());
    }
    let v = u32::from_str_radix(h, 16).map_err(|e| e.to_string())?;
    Ok((
        ((v >> 16) & 0xFF) as u8,
        ((v >> 8) & 0xFF) as u8,
        (v & 0xFF) as u8,
    ))
}

pub fn parse_u8(text: &str, flag: &str) -> Result<u8, String> {
    let t = text
        .strip_prefix("0x")
        .or(text.strip_prefix("0X"))
        .unwrap_or(text);
    u8::from_str_radix(
        t,
        if text.starts_with("0x") || text.starts_with("0X") {
            16
        } else {
            10
        },
    )
    .map_err(|_| format!("bad {flag} (want 0x00-0xFF or 0-255)"))
}

pub fn parse_args<I>(iter: I) -> Result<CliArgs, String>
where
    I: IntoIterator<Item = String>,
{
    let mut args = iter.into_iter();
    let cmd_str = match args.next() {
        Some(c) => c,
        None => return Err("missing command".to_string()),
    };

    let mut parsed = CliArgs {
        bus: "hid".to_string(),
        knob: "Gaming".to_string(),
        name_type: "Cpu".to_string(),
        ..Default::default()
    };

    let mut subcommand_str: Option<String> = None;
    let mut poke_reg: Option<u8> = None;
    let mut poke_val: Option<u8> = None;
    let mut hdd: Option<bool> = None;

    for a in args {
        if let Some(name) = a.strip_prefix("--model=") {
            parsed.model_filter = Some(name.to_string());
        } else if a == "--allow-writes" {
            parsed.allow_writes = true;
        } else if let Some(n) = a.strip_prefix("--mode=") {
            let m = n.parse::<u8>().map_err(|_| "bad --mode (0-255)")?;
            parsed.mode = Some(m);
        } else if let Some(hex_str) = a.strip_prefix("--rgb=") {
            parsed.rgb = Some(parse_rgb(hex_str)?);
        } else if let Some(b) = a.strip_prefix("--bus=") {
            if b != "hid" && b != "superio" {
                return Err("bad --bus (want hid|superio)".to_string());
            }
            parsed.bus = b.to_string();
            parsed.bus_explicit = true;
        } else if a == "--dry-run" {
            parsed.dry_run = true;
        } else if a == "--on" {
            hdd = Some(true);
        } else if a == "--off" {
            hdd = Some(false);
        } else if let Some(r) = a.strip_prefix("--reg=") {
            poke_reg = Some(parse_u8(r, "--reg")?);
        } else if let Some(v) = a.strip_prefix("--val=") {
            poke_val = Some(parse_u8(v, "--val")?);
        } else if let Some(k) = a.strip_prefix("--knob=") {
            parsed.knob = k.to_string();
        } else if let Some(t) = a.strip_prefix("--name-type=") {
            parsed.name_type = t.to_string();
        } else if let Some(c) = a.strip_prefix("--channel=") {
            let ch = c.parse::<u8>().map_err(|_| "bad --channel (0-7)")?;
            parsed.channel = Some(ch);
        } else if let Some(d) = a.strip_prefix("--flat=") {
            let fl = d.parse::<u8>().map_err(|_| "bad --flat (0-100)")?;
            if fl > 100 {
                return Err("bad --flat (0-100)".to_string());
            }
            parsed.flat = Some(fl);
        } else if let Some(p) = a.strip_prefix("--custom-points=") {
            parsed.custom_points_str = Some(p.to_string());
        } else if let Some(cf) = a.strip_prefix("--curve-file=") {
            parsed.curve_file = Some(cf.to_string());
        } else if let Some(pr) = a.strip_prefix("--preset=") {
            parsed.preset_name = Some(pr.to_string());
        } else if let Some(t) = a.strip_prefix("--temp=") {
            let te = t.parse::<i32>().map_err(|_| "bad --temp")?;
            parsed.eval_temp = Some(te);
        } else if a == "--json" || a == "--format=json" {
            parsed.format_json = true;
        } else if matches!(
            a.as_str(),
            "list"
                | "set"
                | "probe"
                | "poke"
                | "hdd"
                | "status"
                | "apply"
                | "detect"
                | "tach"
                | "regs"
                | "restore"
                | "on"
                | "off"
                | "eval"
                | "curve"
        ) {
            subcommand_str = Some(a);
        } else {
            return Err(format!("unknown argument: {a}"));
        }
    }

    let command = match cmd_str.as_str() {
        "model" => Command::Model,
        "sensors" => Command::Sensors,
        "fan-curves" => Command::FanCurves,
        "profiles" => Command::Profiles,
        "games" => Command::Games,
        "led" => match subcommand_str.as_deref() {
            Some("list") | None => Command::Led(LedSubcommand::List),
            Some("status") => Command::Led(LedSubcommand::Status),
            Some("set") => Command::Led(LedSubcommand::Set),
            Some("off") => Command::Led(LedSubcommand::Off),
            Some("on") => Command::Led(LedSubcommand::On),
            Some("hdd") => Command::Led(LedSubcommand::Hdd(hdd.unwrap_or(true))),
            Some("probe") => Command::Led(LedSubcommand::Probe),
            Some("poke") => {
                let reg = poke_reg.ok_or_else(|| "led poke needs --reg=0xNN".to_string())?;
                let val = poke_val.ok_or_else(|| "led poke needs --val=0xNN".to_string())?;
                Command::Led(LedSubcommand::Poke { reg, val })
            }
            Some(other) => return Err(format!("unknown led subcommand: {other}")),
        },
        "fan" => match subcommand_str.as_deref() {
            Some("detect") | Some("status") => Command::Fan(FanSubcommand::Detect),
            Some("tach") => Command::Fan(FanSubcommand::Tach),
            Some("regs") => Command::Fan(FanSubcommand::Regs),
            Some("eval") => Command::Fan(FanSubcommand::Eval),
            Some("curve") => Command::Fan(FanSubcommand::Curve),
            Some("apply") => Command::Fan(FanSubcommand::Apply),
            Some("restore") => Command::Fan(FanSubcommand::Restore),
            None => Command::Fan(FanSubcommand::Detect),
            Some(other) => return Err(format!("unknown fan subcommand: {other}")),
        },
        other => return Err(format!("unknown command: {other}")),
    };

    parsed.command = Some(command);
    Ok(parsed)
}

pub fn fixture_path(name: &str) -> PathBuf {
    if let Ok(dir) = std::env::var("MSI_GC_FIXTURES_DIR") {
        let p = PathBuf::from(dir).join(name);
        if p.exists() {
            return p;
        }
    }
    for sys_dir in ["/usr/share/msi-gaming-center/fixtures", "/etc/msi-gc"] {
        let p = PathBuf::from(sys_dir).join(name);
        if p.exists() {
            return p;
        }
    }
    let mut p = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
    p.push("../../fixtures");
    p.push(name);
    p
}

/// Serialize a value straight to `out`, without an intermediate String.
pub fn write_json<W: std::io::Write, T: serde::Serialize + ?Sized>(
    out: &mut W,
    value: &T,
) -> std::io::Result<()> {
    serde_json::to_writer_pretty(&mut *out, value)?;
    out.write_all(b"\n")
}

/// Same as `write_json`, but writer errors never reach the caller.
pub fn write_json_ignoring_errors<W: std::io::Write, T: serde::Serialize + ?Sized>(
    out: &mut W,
    value: &T,
) -> std::io::Result<()> {
    let _ = write_json(out, value);
    Ok(())
}

/// Write pretty JSON plus a newline directly to stdout.
pub fn emit_json<T: serde::Serialize + ?Sized>(value: &T) {
    let stdout = std::io::stdout();
    let mut out = std::io::BufWriter::new(stdout.lock());
    let _ = write_json_ignoring_errors(&mut out, value);
    let _ = out.flush();
}

/// Helper to print output to stdout, tolerating broken pipe.
pub fn emit(text: &str) {
    use std::io::Write;
    let mut out = std::io::BufWriter::new(std::io::stdout());
    if out.write_all(text.as_bytes()).is_err() {
        return;
    }
    let _ = out.flush();
}

#[cfg(test)]
mod tests {
    use super::{write_json, write_json_ignoring_errors};
    use std::io::{self, Write};

    struct FailingWriter;

    impl Write for FailingWriter {
        fn write(&mut self, _bytes: &[u8]) -> io::Result<usize> {
            Err(io::Error::other("broken pipe"))
        }

        fn flush(&mut self) -> io::Result<()> {
            Err(io::Error::other("broken pipe"))
        }
    }

    #[test]
    fn write_json_emits_pretty_json_with_trailing_newline() {
        let value = serde_json::json!({"a": 1});
        let mut buffer = Vec::new();
        write_json(&mut buffer, &value).unwrap();
        assert_eq!(String::from_utf8(buffer).unwrap(), "{\n  \"a\": 1\n}\n");
    }

    #[test]
    fn json_output_ignores_writer_errors() {
        let value = serde_json::json!({"a": 1});
        let mut writer = FailingWriter;
        assert!(write_json_ignoring_errors(&mut writer, &value).is_ok());
    }
}

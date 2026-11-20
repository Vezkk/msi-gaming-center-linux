use crate::args::{emit, CliArgs, EXIT_SUCCESS};
use msi_gc_core::sensors;

pub fn execute(args: &CliArgs) -> i32 {
    let chips = sensors::scan();
    if args.format_json {
        if let Ok(json) = serde_json::to_string_pretty(&chips) {
            emit(&format!("{json}\n"));
            return EXIT_SUCCESS;
        }
    }
    let mut text = String::new();
    for chip in chips {
        text.push_str(&format!("[{}]\n", chip.name));
        for t in chip.temps {
            text.push_str(&format!("  temp {} = {:.1}C\n", t.label, t.celsius));
        }
        for f in chip.fans {
            text.push_str(&format!("  fan {} = {} RPM\n", f.label, f.rpm));
        }
        for p in chip.pwms {
            let en = p.enable.map(|e| format!(" (mode {e})")).unwrap_or_default();
            text.push_str(&format!("  pwm {} = {}{en}\n", p.label, p.pwm));
        }
    }
    emit(&text);
    EXIT_SUCCESS
}

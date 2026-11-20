use crate::args::{emit, fixture_path, CliArgs, EXIT_RUNTIME_ERROR, EXIT_SUCCESS};
use msi_gc_core::profiles;

pub fn execute(args: &CliArgs) -> i32 {
    let xml = match std::fs::read_to_string(fixture_path("gamingprofile.xml")) {
        Ok(x) => x,
        Err(e) => {
            eprintln!("cannot read fixture gamingprofile.xml: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    let db = match profiles::parse_profiles(&xml) {
        Ok(d) => d,
        Err(e) => {
            eprintln!("gamingprofile parse failed: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };

    if args.format_json {
        if let Ok(json) = serde_json::to_string_pretty(&db) {
            emit(&format!("{json}\n"));
            return EXIT_SUCCESS;
        }
    }

    let mut text = String::from("gamingprofile.xml:\n  settings:\n");
    let mut keys: Vec<_> = db.settings.keys().collect();
    keys.sort();
    for k in keys {
        text.push_str(&format!("    {k} = {}\n", db.settings[k]));
    }
    text.push_str("  modes:\n");
    for m in &db.modes {
        text.push_str(&format!(
            "    {:<18} scene={:<10} mute={:<5} volume={:<3} oc={:<5} led={}\n",
            m.name, m.scene, m.mute, m.volume, m.oc, m.led
        ));
    }
    emit(&text);
    EXIT_SUCCESS
}

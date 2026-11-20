use crate::args::{emit, fixture_path, CliArgs, EXIT_RUNTIME_ERROR, EXIT_SUCCESS};
use msi_gc_core::profiles;

pub fn execute(args: &CliArgs) -> i32 {
    let xml = match std::fs::read_to_string(fixture_path("supports.xml")) {
        Ok(x) => x,
        Err(e) => {
            eprintln!("cannot read fixture supports.xml: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };
    let games = match profiles::parse_supported_games(&xml) {
        Ok(g) => g,
        Err(e) => {
            eprintln!("supports.xml parse failed: {e}");
            return EXIT_RUNTIME_ERROR;
        }
    };

    if args.format_json {
        if let Ok(json) = serde_json::to_string_pretty(&games) {
            emit(&format!("{json}\n"));
            return EXIT_SUCCESS;
        }
    }

    let mut text = format!("supported games ({}):\n", games.len());
    for g in games {
        text.push_str(&format!("  {:<30} {}\n", g.name, g.exe));
    }
    emit(&text);
    EXIT_SUCCESS
}

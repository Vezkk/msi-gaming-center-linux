use crate::args::{emit, fixture_path, CliArgs, EXIT_RUNTIME_ERROR, EXIT_SUCCESS};
use msi_gc_core::fanconfig;

pub fn execute(args: &CliArgs) -> i32 {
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

    if args.format_json {
        let configs = match &args.model_filter {
            Some(m) => db.for_model(m).into_iter().cloned().collect(),
            None => db.configs.clone(),
        };
        if let Ok(json) = serde_json::to_string_pretty(&configs) {
            emit(&format!("{json}\n"));
            return EXIT_SUCCESS;
        }
    }

    let show: Vec<_> = match &args.model_filter {
        Some(m) => db.for_model(m),
        None => db.configs.iter().collect(),
    };
    let mut text = format!(
        "fanconfig version={} models={:?}\n",
        db.version,
        db.models()
    );
    if show.is_empty() {
        text.push_str("no configs match\n");
    }
    for cfg in show {
        text.push_str(&format!(
            "model={} io={}\n",
            cfg.model_name, cfg.io_controller
        ));
        for curve in &cfg.curves {
            let pts: Vec<String> = curve
                .points
                .iter()
                .map(|p| format!("{}C:{}%", p.temperature, p.duty))
                .collect();
            text.push_str(&format!(
                "  {} / {} : {}\n",
                curve.knob_mode,
                curve.name_type,
                pts.join(" ")
            ));
        }
    }
    emit(&text);
    EXIT_SUCCESS
}

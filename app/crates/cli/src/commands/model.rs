// SPDX-License-Identifier: MIT
use crate::args::{emit, emit_json, CliArgs, EXIT_RUNTIME_ERROR, EXIT_SUCCESS};
use msi_gc_core::model;

pub fn execute(args: &CliArgs) -> i32 {
    match model::detect() {
        Ok(m) => {
            if args.format_json {
                emit_json(&m);
                return EXIT_SUCCESS;
            }
            emit(&format!(
                "vendor={} product={} msi={}\n",
                m.vendor,
                m.product,
                m.is_msi()
            ));
            EXIT_SUCCESS
        }
        Err(e) => {
            eprintln!("model detect failed: {e}");
            EXIT_RUNTIME_ERROR
        }
    }
}

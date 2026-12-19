// SPDX-License-Identifier: GPL-3.0-only
use std::process::ExitCode;

fn main() -> ExitCode {
    match swordfare_preflight::run(std::env::args_os().skip(1)) {
        Ok(()) => ExitCode::SUCCESS,
        Err(err) => {
            eprintln!("swordfare-preflight: {err}");
            ExitCode::FAILURE
        }
    }
}

#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Linux host with matching Rust host and MSVC target standard libraries.
# Default to Release. Use --profile dev explicitly for opt-in diagnostics;
# do not recreate the old full-symbol Cargo Debug cache.
set -euo pipefail
cd "$(dirname "$0")/.."
sdk="${RECAVER_SOURCE:-$HOME/CaverEngine}/windows/build/msvc-sysroot"
test -d "$sdk/sdk/lib/um/x86_64" || { echo "Missing MSVC SDK in $sdk" >&2; exit 1; }
export CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_LINKER=lld-link
export CARGO_TARGET_X86_64_PC_WINDOWS_MSVC_RUSTFLAGS="-Lnative=$sdk/crt/lib/x86_64 -Lnative=$sdk/sdk/lib/um/x86_64 -Lnative=$sdk/sdk/lib/ucrt/x86_64"
export CC_x86_64_pc_windows_msvc=clang-cl CXX_x86_64_pc_windows_msvc=clang-cl AR_x86_64_pc_windows_msvc=llvm-lib
export CFLAGS_x86_64_pc_windows_msvc="-I$sdk/crt/include -I$sdk/sdk/include/ucrt -I$sdk/sdk/include/shared -I$sdk/sdk/include/um"
export CXXFLAGS_x86_64_pc_windows_msvc="$CFLAGS_x86_64_pc_windows_msvc"
profile_selected=false
for arg in "$@"; do
    case "$arg" in
        --release|-r|--profile|--profile=*) profile_selected=true ;;
    esac
done
if ! "$profile_selected"; then
    set -- --release "$@"
fi
cargo build --locked --target x86_64-pc-windows-msvc "$@"

#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
# Direct developer launch; does not replace Waygate or use ReCaver state.
set -euo pipefail
if (( $# < 1 || $# > 2 )); then
    printf 'Usage: %s STOCK_APK_OR_APKM [PROFILE_NAME]\n' "$0" >&2
    exit 2
fi
package=$(realpath -- "$1")
profile=${2:-test}
if [[ ! $profile =~ ^[a-zA-Z0-9][a-zA-Z0-9_-]{0,31}$ ]]; then
    echo "Invalid test profile name" >&2
    exit 2
fi
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
base="${XDG_DATA_HOME:-$HOME/.local/share}/swordfare-dev"
umask 077
mkdir -p -- "$base/profiles"
if [[ -L $base || -L $base/profiles ]]; then
    echo "Refusing a symlinked Swordfare data directory" >&2
    exit 2
fi
state="$base/profiles/$profile"
if [[ ! -e $state ]]; then
    mkdir -- "$state"
    printf 'Swordfare test profile v1\n' >"$state/.swordfare-test-state"
fi
if [[ -L $state || ! -O $state || ! -f $state/.swordfare-test-state || -L $state/.swordfare-test-state ]]; then
    echo "Refusing to use an existing non-test profile" >&2
    exit 2
fi
for name in files cache; do
    mkdir -p -- "$state/$name"
    if [[ -L $state/$name || ! -O $state/$name ]]; then
        echo "Refusing an unowned or symlinked test profile subdirectory" >&2
        exit 2
    fi
done
exec 9>"$state/.local.lock"
flock -n 9 || { echo "The Swordfare test profile is already running" >&2; exit 1; }

work=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-local.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
export CARGO_TARGET_DIR="$work/cargo"
manifest="$here/../preflight/Cargo.toml"
cargo build --locked --release --manifest-path "$manifest"
"$CARGO_TARGET_DIR/release/swordfare-preflight" --write-runner-plan "$package" >"$work/plan"
python3 "$here/stage-stock-assets.py" "$package" "$work/assets"
bash "$here/build-local.sh" "$work/runner"
unset SWORDF_DEV_PLUGIN_PLAN SWORDF_DEV_PLUGIN_DIR SWORDF_SHARED_DOCUMENTS SWORDF_SHARED_RESOURCES SWORDF_DISPLAY_CONTROL SWORDF_DEV_GLOBAL_ASSETS SWORDF_DEV_SELECTED_ASSETS SWORDF_SESSION_STOP_FILE
"$work/runner" --play "$work/assets" "$state" <"$work/plan"

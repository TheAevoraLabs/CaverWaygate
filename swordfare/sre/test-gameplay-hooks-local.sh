#!/usr/bin/env bash
set -euo pipefail
if [[ $# != 4 ]]; then
    echo 'Usage: test-gameplay-hooks-local.sh RUNNER PREFLIGHT STOCK_ARM64_ELF RESOURCES_DIR' >&2
    exit 2
fi
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
runner=$(realpath -- "$1")
preflight=$(realpath -- "$2")
stock=$(realpath -- "$3")
resources=$(realpath -- "$4")
work=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-hooks-test.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
mkdir -p "$work/files" "$work/cache"
cc=("${CLANG:-clang}" --target=aarch64-linux-android24 -nostdlib -shared -fPIC -fuse-ld=lld)
"${cc[@]}" -Wl,-soname,libGlossHook.so "$here/gameplay_hooks_link_fixture.c" -o "$work/libGlossHook.so"
"${cc[@]}" -O1 -Wl,-soname,libgameplayfixture.so "$here/gameplay_hooks_fixture.c" \
    -L"$work" -lGlossHook -o "$work/libgameplayfixture.so"
"$preflight" --write-plugin-plan "$work/libgameplayfixture.so" >"$work/plugin.plan"
"$preflight" --write-runner-plan "$stock" >"$work/stock.plan"
env -u SWORDF_SHARED_DOCUMENTS -u SWORDF_DEV_PLUGIN_DIR -u SWORDF_DEV_GLOBAL_ASSETS \
    -u SWORDF_DEV_SELECTED_ASSETS -u SWORDF_RCSP_EVENTS -u SWORDF_DISPLAY_CONTROL \
    -u SWORDF_SESSION_STOP_FILE -u SWORDF_SMOKE_TOUCHES -u SWORDF_SMOKE_FRAMES \
    -u SWORDF_SMOKE_FRAME SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy ALSOFT_DRIVERS=null \
    SWORDF_SHARED_RESOURCES=1 SWORDF_DEV_PLUGIN_PLAN="$work/plugin.plan" \
    SWORDF_TEST_MOD_INIT_RESULT=0x47484f4b \
    "$runner" --menu-smoke "$resources" "$work" <"$work/stock.plan" >"$work/result"
cat "$work/result"
grep -qx 'kiwi_guest_modules=1 kiwi_guest_lifecycle_callbacks=1' "$work/result"
grep -qx 'stock_frames_returned=120' "$work/result"
grep -qx 'registered_destructors_finished=true' "$work/result"

#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
neo=${SWORDFARE_NEO:-"$HOME/SwordfareNeo"}
dep=${DYNARMIC_SOURCE:-"$neo/deps/dynarmic"}
libs=${DYNARMIC_LIB_DIR:-"$neo/bin/libs"}
out=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-init.XXXXXXXX")
trap 'rm -rf -- "$out"' EXIT
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -I"$dep/src" -I"$here/../.." $(pkg-config --cflags sdl3 glesv1_cm libmpg123) \
    "$here/init_probe.cpp" "$here/../cpu/guest_machine.cpp" \
    "$here/../android/runtime.cpp" "$here/../platform/guest_files.cpp" "$here/../platform/guest_format.cpp" \
    "$here/../graphics/Gles1Context.cpp" "$here/../graphics/GuestGles1.cpp" \
    "$here/../audio/OpenALHost.cpp" "$here/../audio/GuestOpenAL.cpp" "$here/../audio/MusicPlayer.cpp" "$here/../platform/bionic.cpp" "$here/../platform/guest_math.cpp" "$here/../platform/guest_locale.cpp" "$here/../platform/guest_numeric.cpp" "$here/../loader/plan.cpp" \
    "$libs/libdynarmic.a" "$libs/libZydis.a" "$libs/libZycore.a" \
    "$libs/libmcl.a" "$libs/libfmt.a" -pthread -ldl -lz $(pkg-config --libs sdl3 libmpg123) -o "$out/initialize"
if [[ ( ${1:-} == --through-jni || ${1:-} == --first-frame || ${1:-} == --play || ${1:-} == --menu-smoke ) && $# == 2 ]]; then
    state=$out
    if [[ -n ${SWORDF_SMOKE_STATE:-} ]]; then
        state=${SWORDF_SMOKE_STATE}
        if [[ ! -d $state || -L $state || ! -O $state || ! -f $state/.swordfare-test-state || -L $state/.swordfare-test-state ]]; then
            echo "Expected a private disposable test-state directory marked .swordfare-test-state" >&2
            exit 2
        fi
    fi
    mkdir -p "$state/files" "$state/cache"
    "$out/initialize" "$1" "$2" "$state"
else
    "$out/initialize" "$@"
fi

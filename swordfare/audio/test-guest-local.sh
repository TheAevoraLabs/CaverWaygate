#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
neo=${SWORDFARE_NEO:-"$HOME/SwordfareNeo"}
dep=${DYNARMIC_SOURCE:-"$neo/deps/dynarmic"}
libs=${DYNARMIC_LIB_DIR:-"$neo/bin/libs"}
out=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-audio.XXXXXXXX")
trap 'rm -rf -- "$out"' EXIT
for profile in debug release; do
    flags=(-O0 -g)
    if [[ "$profile" == release ]]; then flags=(-O2 -DNDEBUG); fi
    "${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror "${flags[@]}" -I"$dep/src" \
        "$here/../cpu/guest_machine.cpp" "$here/GuestOpenAL.cpp" \
        "$here/OpenALHost.cpp" "$here/guest_audio_test.cpp" \
        "$libs/libdynarmic.a" "$libs/libZydis.a" "$libs/libZycore.a" \
        "$libs/libmcl.a" "$libs/libfmt.a" -ldl -pthread -o "$out/audio-$profile"
    ALSOFT_DRIVERS=null "$out/audio-$profile"
done

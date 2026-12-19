#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
neo=${SWORDFARE_NEO:-"$HOME/SwordfareNeo"}
dep=${DYNARMIC_SOURCE:-"$neo/deps/dynarmic"}
libs=${DYNARMIC_LIB_DIR:-"$neo/bin/libs"}
out=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-guest-gles.XXXXXXXX")
trap 'rm -rf -- "$out"' EXIT
read -ra sdl_cflags <<< "$(pkg-config --cflags sdl3)"
read -ra sdl_libs <<< "$(pkg-config --libs sdl3)"
"${CXX:-c++}" -std=c++17 "${OPT:--O2}" -Wall -Wextra -Werror -pedantic -I"$dep/src" "${sdl_cflags[@]}" \
    "$here/guest_gles1_smoke.cpp" "$here/Gles1Context.cpp" "$here/GuestGles1.cpp" \
    "$here/../cpu/guest_machine.cpp" \
    "$libs/libdynarmic.a" "$libs/libZydis.a" "$libs/libZycore.a" \
    "$libs/libmcl.a" "$libs/libfmt.a" "${sdl_libs[@]}" -pthread -o "$out/guest-gles"
SDL_VIDEODRIVER=${SDL_VIDEODRIVER:-offscreen} "$out/guest-gles"

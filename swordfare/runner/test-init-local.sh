#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
neo=${SWORDFARE_NEO:-"$HOME/SwordfareNeo"}
dep=${DYNARMIC_SOURCE:-"$neo/deps/dynarmic"}
libs=${DYNARMIC_LIB_DIR:-"$neo/bin/libs"}
out=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-init.XXXXXXXX")
trap 'rm -rf -- "$out"' EXIT
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -I"$dep/src" -I"$here/../.." $(pkg-config --cflags sdl3 glesv1_cm) \
    "$here/init_probe.cpp" "$here/../cpu/guest_machine.cpp" \
    "$here/../android/runtime.cpp" "$here/../platform/guest_files.cpp" \
    "$here/../graphics/Gles1Context.cpp" "$here/../graphics/GuestGles1.cpp" \
    "$here/../audio/OpenALHost.cpp" "$here/../audio/GuestOpenAL.cpp" "$here/../platform/bionic.cpp" "$here/../platform/guest_math.cpp" "$here/../loader/plan.cpp" \
    "$libs/libdynarmic.a" "$libs/libZydis.a" "$libs/libZycore.a" \
    "$libs/libmcl.a" "$libs/libfmt.a" -pthread -ldl -lz $(pkg-config --libs sdl3) -o "$out/initialize"
if [[ ( ${1:-} == --through-jni || ${1:-} == --first-frame ) && $# == 2 ]]; then
    mkdir "$out/files" "$out/cache"
    "$out/initialize" "$1" "$2" "$out"
else
    "$out/initialize" "$@"
fi

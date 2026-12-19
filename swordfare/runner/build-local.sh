#!/usr/bin/env bash
set -euo pipefail
if [[ $# != 1 ]]; then echo "Usage: $0 OUTPUT_EXECUTABLE" >&2; exit 2; fi
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
neo=${SWORDFARE_NEO:-"$HOME/SwordfareNeo"}
dep=${DYNARMIC_SOURCE:-"$neo/deps/dynarmic"}
libs=${DYNARMIC_LIB_DIR:-"$neo/bin/libs"}
revision=$(git -C "$here" rev-parse --short HEAD 2>/dev/null || echo local)
"${CXX:-c++}" "-DSWORDF_BUILD_REVISION=\"$revision\"" -std=c++17 -O2 -Wall -Wextra -Werror -I"$dep/src" -I"$here/../.." $(pkg-config --cflags sdl3 glesv1_cm libmpg123) \
    "$here/init_probe.cpp" "$here/stock_controls.cpp" "$here/../abi/adapter.cpp" "$here/../cpu/guest_machine.cpp" \
    "$here/../sre/gameplay_hooks.cpp" "$here/../android/runtime.cpp" "$here/../android/jni_table.cpp" "$here/../platform/guest_files.cpp" "$here/../platform/guest_format.cpp" "$here/../platform/guest_pthread.cpp" \
    "$here/../graphics/Gles1Context.cpp" "$here/../graphics/GuestGles1.cpp" \
    "$here/../audio/OpenALHost.cpp" "$here/../audio/GuestOpenAL.cpp" "$here/../audio/MusicPlayer.cpp" "$here/../platform/bionic.cpp" "$here/../platform/host_process.cpp" "$here/../platform/guest_math.cpp" "$here/../platform/guest_locale.cpp" "$here/../platform/guest_numeric.cpp" "$here/../loader/plan.cpp" "$here/../loader/multi_link.cpp" \
    "$libs/libdynarmic.a" "$libs/libZydis.a" "$libs/libZycore.a" \
    "$libs/libmcl.a" "$libs/libfmt.a" -pthread -ldl -lz $(pkg-config --libs sdl3 libmpg123) -o "$1"

#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
neo=${SWORDFARE_NEO:-"$HOME/SwordfareNeo"}
dep=${DYNARMIC_SOURCE:-"$neo/deps/dynarmic"}
libs=${DYNARMIC_LIB_DIR:-"$neo/bin/libs"}
out=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-numeric.XXXXXXXX")
trap 'rm -rf -- "$out"' EXIT
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -I"$dep/src" \
    "$here/../cpu/guest_machine.cpp" "$here/guest_numeric.cpp" "$here/guest_numeric_test.cpp" \
    "$libs/libdynarmic.a" "$libs/libZydis.a" "$libs/libZycore.a" \
    "$libs/libmcl.a" "$libs/libfmt.a" -pthread -o "$out/guest_numeric_test"
"$out/guest_numeric_test"

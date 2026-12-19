#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
neo=${SWORDFARE_NEO:-"$HOME/SwordfareNeo"}
dep=${DYNARMIC_SOURCE:-"$neo/deps/dynarmic"}
libs=${DYNARMIC_LIB_DIR:-"$neo/bin/libs"}
out=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-cpu.XXXXXXXX")
trap 'rm -rf -- "$out"' EXIT
sources=("$here/a64_smoke.cpp")
guest_machine=0
if [[ ${1:-} == --guest-machine ]]; then
    shift
    guest_machine=1
    if (( $# )); then
        echo "Usage: $0 [--guest-machine | --vector2-probe-bytes]" >&2
        exit 2
    fi
    sources=("$here/guest_machine.cpp" "$here/guest_machine_test.cpp")
fi
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -I"$dep/src" \
    "${sources[@]}" \
    "$libs/libdynarmic.a" "$libs/libZydis.a" "$libs/libZycore.a" \
    "$libs/libmcl.a" "$libs/libfmt.a" -pthread -o "$out/a64_smoke"
"$out/a64_smoke" "$@"
if (( guest_machine )); then "$out/a64_smoke" --rw-page-table; fi

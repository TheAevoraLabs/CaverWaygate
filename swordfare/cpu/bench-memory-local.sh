#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
neo=${SWORDFARE_NEO:-"$HOME/SwordfareNeo"}
dep=${DYNARMIC_SOURCE:-"$neo/deps/dynarmic"}
libs=${DYNARMIC_LIB_DIR:-"$neo/bin/libs"}
out=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-memory-bench.XXXXXXXX")
trap 'rm -rf -- "$out"' EXIT
"${CXX:-c++}" -std=c++17 -O3 -DNDEBUG -Wall -Wextra -Werror -I"$dep/src" -I"$here" \
    "${CPU_IMPL:-$here/guest_machine.cpp}" "$here/guest_memory_bench.cpp" \
    "$libs/libdynarmic.a" "$libs/libZydis.a" "$libs/libZycore.a" \
    "$libs/libmcl.a" "$libs/libfmt.a" -pthread -o "$out/guest_memory_bench"
for (( i=0; i<${RUNS:-3}; ++i )); do
    "$out/guest_memory_bench" "$@"
    "$out/guest_memory_bench" --rw-page-table "$@"
done

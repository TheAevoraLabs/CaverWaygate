#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
out=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-abi.XXXXXXXX")
trap 'rm -rf -- "$out"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -pedantic -c "$here/test_session.c" -o "$out/test_session.o"
"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Werror -pedantic "$here/adapter.cpp" \
    "$here/test_backend.cpp" "$out/test_session.o" -pthread -o "$out/test_session"
"$out/test_session"

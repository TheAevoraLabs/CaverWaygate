#!/usr/bin/env bash
set -eu
cd -- "$(dirname -- "$0")"
build=$(mktemp -d)
trap 'rm -rf -- "$build"' EXIT
for profile in debug release; do
  flags=(-O0 -g)
  if [[ "$profile" == release ]]; then flags=(-O2 -DNDEBUG); fi
  "${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror "${flags[@]}" OpenALHost.cpp smoke.cpp -ldl -o "$build/swordfare-audio-$profile"
  ALSOFT_DRIVERS=null "$build/swordfare-audio-$profile"
done

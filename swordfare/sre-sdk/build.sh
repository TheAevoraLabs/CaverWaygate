#!/usr/bin/env bash
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
ndk=${ANDROID_NDK_HOME:-"$HOME/android-ndk-r27d"}
sdk=${RECAVER_SDK:-"$HOME/ReCaver-SDK"}
stock=${SWORDF_STOCK_SO:-"$HOME/CaverEngine/reference/binary/arm64-v8a/libswordigo.so"}
bin="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"
out=${1:?Usage: build.sh /path/to/output.so}
echo "c2f567a34ec7bed9cf6b0af0ce88e9c925c11e5c2a2f2fbd8604461cf93aae7d  $stock" | sha256sum --check --status
"$bin/aarch64-linux-android24-clang++" -std=c++17 -O2 -fPIC -shared -nostdlib \
    -fno-exceptions -fno-rtti -fvisibility=hidden -Wall -Wextra -Werror \
    -Wl,-soname,libsre_starter.so -I"$sdk/include" "$here/mod.cpp" "$stock" -o "$out"
test "$("$bin/llvm-nm" -D --undefined-only --just-symbol-name "$out" | sort)" =     "$(printf '%s\n' _ZNK5Caver7Vector25AngleEv swordfare_sre_subscribe_v1 | sort)"
test "$("$bin/llvm-nm" -D --defined-only --just-symbol-name "$out")" = "mod_init"
"$bin/llvm-readelf" -h -d -r "$out"

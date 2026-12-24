#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-only
set -euo pipefail

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
out=${1:?Usage: build.sh /path/to/libecho_f3.so}

ndk=${ANDROID_NDK_HOME:-"$HOME/android-ndk-r27d"}
if [[ ! -d "$ndk" ]]; then
    ndk="$HOME/workspace/android-sdk/ndk/27.3.13750724"
fi
bin="$ndk/toolchains/llvm/prebuilt/linux-x86_64/bin"

stock=${SWORDF_STOCK_SO:-"$HOME/.local/share/caverwaygate/legacy-engine/libswordigo.so"}
expected_sha="c2f567a34ec7bed9cf6b0af0ce88e9c925c11e5c2a2f2fbd8604461cf93aae7d"
echo "$expected_sha  $stock" | sha256sum --check --status

work=$(mktemp -d "${TMPDIR:-/tmp}/echo-f3-build.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT

cat >"$work/glosshook_stub.c" <<'C'
int GlossInit(void) { __builtin_trap(); }
void* GlossHookByName(const char* a, const char* b, void* c, void** d, void* e) {
    (void)a; (void)b; (void)c; (void)d; (void)e; __builtin_trap();
}
int GlossHookDelete(void* h) { (void)h; __builtin_trap(); }
C

cat >"$work/sre_stub.c" <<'C'
unsigned swordfare_sre_get_telemetry_v1(void* a, unsigned b) {
    (void)a; (void)b; __builtin_trap();
}
C

cat >"$work/libc_stub.c" <<'C'
int snprintf(char* s, unsigned long n, const char* fmt, ...) {
    (void)s; (void)n; (void)fmt; __builtin_trap();
}
C

flags=(--target=aarch64-linux-android24 -nostdlib -shared -fPIC -fuse-ld=lld -Wl,--pack-dyn-relocs=none)
"$bin/clang" "${flags[@]}" -Wl,-soname,libGlossHook.so "$work/glosshook_stub.c" -o "$work/libGlossHook.so"
"$bin/clang" "${flags[@]}" -Wl,-soname,libc.so "$work/libc_stub.c" -o "$work/libc.so"

"$bin/aarch64-linux-android24-clang++" \
    "${flags[@]}" -std=c++17 -O2 -fno-exceptions -fno-rtti -fvisibility=hidden \
    -Wall -Wextra -Werror \
    -Wl,-soname,libecho_f3.so \
    "$here/echo_f3.cpp" \
    "$stock" \
    -L"$work" -lGlossHook -lc \
    -o "$out"

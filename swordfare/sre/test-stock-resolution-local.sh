#!/usr/bin/env bash
set -euo pipefail
if [[ $# != 5 ]]; then
    echo 'Usage: test-stock-resolution-local.sh RUNNER PREFLIGHT STOCK_ELF RESOURCES_DIR SDK_ROOT' >&2
    exit 2
fi
runner=$(realpath -- "$1")
preflight=$(realpath -- "$2")
elf=$(realpath -- "$3")
resources=$(realpath -- "$4")
sdk=$(realpath -- "$5")
include=$(find "$sdk/include/caver" -name Vector2.h -print -quit)
test -n "$include"
work=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-resolve.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/files" "$work/cache"
cat >"$work/stock.c" <<'C'
/* Link interface only; this file is never packaged or loaded. */
void _ZNK5Caver7Vector27RoundedEv(void) { __builtin_trap(); }
const char _ZTSN5Caver5Proto7Vector2E[]="link-only marker";
C
cat >"$work/dl.c" <<'C'
void* dlopen(const char*n,int f){(void)n;(void)f;__builtin_trap();}
void* dlsym(void*h,const char*n){(void)h;(void)n;__builtin_trap();}
C
cat >"$work/mod.cpp" <<'CXX'
#include "Vector2.h"
using Rounded=Caver::Vector2(*)(const Caver::Vector2*);
extern "C" {
extern const char _ZTSN5Caver5Proto7Vector2E[];
void* dlopen(const char*,int);
void* dlsym(void*,const char*);
}
bool matches(const char*a,const char*b) {while (*a && *a==*b) {++a;++b;} return *a==*b;}
extern "C" unsigned mod_init() {
    Caver::Vector2 point(1.8f,-3.1f);
    const auto a=point.Rounded();
    if (a.x!=2.f || a.y!=-3.f) __builtin_trap();
    if (!matches(_ZTSN5Caver5Proto7Vector2E,"N5Caver5Proto7Vector2E")) __builtin_trap();
    void* stock=dlopen("libswordigo.so",2);
    constexpr char name[]="_ZNK5Caver7Vector27RoundedEv";
    const auto scoped=reinterpret_cast<Rounded>(dlsym(stock,name));
    const auto global=reinterpret_cast<Rounded>(dlsym(nullptr,name));
    if (!stock || !scoped || scoped!=global || dlsym(stock,"IDA_only_no_real_export")) __builtin_trap();
    const auto b=scoped(&point);
    if (b.x!=a.x || b.y!=a.y) __builtin_trap();
    return 0x53594d42;
}
CXX
flags=(--target=aarch64-linux-android24 -nostdlib -shared -fPIC -fuse-ld=lld -Wl,--pack-dyn-relocs=none)
"${CLANG:-clang}" "${flags[@]}" -Wl,-soname,libswordigo.so "$work/stock.c" -o "$work/libswordigo.so"
"${CLANG:-clang}" "${flags[@]}" -Wl,-soname,libdl.so "$work/dl.c" -o "$work/libdl.so"
"${CLANGXX:-clang++}" "${flags[@]}" -O1 -fno-rtti -fno-exceptions -I"$(dirname "$include")" \
    -Wl,-soname,libsymbolprobe.so "$work/mod.cpp" -L"$work" -lswordigo -ldl -o "$work/libsymbolprobe.so"
"$preflight" --write-plugin-plan "$work/libsymbolprobe.so" >"$work/mod.plan"
"$preflight" --write-runner-plan "$elf" >"$work/game.plan"
env -u SWORDF_SHARED_DOCUMENTS -u SWORDF_DEV_PLUGIN_DIR -u SWORDF_DEV_GLOBAL_ASSETS \
    -u SWORDF_DEV_SELECTED_ASSETS -u SWORDF_SESSION_STOP_FILE -u SWORDF_DISPLAY_CONTROL \
    -u SWORDF_SMOKE_TOUCHES -u SWORDF_SMOKE_FRAMES -u SWORDF_SMOKE_FRAME \
    SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy ALSOFT_DRIVERS=null \
    SWORDF_SHARED_RESOURCES=1 SWORDF_DEV_PLUGIN_PLAN="$work/mod.plan" \
    SWORDF_TEST_MOD_INIT_RESULT=0x53594d42 \
    "$runner" --menu-smoke "$resources" "$work" <"$work/game.plan" >"$work/output"
cat "$work/output"
grep -qx 'kiwi_guest_modules=1 kiwi_guest_lifecycle_callbacks=1' "$work/output"
grep -qx 'stock_frames_returned=120' "$work/output"
grep -qx 'registered_destructors_finished=true' "$work/output"

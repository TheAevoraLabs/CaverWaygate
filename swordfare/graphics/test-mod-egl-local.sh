#!/usr/bin/env bash
set -euo pipefail
if [[ $# != 4 ]]; then
  echo 'Usage: test-mod-egl-local.sh RUNNER PREFLIGHT STOCK_ELF RESOURCES_DIR' >&2
  exit 2
fi
runner=$(realpath -- "$1")
preflight=$(realpath -- "$2")
stock=$(realpath -- "$3")
assets=$(realpath -- "$4")
work=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-mod-egl.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/files" "$work/cache"
# These link-time definitions trap if executed. The runner must use its
# guest gates; the two graphics provider binaries are never included.
cat >"$work/egl.c" <<'C'
void* eglGetProcAddress(const char* n) { (void)n; __builtin_trap(); }
C
cat >"$work/gles.c" <<'C'
#define REQUIRED(name) void name(void) { __builtin_trap(); }
REQUIRED(glGenTextures)
REQUIRED(glBindTexture)
REQUIRED(glTexImage2D)
REQUIRED(glReadPixels)
REQUIRED(glGetIntegerv)
C
cat >"$work/mod.c" <<'C'
typedef unsigned U;
extern void* eglGetProcAddress(const char*);
extern void glGenTextures(int,U*);
extern void glBindTexture(U,U);
extern void glTexImage2D(U,int,int,int,int,int,U,U,const void*);
extern void glReadPixels(int,int,int,int,U,U,void*);
extern void glGetIntegerv(U,int*);
unsigned mod_init(void) {
    void (*gen)(int,U*)=eglGetProcAddress("glGenFramebuffersOES");
    void (*bind)(U,U)=eglGetProcAddress("glBindFramebufferOES");
    void (*attach)(U,U,U,U,int)=eglGetProcAddress("glFramebufferTexture2DOES");
    U (*status)(U)=eglGetProcAddress("glCheckFramebufferStatusOES");
    void (*remove)(int,const U*)=eglGetProcAddress("glDeleteFramebuffersOES");
    if (!gen || !bind || !attach || !status || !remove || eglGetProcAddress("glNoSuchWaygateFixture"))
        __builtin_trap();
    U texture=0,fb=0;
    int current=-1,original=-1;
    const unsigned char input[4]={64,128,192,255};
    unsigned char result[4]={};
    glGetIntegerv(0x8ca6,&original);
    glGenTextures(1,&texture);
    glBindTexture(0x0de1,texture);
    glTexImage2D(0x0de1,0,0x1908,1,1,0,0x1908,0x1401,input);
    gen(1,&fb);
    if (!texture || !fb) __builtin_trap();
    bind(0x8d40,fb);
    attach(0x8d40,0x8ce0,0x0de1,texture,0);
    glGetIntegerv(0x8ca6,&current);
    if (status(0x8d40)!=0x8cd5 || (U)current!=fb) __builtin_trap();
    glReadPixels(0,0,1,1,0x1908,0x1401,result);
    for (int i=0;i<4;++i) if (result[i]!=input[i]) __builtin_trap();
    bind(0x8d40,(U)original);
    remove(1,&fb);
    glGetIntegerv(0x8ca6,&current);
    if (current!=original) __builtin_trap();
    return 0x45474c21;
}
C
clang=("${CLANG:-clang}" --target=aarch64-linux-android24 -nostdlib -shared -fPIC -fuse-ld=lld -Wl,--pack-dyn-relocs=none)
"${clang[@]}" -Wl,-soname,libEGL.so "$work/egl.c" -o "$work/libEGL.so"
"${clang[@]}" -Wl,-soname,libGLESv1_CM.so "$work/gles.c" -o "$work/libGLESv1_CM.so"
"${clang[@]}" "$work/mod.c" -L"$work" -lEGL -lGLESv1_CM -o "$work/libeglsmoke.so"
"$preflight" --write-plugin-plan "$work/libeglsmoke.so" >"$work/egl.plan"
"$preflight" --write-runner-plan "$stock" >"$work/stock.plan"
env -u SWORDF_SHARED_DOCUMENTS -u SWORDF_DEV_PLUGIN_DIR -u SWORDF_DEV_GLOBAL_ASSETS \
  -u SWORDF_DEV_SELECTED_ASSETS SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy ALSOFT_DRIVERS=null \
  SWORDF_SHARED_RESOURCES=1 SWORDF_DEV_PLUGIN_PLAN="$work/egl.plan" \
  SWORDF_FFP_CONTEXT=compat SWORDF_RENDER_SCALE=70 SWORDF_TEST_MOD_INIT_RESULT=0x45474c21 \
  "$runner" --menu-smoke "$assets" "$work" <"$work/stock.plan" >"$work/result"
cat "$work/result"
grep -qx 'kiwi_guest_modules=1 kiwi_guest_lifecycle_callbacks=1' "$work/result"
grep -qx 'stock_frames_returned=120' "$work/result"
grep -qx 'registered_destructors_finished=true' "$work/result"

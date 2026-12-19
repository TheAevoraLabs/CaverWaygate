#!/usr/bin/env bash
set -euo pipefail
if [[ $# != 4 || -z ${ANDROID_NDK_HOME:-} ]]; then
  echo 'Usage: ANDROID_NDK_HOME=... test-mod-runtime-local.sh RUNNER PREFLIGHT STOCK_ELF RESOURCES_DIR' >&2
  exit 2
fi
runner=$(realpath -- "$1")
preflight=$(realpath -- "$2")
stock=$(realpath -- "$3")
assets=$(realpath -- "$4")
work=$(mktemp -d "${TMPDIR:-/tmp}/swordfare-mod-runtime.XXXXXXXX")
trap 'rm -rf -- "$work"' EXIT
mkdir "$work/files" "$work/cache"
cat >"$work/mod.c" <<'C'
#define _GNU_SOURCE 1
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#define CHECK(x) do { if (!(x)) __builtin_trap(); } while (0)
static pthread_rwlock_t rw = PTHREAD_RWLOCK_INITIALIZER;
static pthread_key_t key;
static int started, entered, destructors;
static pthread_t parent;
static char value;
static void cleanup(void* arg) {
  CHECK(pthread_self()!=parent && arg==&value && !pthread_getspecific(key));
  if (++destructors==1) CHECK(!pthread_setspecific(key,arg));
}
static void* run(void* arg) {
  CHECK(pthread_self()!=parent && arg==&value && pthread_getspecific(key)==0);
  errno=ERANGE;
  CHECK(!pthread_setspecific(key,arg));
  __atomic_store_n(&started,1,__ATOMIC_RELEASE);
  CHECK(!pthread_rwlock_rdlock(&rw));
  entered=1;
  CHECK(!pthread_rwlock_unlock(&rw) && errno==ERANGE);
  return arg;
}
static void* detached(void* arg) {
  CHECK(pthread_self()!=parent && arg==&value);
  __atomic_store_n(&started,2,__ATOMIC_RELEASE);
  return 0;
}
static int print(char** out,const char* fmt,...) {
  va_list args;
  va_start(args,fmt);
  int n=vasprintf(out,fmt,args);
  va_end(args);
  return n;
}
unsigned mod_init(void) {
  int n=-1;
  char word[16];
  CHECK(sscanf("42 arm64","%d %15s",&n,word)==2 && n==42 && !strcmp(word,"arm64"));
  char* str=0;
  CHECK(print(&str,"%s:%d",word,n)==8 && str && !strcmp(str,"arm64:42"));
  free(str);
  Dl_info info;
  CHECK(dladdr((void*)&mod_init,&info)==1 && info.dli_fbase && info.dli_saddr==(void*)&mod_init &&
        info.dli_fname && info.dli_sname && !strcmp(info.dli_sname,"mod_init"));
  openlog("swordfare-runtime-fixture",LOG_PID,LOG_USER);
  syslog(LOG_NOTICE,"thread test %s:%d",word,n);
  closelog();
  pthread_attr_t attr;
  pthread_t thread;
  parent=pthread_self();
  errno=EDOM;
  CHECK(!pthread_attr_init(&attr));
  CHECK(!pthread_attr_setdetachstate(&attr,PTHREAD_CREATE_JOINABLE));
  CHECK(!pthread_key_create(&key,cleanup));
  CHECK(!pthread_rwlock_wrlock(&rw));
  CHECK(!pthread_create(&thread,&attr,run,&value));
  for (unsigned i=0;!__atomic_load_n(&started,__ATOMIC_ACQUIRE) && i<1000000;++i) {}
  CHECK(started==1 && !entered && errno==EDOM);
  CHECK(!pthread_rwlock_unlock(&rw));
  void* result=0;
  CHECK(!pthread_join(thread,&result) && result==&value && entered && destructors==2 && errno==EDOM);
  CHECK(!pthread_key_delete(key));
  CHECK(!pthread_attr_setdetachstate(&attr,PTHREAD_CREATE_DETACHED));
  CHECK(!pthread_create(&thread,&attr,detached,&value));
  CHECK(!pthread_attr_destroy(&attr));
  for (unsigned i=0;__atomic_load_n(&started,__ATOMIC_ACQUIRE)!=2 && i<1000000;++i) {}
  CHECK(started==2);
  return 0x52554e21;
}
C
clang="$ANDROID_NDK_HOME/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang"
"$clang" -O2 -mno-outline-atomics -nostdlib -fno-builtin -shared -fPIC \
  -Wl,--pack-dyn-relocs=none "$work/mod.c" -lc -ldl -o "$work/libswordfare_runtime_fixture.so"
"$preflight" --write-plugin-plan "$work/libswordfare_runtime_fixture.so" >"$work/plugin.plan"
"$preflight" --write-runner-plan "$stock" >"$work/stock.plan"
env -u SWORDF_SHARED_DOCUMENTS -u SWORDF_DEV_PLUGIN_DIR -u SWORDF_DEV_GLOBAL_ASSETS \
  -u SWORDF_DEV_SELECTED_ASSETS SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy ALSOFT_DRIVERS=null \
  SWORDF_SHARED_RESOURCES=1 SWORDF_DEV_PLUGIN_PLAN="$work/plugin.plan" \
  SWORDF_TEST_MOD_INIT_RESULT=0x52554e21 \
  "$runner" --menu-smoke "$assets" "$work" <"$work/stock.plan" >"$work/result" 2>&1 || { cat "$work/result"; exit 1; }
cat "$work/result"
grep -q 'thread test arm64:42' "$work/result"
grep -qx 'kiwi_guest_modules=1 kiwi_guest_lifecycle_callbacks=1' "$work/result"
grep -qx 'stock_frames_returned=120' "$work/result"
grep -qx 'registered_destructors_finished=true' "$work/result"

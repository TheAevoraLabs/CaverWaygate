/* SPDX-License-Identifier: GPL-3.0-only */
typedef unsigned long word;
typedef struct { float x,y; } Vector2;
typedef float (*Angle)(const Vector2*);
typedef struct { void* hook; const char* path; void* address; word size; } HookInfo;
extern void* GlossOpen(const char*);
extern word GlossSymbol(void*, const char*, word*);
extern word ProHookSymbol(void*, const char*, word*);
extern void* GlossHookByName(const char*,const char*,Angle,Angle*,void(*)(HookInfo));
extern void GlossHookEnable(void*);
extern void GlossHookDisable(void*);
extern void GlossHookDelete(void*);
extern int GlossClose(void*,_Bool);
extern Angle GlossHookGetOriglFunc(void*);
extern void* GlossHookGetPrevHook(void*);
extern void* GlossHookGetNextHook(void*);
extern int GlossHookGetTotalCount(Angle,int);
static const char lib[]="libswordigo.so", symbol[]="_ZNK5Caver7Vector25AngleEv";
static Angle original, preceding;
static void* notified;
static volatile unsigned calls;
static void notification(HookInfo info) {
    if (info.hook && info.path && info.path[0]=='l' && info.size==0x5c && info.address)
        notified=info.hook;
}
static float detour(const Vector2* v) {
    ++calls;
    return original(v)+3.0f;
}
static float latest(const Vector2* v) { return preceding(v)+5.0f; }
static unsigned run(void) {
    Vector2 v={1,0};
    word size=0;
    void* h=GlossOpen(lib);
    Angle stock=(Angle)GlossSymbol(h,symbol,&size);
    if (!h || !stock || size!=0x5c || (Angle)ProHookSymbol(h,symbol,0)!=stock)
        return 0xBAD0001;
    float baseline=stock(&v);
    void* handle=GlossHookByName(lib,symbol,detour,&original,notification);
    if (!handle || handle!=notified || !original) return 0xBAD0002;
    if (stock(&v)!=baseline+3.0f || calls!=1) return 0xBAD0003;
    if (original(&v)!=baseline || calls!=1) return 0xBAD0004;
    GlossHookDisable(handle);
    if (stock(&v)!=baseline || calls!=1) return 0xBAD0005;
    GlossHookEnable(handle);
    if (stock(&v)!=baseline+3.0f || calls!=2) return 0xBAD0006;
    GlossHookDelete(handle);
    if (stock(&v)!=baseline || original(&v)!=baseline || calls!=2)
        return 0xBAD0007;
    // Cross both historical limits: 64 records and 128 callback buffers.
    // Retained original tokens must keep working after future installations.
    Angle earliest=original;
    for (unsigned i=0;i<160;++i) {
        notified=0;
        void* next=GlossHookByName(lib,symbol,detour,&original,notification);
        if (!next || next!=notified || original==earliest ||
            original(&v)!=baseline || earliest(&v)!=baseline || stock(&v)!=baseline+3.0f)
            return 0xBAD0010;
        GlossHookDelete(next);
    }
    // A stock JNI export is an ELF function even though its name is not
    // C++ mangled. Install and delete without invoking it out of context.
    const char jni[]="Java_com_touchfoo_swordigo_Native_drawApplication";
    if (GlossHookByName(lib,jni+5,detour,&original,0)) return 0xBAD0011;
    void* draw=GlossHookByName(lib,jni,detour,&original,0);
    if (!draw || !original) return 0xBAD0012;
    GlossHookDelete(draw);
    handle=GlossHookByName(lib,symbol,detour,&original,0);
    void* upper=GlossHookByName(lib,symbol,latest,&preceding,0);
    if (!handle || !upper || !preceding || GlossHookGetTotalCount(stock,3)!=2 ||
        GlossHookGetPrevHook(upper)!=handle || GlossHookGetNextHook(handle)!=upper)
        return 0xBAD0008;
    Angle pristine=GlossHookGetOriglFunc(upper);
    if (!pristine || pristine(&v)!=baseline || stock(&v)!=baseline+8.0f)
        return 0xBAD0009;
    GlossHookDisable(handle);
    if (stock(&v)!=baseline+5.0f) return 0xBAD000A;
    GlossHookEnable(handle);
    GlossHookDelete(upper);
    if (stock(&v)!=baseline+3.0f || GlossHookGetTotalCount(stock,3)!=1)
        return 0xBAD000B;
    GlossHookDelete(handle);
    if (stock(&v)!=baseline || GlossClose(h,0)!=0 || GlossSymbol(h,symbol,0))
        return 0xBAD000C;
    return 0x47484F4B;
}

/* The normal Waygate launcher intentionally does not set the fixture's
 * expected-return variable, so fail the guest test there too. */
unsigned mod_init(void) {
    unsigned result=run();
    if (result!=0x47484F4B) __builtin_trap();
    return result;
}

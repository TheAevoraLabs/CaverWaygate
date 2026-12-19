// SPDX-License-Identifier: GPL-3.0-only
#include "Gles1Context.h"
#include <cmath>
#include <cstdio>

int main() {
    using Context=swordfare::Gles1Context;
    std::string error;
    auto ctx=Context::Create(Context::DisplayMode::WindowedPreset,640,360,false,error,0,
                             Context::FixedFunctionApi::DesktopCompatibility);
    const auto fail=[&](const char* reason) {
        std::fprintf(stderr,"%s: %s\n",reason,error.c_str());return 1;
    };
    if (!ctx || !ctx->DesktopCompatibility()) return fail("desktop GL unavailable");
    const auto clear_color=reinterpret_cast<void(*)(float,float,float,float)>(ctx->GetProcAddress("glClearColor"));
    const auto clear=reinterpret_cast<void(*)(unsigned)>(ctx->GetProcAddress("glClear"));
    const auto gl_error=reinterpret_cast<unsigned(*)()>(ctx->GetProcAddress("glGetError"));
    const auto viewport=reinterpret_cast<void(*)(int,int,int,int)>(ctx->GetProcAddress("glViewport"));
    if (!clear_color || !clear || !gl_error || !viewport) return fail("missing GL functions");
    for (auto preset:{std::pair<unsigned,unsigned>{70,125},{85,110},{100,100}}) {
        if (!ctx->SetCanvas(preset.first,preset.second,error)) return fail("set canvas");
        int w=0,h=0,pw=0,ph=0;
        if (!ctx->RenderSize(w,h) || !ctx->DrawableSize(pw,ph) ||
            w!=pw*static_cast<int>(preset.first)/100 || h!=ph*static_cast<int>(preset.first)/100)
            return fail("render dimensions");
        float x=pw/2.f,y=ph/2.f;
        if (!ctx->ToRender(x,y) || std::abs(x-w/2.f)>1.f || std::abs(y-h/2.f)>1.f)
            return fail("scaled input center");
        viewport(0,0,w,h);
        clear_color(.2f,.4f,.6f,1.f);
        clear(0x4100);
        if (!ctx->Swap(error) || gl_error()!=0) return fail("scaled frame present");
        std::printf("display %dx%d, render %dx%d at %u%%, zoom %u%%\n",pw,ph,w,h,preset.first,preset.second);
    }
    return 0;
}

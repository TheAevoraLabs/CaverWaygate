#include "Gles1Context.h"
#include <cstdio>

int main() {
    using Context = swordfare::Gles1Context;
    using Mode = Context::DisplayMode;
    std::string error;
    for (auto mode : {Mode::Auto, Mode::WindowedNative, Mode::WindowedPreset, Mode::Fullscreen}) {
        auto ctx = Context::Create(mode, 640, 400, true, error);
        const auto fail = [&](const char* why) {
            std::fprintf(stderr, "%d: %s: %s\n", static_cast<int>(mode), why, error.c_str());
            return 1;
        };
        if (!ctx || ctx->IsFullscreen() != (mode == Mode::Fullscreen)) return fail("create mode");
        auto* window = SDL_GetWindowFromID(ctx->WindowId());
        const auto size = [&](const char* label) {
            int w=0,h=0,lw=0,lh=0;
            if (!SDL_GetWindowSize(window,&lw,&lh) || !ctx->DrawableSize(w,h)) return false;
            float x=static_cast<float>(lw), y=static_cast<float>(lh);
            std::printf("%s: %d x %d logical, %d x %d pixels\n", label,lw,lh,w,h);
            return ctx->ToDrawable(x,y) && x == w && y == h && ctx->Swap(error);
        };
        if (!size("initial")) return fail("initial dimensions");
        if (!ctx->SetDisplayMode(Mode::WindowedPreset,540,320,error)) return fail("resize");
        int width=0,height=0;
        if (!SDL_GetWindowSize(window,&width,&height) ||
            (mode != Mode::WindowedNative && (width != 540 || height != 320)) ||
            !size("resized")) return fail("resized dimensions");
        if (!ctx->SetFullscreen(true,error) || !size("fullscreen") ||
            !ctx->SetFullscreen(false,error) || !size("restored")) return fail("fullscreen roundtrip");
    }
}

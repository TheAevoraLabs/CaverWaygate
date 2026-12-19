#include "Gles1Context.h"
#include <algorithm>
#include <cstring>
#include <cstdio>

namespace swordfare {
namespace {
bool FitWindowSize(Gles1Context::DisplayMode mode, SDL_DisplayID display,
                   int& width, int& height, std::string& error) {
    using Mode = Gles1Context::DisplayMode;
    SDL_Rect usable{};
    if (!display || !SDL_GetDisplayUsableBounds(display, &usable) ||
        usable.w <= 0 || usable.h <= 0) {
        error = SDL_GetError();
        if (error.empty()) error = "No usable SDL display";
        return false;
    }
    if (mode == Mode::WindowedNative) {
        width = usable.w;
        height = usable.h;
    } else {
        const double fraction = mode == Mode::Auto ? 0.8 : 1.0;
        const double fit = std::min({1.0, fraction * usable.w / width,
                                    fraction * usable.h / height});
        width = std::max(1, static_cast<int>(width * fit));
        height = std::max(1, static_cast<int>(height * fit));
    }
    return true;
}
} // namespace

std::unique_ptr<Gles1Context> Gles1Context::Create(int width, int height, bool visible,
                                                   std::string& error) {
    return CreateImpl(width, height, visible, nullptr, error, 0, FixedFunctionApi::NativeGles);
}

std::unique_ptr<Gles1Context> Gles1Context::Create(DisplayMode mode, int width, int height,
                                                   bool visible, std::string& error, unsigned samples,
                                                   FixedFunctionApi preferred) {
    if (samples != 0 && samples != 4) {
        error = "Expected zero or four requested samples";
        return {};
    }
    const auto attempt = [&](FixedFunctionApi api) {
        auto context=CreateImpl(width, height, visible, &mode, error, samples, api);
        if (!context && samples) context=CreateImpl(width, height, visible, &mode, error, 0, api);
        return context;
    };
    auto context=attempt(preferred);
    if (!context && preferred==FixedFunctionApi::DesktopCompatibility)
        context=attempt(FixedFunctionApi::NativeGles);
    return context;
}

std::unique_ptr<Gles1Context> Gles1Context::CreateImpl(int width, int height, bool visible,
                                                       const DisplayMode* mode, std::string& error,
                                                       unsigned samples, FixedFunctionApi api) {
    error.clear();
    if (width <= 0 || height <= 0) {
        error = "Invalid GLES surface size";
        return {};
    }
    std::unique_ptr<Gles1Context> result(new Gles1Context);
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) {
        error = SDL_GetError();
        return {};
    }
    result->initialized_ = true;

    if (mode && *mode == DisplayMode::Fullscreen && !visible) {
        error = "Fullscreen requires a visible window";
        return {};
    }
    if (mode && visible &&
        !FitWindowSize(*mode, SDL_GetPrimaryDisplay(), width, height, error))
        return {};

    const bool desktop=api==FixedFunctionApi::DesktopCompatibility;
    result->desktop_compatibility_=desktop;
    if (!SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, desktop ?
            SDL_GL_CONTEXT_PROFILE_COMPATIBILITY : SDL_GL_CONTEXT_PROFILE_ES) ||
        !SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, desktop ? 2 : 1) ||
        !SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1) ||
        !SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 16) ||
        !SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8) ||
        !SDL_GL_SetAttribute(SDL_GL_MULTISAMPLEBUFFERS, samples ? 1 : 0) ||
        !SDL_GL_SetAttribute(SDL_GL_MULTISAMPLESAMPLES, static_cast<int>(samples))) {
        error = SDL_GetError();
        return {};
    }

    SDL_WindowFlags flags = SDL_WINDOW_OPENGL;
    flags |= visible ? SDL_WINDOW_RESIZABLE : SDL_WINDOW_HIDDEN;
    if (mode && visible) flags |= SDL_WINDOW_HIGH_PIXEL_DENSITY;
    result->window_ = SDL_CreateWindow("Swordfare", width, height, flags);
    if (!result->window_) {
        error = SDL_GetError();
        return {};
    }
    result->context_ = SDL_GL_CreateContext(result->window_);
    if (!result->context_ || !SDL_GL_MakeCurrent(result->window_, result->context_)) {
        error = SDL_GetError();
        return {};
    }

    if (!desktop && !SDL_EGL_GetCurrentDisplay()) {
        error = "SDL did not create an EGL-backed context";
        return {};
    }

    using GetString = const unsigned char* (*)(unsigned);
    auto get_string = reinterpret_cast<GetString>(result->GetProcAddress("glGetString"));
    const auto* version = get_string ? get_string(0x1f02) : nullptr; // GL_VERSION
    if (!version) {
        error = "Could not query the created GL context";
        return {};
    }
    result->version_ = reinterpret_cast<const char*>(version);
    if (desktop) {
        int major=0,minor=0;
        if (std::sscanf(result->version_.c_str(),"%d.%d",&major,&minor)!=2 ||
            !(major>2 || (major==2 && minor>=1)) || !result->GetProcAddress("glMatrixMode")) {
            error = "Expected desktop OpenGL 2.1+ fixed-function compatibility, obtained "+result->version_;
            return {};
        }
        if (major>3 || (major==3 && minor>=2)) {
            using GetInt = void (*)(unsigned,int*);
            auto get_int=reinterpret_cast<GetInt>(result->GetProcAddress("glGetIntegerv"));
            int profile=0;
            if (get_int) get_int(0x9126,&profile); // GL_CONTEXT_PROFILE_MASK
            if ((profile & 2)==0) {
                error="Driver did not supply a fixed-function compatibility profile";
                return {};
            }
        }
    } else if (result->version_.compare(0, 16, "OpenGL ES-CM 1.1") != 0) {
        error = "Expected native OpenGL ES-CM 1.1, obtained " + result->version_;
        return {};
    }
    const auto* renderer = get_string(0x1f01); // GL_RENDERER
    if (renderer) result->renderer_ = reinterpret_cast<const char*>(renderer);
    if (mode && *mode == DisplayMode::Fullscreen && !result->SetFullscreen(true, error))
        return {};
    using GetInteger = void (*)(unsigned, int*);
    using GetError = unsigned (*)();
    auto get_integer = reinterpret_cast<GetInteger>(result->GetProcAddress("glGetIntegerv"));
    auto get_error = reinterpret_cast<GetError>(result->GetProcAddress("glGetError"));
    int samples_actual = -1;
    if (get_integer) get_integer(0x80A9, &samples_actual); // GL_SAMPLES, default framebuffer
    if (!get_error || get_error() || samples_actual < 0) {
        error = "Could not query default framebuffer GL_SAMPLES";
        return {};
    }
    result->samples_ = samples_actual;
    return result;
}

bool Gles1Context::SetFullscreen(bool enabled, std::string& error) {
    error.clear();
    if (enabled && (SDL_GetWindowFlags(window_) & SDL_WINDOW_HIDDEN)) {
        error = "Fullscreen requires a visible window";
        return false;
    }
    if (!SDL_SetWindowFullscreenMode(window_, nullptr) ||
        !SDL_SetWindowFullscreen(window_, enabled) ||
        !SDL_SyncWindow(window_)) {
        error = SDL_GetError();
        return false;
    }
    if (IsFullscreen() != enabled) {
        error = "Display server did not apply the requested fullscreen state";
        return false;
    }
    return true;
}

bool Gles1Context::SetDisplayMode(DisplayMode mode, int width, int height,
                                  std::string& error) {
    error.clear();
    if (width <= 0 || height <= 0) {
        error = "Invalid GLES surface size";
        return false;
    }
    if (mode == DisplayMode::Fullscreen) return SetFullscreen(true, error);
    if (!FitWindowSize(mode, SDL_GetDisplayForWindow(window_), width, height, error))
        return false;
    if (IsFullscreen() && !SetFullscreen(false, error)) return false;
    if (!SDL_RestoreWindow(window_) || !SDL_SyncWindow(window_) ||
        !SDL_SetWindowSize(window_, width, height) || !SDL_SyncWindow(window_)) {
        error = SDL_GetError();
        return false;
    }
    // An SDL success acknowledges the request, not the compositor's exact size.
    // Always query DrawableSize for the game viewport.
    return true;
}

bool Gles1Context::IsFullscreen() const {
    return (SDL_GetWindowFlags(window_) & SDL_WINDOW_FULLSCREEN) != 0;
}

Gles1Context::~Gles1Context() {
    if (context_ && SDL_GL_GetCurrentContext()==context_) FreeCanvas(canvas_,color_,depth_);
    if (context_) SDL_GL_DestroyContext(context_);
    if (window_) SDL_DestroyWindow(window_);
    if (initialized_) SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

SDL_FunctionPointer Gles1Context::GetProcAddress(const char* name) const {
    if (!context_ || SDL_GL_GetCurrentContext() != context_ || !name ||
        std::strncmp(name, "gl", 2) != 0 || !name[2] || name[2] == 'X')
        return nullptr;
    const auto found = procs_.find(name);
    if (found != procs_.end()) return found->second;
    const auto proc = SDL_GL_GetProcAddress(name);
    if (proc) procs_.emplace(name, proc);
    return proc;
}

SDL_WindowID Gles1Context::WindowId() const {
    return SDL_GetWindowID(window_);
}

bool Gles1Context::DrawableSize(int& width, int& height) const {
    return SDL_GetWindowSizeInPixels(window_, &width, &height) && width > 0 && height > 0;
}

bool Gles1Context::ToDrawable(float& x, float& y) const {
    int logical_w = 0, logical_h = 0, pixel_w = 0, pixel_h = 0;
    if (!SDL_GetWindowSize(window_, &logical_w, &logical_h) ||
        logical_w <= 0 || logical_h <= 0 || !DrawableSize(pixel_w, pixel_h))
        return false;
    x = x * pixel_w / logical_w;
    y = y * pixel_h / logical_h;
    return true;
}

namespace {
constexpr unsigned framebuffer=0x8d40,renderbuffer=0x8d41,read_framebuffer=0x8ca8,draw_framebuffer=0x8ca9;
constexpr unsigned color_attachment=0x8ce0,depth_stencil_attachment=0x821a,rgba8=0x8058,depth24_stencil8=0x88f0;
constexpr unsigned framebuffer_complete=0x8cd5,scissor_test=0x0c11,color_bit=0x4000,linear=0x2601;

int crop(int extent,unsigned zoom) {
    return std::max(1,extent*100/static_cast<int>(zoom));
}
}

void Gles1Context::FreeCanvas(unsigned fb,unsigned color,unsigned depth) const {
    if (!fb) return;
    const auto delete_fb=reinterpret_cast<void(*)(int,const unsigned*)>(GetProcAddress("glDeleteFramebuffers"));
    const auto delete_rb=reinterpret_cast<void(*)(int,const unsigned*)>(GetProcAddress("glDeleteRenderbuffers"));
    if (delete_fb) delete_fb(1,&fb);
    if (delete_rb) { const unsigned buffers[]{color,depth}; delete_rb(2,buffers); }
}

bool Gles1Context::SetCanvas(unsigned scale,unsigned zoom,std::string& error) {
    error.clear();
    int w=0,h=0;
    if (!DrawableSize(w,h)) { error="No drawable for render scaling"; return false; }
    if (scale<50 || scale>100 || zoom<100 || zoom>150 || w>16384 || h>16384) {
        error="Invalid Legacy render scale or zoom"; return false;
    }
    if (scale==100 && zoom==100 && !canvas_) { scale_=scale; zoom_=zoom; return true; }
    const auto bind_fb=reinterpret_cast<void(*)(unsigned,unsigned)>(GetProcAddress("glBindFramebuffer"));
    if (scale==100 && zoom==100 && bind_fb) {
        bind_fb(framebuffer,0);FreeCanvas(canvas_,color_,depth_);
        canvas_=color_=depth_=0;scale_=scale;zoom_=zoom;return true;
    }
    if (!desktop_compatibility_ || samples_>0) {
        error="Legacy scaling and zoom require desktop OpenGL with MSAA off"; return false;
    }
    const int rw=std::max(1,w*static_cast<int>(scale)/100),rh=std::max(1,h*static_cast<int>(scale)/100);
    if (canvas_ && rw==render_w_ && rh==render_h_) {
        if (!bind_fb) return false;
        bind_fb(framebuffer,canvas_);scale_=scale;zoom_=zoom;return true;
    }
    const auto gen_fb=reinterpret_cast<void(*)(int,unsigned*)>(GetProcAddress("glGenFramebuffers"));
    const auto gen_rb=reinterpret_cast<void(*)(int,unsigned*)>(GetProcAddress("glGenRenderbuffers"));
    const auto bind_rb=reinterpret_cast<void(*)(unsigned,unsigned)>(GetProcAddress("glBindRenderbuffer"));
    const auto storage=reinterpret_cast<void(*)(unsigned,unsigned,int,int)>(GetProcAddress("glRenderbufferStorage"));
    const auto attach=reinterpret_cast<void(*)(unsigned,unsigned,unsigned,unsigned)>(GetProcAddress("glFramebufferRenderbuffer"));
    const auto status=reinterpret_cast<unsigned(*)(unsigned)>(GetProcAddress("glCheckFramebufferStatus"));
    if (!gen_fb || !bind_fb || !gen_rb || !bind_rb || !storage || !attach || !status ||
        !GetProcAddress("glBlitFramebuffer") || !GetProcAddress("glDeleteFramebuffers") ||
        !GetProcAddress("glDeleteRenderbuffers")) {
        error="Legacy framebuffer scaling unavailable";return false;
    }
    unsigned fb=0,buffers[2]{};
    gen_fb(1,&fb);gen_rb(2,buffers);
    if (!fb || !buffers[0] || !buffers[1]) {
        if (fb) FreeCanvas(fb,buffers[0],buffers[1]);
        else reinterpret_cast<void(*)(int,const unsigned*)>(GetProcAddress("glDeleteRenderbuffers"))(2,buffers);
        error="Legacy could not allocate a scaled framebuffer";return false;
    }
    bind_fb(framebuffer,fb);
    bind_rb(renderbuffer,buffers[0]);storage(renderbuffer,rgba8,rw,rh);
    attach(framebuffer,color_attachment,renderbuffer,buffers[0]);
    bind_rb(renderbuffer,buffers[1]);storage(renderbuffer,depth24_stencil8,rw,rh);
    attach(framebuffer,depth_stencil_attachment,renderbuffer,buffers[1]);
    bind_rb(renderbuffer,0);
    if (status(framebuffer)!=framebuffer_complete) {
        bind_fb(framebuffer,canvas_);
        FreeCanvas(fb,buffers[0],buffers[1]);
        error="Legacy could not create a scaled framebuffer";return false;
    }
    FreeCanvas(canvas_,color_,depth_);
    canvas_=fb;color_=buffers[0];depth_=buffers[1];render_w_=rw;render_h_=rh;scale_=scale;zoom_=zoom;
    return true;
}

bool Gles1Context::RenderSize(int& w,int& h) const {
    if (!canvas_) return DrawableSize(w,h);
    w=render_w_;h=render_h_;return true;
}

bool Gles1Context::ToRender(float& x,float& y) const {
    int w=0,h=0;
    if (!DrawableSize(w,h)) return false;
    if (canvas_) {
        const auto cw=crop(render_w_,zoom_),ch=crop(render_h_,zoom_);
        x=(render_w_-cw)/2+x*cw/w;
        y=render_h_-(render_h_-ch)/2-ch+y*ch/h;
    }
    return true;
}

bool Gles1Context::Swap(std::string& error) const {
    if (SDL_GL_GetCurrentContext() != context_) {
        error = "The Swordfare GLES1 context is not current";
        return false;
    }
    if (canvas_) {
        int w=0,h=0;
        if (!DrawableSize(w,h)) { error="No drawable for Legacy canvas";return false; }
        const auto bind=reinterpret_cast<void(*)(unsigned,unsigned)>(GetProcAddress("glBindFramebuffer"));
        const auto blit=reinterpret_cast<void(*)(int,int,int,int,int,int,int,int,unsigned,unsigned)>(GetProcAddress("glBlitFramebuffer"));
        const auto enabled=reinterpret_cast<unsigned char(*)(unsigned)>(GetProcAddress("glIsEnabled"));
        const auto disable=reinterpret_cast<void(*)(unsigned)>(GetProcAddress("glDisable"));
        const auto enable=reinterpret_cast<void(*)(unsigned)>(GetProcAddress("glEnable"));
        if (!bind || !blit || !enabled || !disable || !enable) { error="Legacy canvas blit unavailable"; return false; }
        const bool scissor=enabled(scissor_test)!=0;
        if (scissor) disable(scissor_test);
        bind(read_framebuffer,canvas_);bind(draw_framebuffer,0);
        const auto cw=crop(render_w_,zoom_),ch=crop(render_h_,zoom_);
        const int x=(render_w_-cw)/2,y=(render_h_-ch)/2;
        blit(x,y,x+cw,y+ch,0,0,w,h,color_bit,linear);
        bind(framebuffer,canvas_);
        if (scissor) enable(scissor_test);
    }
    if (!SDL_GL_SwapWindow(window_)) {
        error = SDL_GetError();
        return false;
    }
    error.clear();
    return true;
}
}

#pragma once
#include <SDL3/SDL.h>
#include <memory>
#include <string>
#include <map>

namespace swordfare {
class Gles1Context {
public:
    // A dedicated main-thread host context. This does not create guest EGL handles.
    static std::unique_ptr<Gles1Context> Create(int width, int height, bool visible,
                                               std::string& error);
    enum class DisplayMode { Auto, WindowedNative, WindowedPreset, Fullscreen };
    enum class FixedFunctionApi { NativeGles, DesktopCompatibility };
    // Hints are logical dimensions. Fullscreen is desktop/borderless, not exclusive.
    static std::unique_ptr<Gles1Context> Create(DisplayMode mode, int width, int height,
                                               bool visible, std::string& error, unsigned samples = 0,
                                               FixedFunctionApi preferred = FixedFunctionApi::NativeGles);
    // Actual default-framebuffer GL_SAMPLES at creation, including fallback.
    int Samples() const { return samples_; }
    bool DesktopCompatibility() const { return desktop_compatibility_; }
    bool SetFullscreen(bool enabled, std::string& error);
    bool IsFullscreen() const;
    bool SetDisplayMode(DisplayMode mode, int width, int height, std::string& error);
    ~Gles1Context();
    Gles1Context(const Gles1Context&) = delete;
    Gles1Context& operator=(const Gles1Context&) = delete;
    // Native host function only. Never return it to an emulated CPU.
    SDL_FunctionPointer GetProcAddress(const char* name) const;
    bool Swap(std::string& error) const;
    SDL_WindowID WindowId() const;
    bool DrawableSize(int& width, int& height) const;
    bool ToDrawable(float& x, float& y) const;
    bool SetCanvas(unsigned scale, unsigned zoom, std::string& error);
    bool RefreshCanvas(std::string& error) { return SetCanvas(scale_, zoom_, error); }
    bool RenderSize(int& width,int& height) const;
    bool ToRender(float& x,float& y) const;
    unsigned RenderScale() const { return scale_; }
    unsigned ViewZoom() const { return zoom_; }
    unsigned GuestDefaultFramebuffer() const { return canvas_; }
    const std::string& Version() const { return version_; }
    const std::string& Renderer() const { return renderer_; }
private:
    Gles1Context() = default;
    void FreeCanvas(unsigned framebuffer,unsigned color,unsigned depth) const;
    unsigned canvas_=0,color_=0,depth_=0,scale_=100,zoom_=100;
    int render_w_=0,render_h_=0;
    static std::unique_ptr<Gles1Context> CreateImpl(int width, int height, bool visible,
                                                   const DisplayMode* mode, std::string& error, unsigned samples, FixedFunctionApi);
    SDL_Window* window_ = nullptr;
    SDL_GLContext context_ = nullptr;
    int samples_ = 0;
    bool desktop_compatibility_ = false;
    bool initialized_ = false;
    mutable std::map<std::string, SDL_FunctionPointer, std::less<>> procs_;
    std::string version_, renderer_;
};
}

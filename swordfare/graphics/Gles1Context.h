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
    ~Gles1Context();
    Gles1Context(const Gles1Context&) = delete;
    Gles1Context& operator=(const Gles1Context&) = delete;
    // Native host function only. Never return it to an emulated CPU.
    SDL_FunctionPointer GetProcAddress(const char* name) const;
    bool Swap(std::string& error) const;
    SDL_WindowID WindowId() const;
    bool DrawableSize(int& width, int& height) const;
    bool ToDrawable(float& x, float& y) const;
    const std::string& Version() const { return version_; }
    const std::string& Renderer() const { return renderer_; }
private:
    Gles1Context() = default;
    SDL_Window* window_ = nullptr;
    SDL_GLContext context_ = nullptr;
    bool initialized_ = false;
    mutable std::map<std::string, SDL_FunctionPointer, std::less<>> procs_;
    std::string version_, renderer_;
};
}

#include "Gles1Context.h"
#include <cstring>

namespace swordfare {
std::unique_ptr<Gles1Context> Gles1Context::Create(int width, int height, bool visible,
                                                   std::string& error) {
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

    // SDL's defaults may select a desktop GL profile instead of native GLES.
    if (!SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES) ||
        !SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 1) ||
        !SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1) ||
        !SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 16) ||
        !SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8)) {
        error = SDL_GetError();
        return {};
    }

    SDL_WindowFlags flags = SDL_WINDOW_OPENGL;
    flags |= visible ? SDL_WINDOW_RESIZABLE : SDL_WINDOW_HIDDEN;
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

    if (!SDL_EGL_GetCurrentDisplay()) {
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
    if (result->version_.compare(0, 16, "OpenGL ES-CM 1.1") != 0) {
        error = "Expected native OpenGL ES-CM 1.1, obtained " + result->version_;
        return {};
    }
    const auto* renderer = get_string(0x1f01); // GL_RENDERER
    if (renderer) result->renderer_ = reinterpret_cast<const char*>(renderer);
    return result;
}

Gles1Context::~Gles1Context() {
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

bool Gles1Context::Swap(std::string& error) const {
    if (SDL_GL_GetCurrentContext() != context_) {
        error = "The Swordfare GLES1 context is not current";
        return false;
    }
    if (!SDL_GL_SwapWindow(window_)) {
        error = SDL_GetError();
        return false;
    }
    error.clear();
    return true;
}
}

#include "OpenALHost.h"
#include "ImportInventory.h"
#include <AL/alc.h>
#include <cstring>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace swordfare::audio {
namespace {
struct Device;
struct Context;
using Open = Device *(*)(const char *);
using Close = char (*)(Device *);
using Create = Context *(*)(Device *, const int *);
using Destroy = void (*)(Context *);
using Current = Context *(*)();
using Bind = char (*)(Context *);
using ContextAction = void (*)(Context *);

void* load_openal(std::string& error) {
#ifdef _WIN32
    auto library = ::LoadLibraryExW(L"OpenAL32.dll", nullptr,
        LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!library)
        error = "cannot load OpenAL32.dll (Win32 error " + std::to_string(::GetLastError()) + ")";
    return library;
#else
    auto library = ::dlopen("libopenal.so.1", RTLD_LOCAL | RTLD_NOW);
    if (!library) {
        const char* message = ::dlerror();
        error = message ? message : "cannot load libopenal.so.1";
    }
    return library;
#endif
}
void close_openal(void* library) noexcept {
#ifdef _WIN32
    ::FreeLibrary(static_cast<HMODULE>(library));
#else
    ::dlclose(library);
#endif
}
void* lookup(void* library, const char* name) noexcept {
#ifdef _WIN32
    return reinterpret_cast<void*>(::GetProcAddress(static_cast<HMODULE>(library), name));
#else
    return ::dlsym(library, name);
#endif
}
template<class Fn> Fn symbol(void *library, const char *name) noexcept {
    return reinterpret_cast<Fn>(lookup(library, name));
}
} // namespace

OpenALHost::~OpenALHost() { Stop(); }
bool OpenALHost::Ready() const noexcept { return context_ != nullptr; }

bool OpenALHost::OpenPlayback(std::string &error) {
    error.clear();
    if (device_) return true;
    library_ = load_openal(error);
    if (!library_) return false;
    const auto open = symbol<Open>(library_, "alcOpenDevice");
    if (!open || !symbol<Create>(library_, "alcCreateContext") ||
        !symbol<Current>(library_, "alcGetCurrentContext") ||
        !symbol<Bind>(library_, "alcMakeContextCurrent") ||
        !symbol<Close>(library_, "alcCloseDevice") ||
        !symbol<Destroy>(library_, "alcDestroyContext")) {
        Stop(); error = "missing OpenAL playback functions"; return false;
    }
    device_ = open(nullptr);
    if (!device_) { Stop(); error = "alcOpenDevice failed"; return false; }
    return true;
}

bool OpenALHost::CreatePlaybackContext(const int *attributes, std::string &error) {
    error.clear();
    if (!device_ || context_) { error = "invalid context creation order"; return false; }
    context_ = symbol<Create>(library_, "alcCreateContext")(static_cast<Device *>(device_), attributes);
    if (!context_) { error = "alcCreateContext failed"; return false; }
    return true;
}

bool OpenALHost::IsCurrent() const noexcept {
    return context_ && symbol<Current>(library_, "alcGetCurrentContext")() == context_;
}

bool OpenALHost::SetCurrent(bool enabled) noexcept {
    if (!context_) return !enabled;
    const auto current = symbol<Current>(library_, "alcGetCurrentContext")();
    if (current && current != context_) return !enabled;
    return symbol<Bind>(library_, "alcMakeContextCurrent")(
        enabled ? static_cast<Context *>(context_) : nullptr) != 0;
}

bool OpenALHost::SuspendPlaybackContext(bool suspended) noexcept {
    if (!context_) return false;
    const auto act = symbol<ContextAction>(library_, suspended ? "alcSuspendContext" : "alcProcessContext");
    if (!act) return false;
    act(static_cast<Context *>(context_));
    return true;
}

bool OpenALHost::SetDevicePaused(bool paused) noexcept {
    // Before opening and after closing a device there is no playback to change.
    if (!device_ || paused == device_paused_) return true;
    const auto has = symbol<decltype(&alcIsExtensionPresent)>(library_, "alcIsExtensionPresent");
    const auto proc = symbol<decltype(&alcGetProcAddress)>(library_, "alcGetProcAddress");
    const auto get_error = symbol<decltype(&alcGetError)>(library_, "alcGetError");
    auto *device = static_cast<ALCdevice *>(device_);
    if (!has || !proc || !get_error || !has(device, "ALC_SOFT_pause_device")) return false;
    using DeviceAction = void (ALC_APIENTRY *)(ALCdevice*);
    const auto pause = reinterpret_cast<DeviceAction>(proc(device, "alcDevicePauseSOFT"));
    const auto resume = reinterpret_cast<DeviceAction>(proc(device, "alcDeviceResumeSOFT"));
    // Do not pause unless there is also a supported way to resume.
    if (!pause || !resume) return false;
    (void)get_error(device); // Ignore earlier host errors on this exclusively owned device.
    if (paused) pause(device);
    else resume(device);
    if (get_error(device) != ALC_NO_ERROR) return false;
    device_paused_ = paused;
    return true;
}

bool OpenALHost::Start(std::string &error) {
    error.clear();
    if (Ready()) {
        if (IsCurrent()) return true;
        error = "Swordfare OpenAL context is no longer current";
        return false;
    }
    if (!OpenPlayback(error)) return false;
    if (!CreatePlaybackContext(nullptr, error)) { Stop(); return false; }
    if (!SetCurrent(true)) {
        Stop(); error = "refusing to replace an existing OpenAL context"; return false;
    }
    return true;
}

void OpenALHost::DestroyPlaybackContext() noexcept {
    if (!context_) return;
    if (IsCurrent()) SetCurrent(false);
    symbol<Destroy>(library_, "alcDestroyContext")(static_cast<Context *>(context_));
    context_ = nullptr;
}

void OpenALHost::Stop() noexcept {
    if (!library_) return;
    DestroyPlaybackContext();
    if (device_) {
        symbol<Close>(library_, "alcCloseDevice")(static_cast<Device *>(device_));
        device_ = nullptr;
        device_paused_ = false;
    }
    close_openal(library_);
    library_ = nullptr;
}

void *OpenALHost::Resolve(const char *name) const noexcept {
    if (!Ready() || !name) return nullptr;
    if (std::strcmp(name, "alIsBuffer") == 0 || std::strcmp(name, "alIsSource") == 0)
        return lookup(library_, name);
    for (const char *allowed : kCoreOpenALImports) {
        if (std::strcmp(name, allowed) == 0) return lookup(library_, name);
    }
    return nullptr;
}
} // namespace swordfare::audio

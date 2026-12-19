#pragma once
#include <string>

namespace swordfare::audio {

// Owns an isolated OpenAL Soft playback device and context. Start/Stop are
// called on the same audio owner thread; do not pass these host pointers to
// guest code. The guest adapter is responsible for handles and memory copies.
class OpenALHost {
public:
    OpenALHost() = default;
    ~OpenALHost();
    OpenALHost(const OpenALHost &) = delete;
    OpenALHost &operator=(const OpenALHost &) = delete;

    bool Start(std::string &error);
    bool OpenPlayback(std::string &error);
    bool CreatePlaybackContext(const int *attributes, std::string &error);
    bool SetCurrent(bool enabled) noexcept;
    bool IsCurrent() const noexcept;
    bool HasDevice() const noexcept { return device_ != nullptr; }
    void DestroyPlaybackContext() noexcept;
    bool SuspendPlaybackContext(bool suspended) noexcept;
    // The stock mobile callbacks act on the whole playback device, not on a context.
    bool SetDevicePaused(bool paused) noexcept;
    void Stop() noexcept;
    bool Ready() const noexcept;
    // Host-call targets only; not raw guest addresses.
    void *Resolve(const char *name) const noexcept;

private:
    void *library_ = nullptr;
    void *device_ = nullptr;
    void *context_ = nullptr;
    bool device_paused_ = false;
};
} // namespace swordfare::audio

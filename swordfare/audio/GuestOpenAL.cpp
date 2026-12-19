#include "GuestOpenAL.h"
#include "ImportInventory.h"
#include "../cpu/guest_machine.h"

#include <AL/al.h>
#include <AL/alc.h>
#include <array>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace swordfare::audio {
namespace {
using cpu::GuestMachine;
constexpr std::uint64_t kHandlePrefix = 0xa100000000000000ULL;
constexpr int kMaxNames = 4096;
constexpr int kMaxPcm = 64 * 1024 * 1024;
static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "bridge targets little-endian host");
static_assert(sizeof(ALuint) == 4 && sizeof(ALint) == 4 && sizeof(ALfloat) == 4);
static_assert(sizeof(ALCint) == sizeof(int));
static_assert(std::numeric_limits<float>::is_iec559);

float scalar(const GuestMachine &g, unsigned n) {
    const auto bits = g.read_float_bits(n);
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

bool known(const std::unordered_set<unsigned> &ids, ALuint id) {
    return ids.find(id) != ids.end();
}

template<typename T> T fn(const OpenALHost &host, const char *name) {
    return reinterpret_cast<T>(host.Resolve(name));
}

bool copy_attributes(const GuestMachine &g, std::uint64_t address,
                     std::vector<ALCint> &attrs) {
    if (!address) return true;
    for (unsigned n = 0; n < 17; ++n) {
        ALCint key;
        if (address > UINT64_MAX - sizeof(key) || !g.read(address, &key, sizeof(key)))
            return false;
        address += sizeof(key);
        attrs.push_back(key);
        if (!key) return true;
        ALCint value;
        if (n == 16 || address > UINT64_MAX - sizeof(value) ||
            !g.read(address, &value, sizeof(value))) return false;
        address += sizeof(value);
        attrs.push_back(value);
    }
    return false;
}
} // namespace

bool GuestOpenAL::Supports(std::string_view name) noexcept {
    for (const char *core : kCoreOpenALImports) if (name == core) return true;
    for (const char *mobile : kAndroidOnlyOpenALImports) if (name == mobile) return true;
    return false;
}

bool GuestOpenAL::Dispatch(std::string_view name, cpu::GuestMachine &g) {
    const auto arg = [&](unsigned n) { return g.read_register(n); };
    const auto i = [&](unsigned n) { return static_cast<ALint>(static_cast<std::uint32_t>(arg(n))); };
    const auto u = [&](unsigned n) { return static_cast<ALuint>(arg(n)); };
    const auto ret = [&](std::uint64_t value) { return g.write_register(0, value); };
    const auto handle = [&]() { return kHandlePrefix | generation_++; };

    // Android stock uses parameterless void device-global interruption hooks.
    if (name == "alcResume" || name == "alcSuspend")
        return host_.SetDevicePaused(name == "alcSuspend");
    if (name == "alcOpenDevice") {
        // The pinned binary opens the default device. Do not treat guest
        // arbitrary strings as native device selectors.
        if (arg(0) || device_) return ret(0);
        std::string error;
        if (!host_.OpenPlayback(error)) return ret(0);
        device_ = handle();
        return ret(device_);
    }
    if (name == "alcCloseDevice") {
        if (!device_ || arg(0) != device_ || context_) return ret(0);
        host_.Stop();
        device_ = 0;
        return ret(1);
    }
    if (name == "alcCreateContext") {
        if (!device_ || arg(0) != device_ || context_) return ret(0);
        std::vector<ALCint> attrs;
        if (!copy_attributes(g, arg(1), attrs)) return false;
        std::string error;
        if (!host_.CreatePlaybackContext(attrs.empty() ? nullptr : attrs.data(), error))
            return ret(0);
        context_ = handle();
        return ret(context_);
    }
    if (name == "alcMakeContextCurrent")
        return ret((arg(0) == 0 || arg(0) == context_) && host_.SetCurrent(arg(0) != 0));
    if (name == "alcGetCurrentContext") return ret(host_.IsCurrent() ? context_ : 0);
    if (name == "alcDestroyContext") {
        if (!context_ || arg(0) != context_) return false;
        host_.DestroyPlaybackContext();
        context_ = 0;
        buffers_.clear();
        sources_.clear();
        return true;
    }
    if (name == "alcProcessContext" || name == "alcSuspendContext")
        return context_ && arg(0) == context_ && host_.SuspendPlaybackContext(name == "alcSuspendContext");
    if (!host_.IsCurrent()) {
        // alGetError is commonly used to inspect a failed context setup.
        if (name == "alGetError") return ret(AL_INVALID_OPERATION);
        return false;
    }

#define SF_AUDIO_CALL(symbol, ...) do {                                  \
    const auto f = fn<decltype(&symbol)>(host_, #symbol);                   \
    if (!f) return false;                                                \
    f(__VA_ARGS__); return true;                                          \
} while (false)

    if (name == "alGetError") {
        const auto f = fn<decltype(&alGetError)>(host_, "alGetError");
        return f && ret(static_cast<std::uint32_t>(f()));
    }
    if (name == "alGenBuffers" || name == "alGenSources" ||
        name == "alDeleteBuffers" || name == "alDeleteSources") {
        const bool generate = name == "alGenBuffers" || name == "alGenSources";
        const bool buffer = name == "alGenBuffers" || name == "alDeleteBuffers";
        auto &tracked = buffer ? buffers_ : sources_;
        const ALsizei count = i(0);
        const auto address = arg(1);
        if (count < 0 || count > kMaxNames) return false;
        if (!count) return true;
        std::vector<ALuint> names(static_cast<unsigned>(count));
        const auto bytes = names.size() * sizeof(ALuint);
        if (generate) {
            const auto f = fn<decltype(&alGenBuffers)>(host_, buffer ? "alGenBuffers" : "alGenSources");
            if (!f || !address || !g.can_write(address, bytes)) return false;
            f(count, names.data());
            for (const auto id : names) if (id) tracked.insert(id);
            return g.write(address, names.data(), bytes);
        }
        const auto f = fn<decltype(&alDeleteBuffers)>(host_, buffer ? "alDeleteBuffers" : "alDeleteSources");
        if (!f || !address || !g.read(address, names.data(), bytes)) return false;
        for (const auto id : names) if (id && !known(tracked, id)) return false;
        f(count, names.data());
        // An attached buffer may fail deletion; check by identity rather than
        // reading (and accidentally consuming) the application's AL error.
        const auto is = fn<decltype(&alIsBuffer)>(host_, buffer ? "alIsBuffer" : "alIsSource");
        if (is) for (const auto id : names) if (!is(id)) tracked.erase(id);
        return true;
    }
    if (name == "alBufferData") {
        const ALsizei size = i(3);
        if (!known(buffers_, u(0)) || size < 0 || size > kMaxPcm || i(4) <= 0)
            return false;
        if (size && !arg(2)) return false;
        std::vector<std::uint8_t> bytes(static_cast<unsigned>(size));
        if (size && !g.read(arg(2), bytes.data(), bytes.size())) return false;
        SF_AUDIO_CALL(alBufferData, u(0), i(1), bytes.data(), size, i(4));
    }
    if (name == "alDistanceModel") SF_AUDIO_CALL(alDistanceModel, i(0));
    if (name == "alListenerf") SF_AUDIO_CALL(alListenerf, i(0), scalar(g, 0));
    if (name == "alListener3f") SF_AUDIO_CALL(alListener3f, i(0), scalar(g, 0), scalar(g, 1), scalar(g, 2));
    if (name == "alListenerfv") {
        std::array<ALfloat, 6> values{};
        const auto param = i(0);
        const unsigned count = param == AL_ORIENTATION ? 6 :
            (param == AL_POSITION || param == AL_VELOCITY) ? 3 : param == AL_GAIN ? 1 : 0;
        if (!count || !arg(1) || !g.read(arg(1), values.data(), count * sizeof(ALfloat)))
            return false;
        SF_AUDIO_CALL(alListenerfv, param, values.data());
    }

    if (!known(sources_, u(0))) return false;
    if (name == "alSource3f") SF_AUDIO_CALL(alSource3f, u(0), i(1), scalar(g, 0), scalar(g, 1), scalar(g, 2));
    if (name == "alSourcef") SF_AUDIO_CALL(alSourcef, u(0), i(1), scalar(g, 0));
    if (name == "alSourcei") {
        if (i(1) == AL_BUFFER && u(2) && !known(buffers_, u(2))) return false;
        SF_AUDIO_CALL(alSourcei, u(0), i(1), i(2));
    }
    if (name == "alSourcePause") SF_AUDIO_CALL(alSourcePause, u(0));
    if (name == "alSourcePlay") SF_AUDIO_CALL(alSourcePlay, u(0));
    if (name == "alSourceRewind") SF_AUDIO_CALL(alSourceRewind, u(0));
    if (name == "alSourceStop") SF_AUDIO_CALL(alSourceStop, u(0));
    if (name == "alGetSourcei") {
        ALint output = 0;
        const auto f = fn<decltype(&alGetSourcei)>(host_, "alGetSourcei");
        if (!f || !arg(2) || !g.can_write(arg(2), sizeof(output))) return false;
        f(u(0), i(1), &output);
        return g.write(arg(2), &output, sizeof(output));
    }
    if (name == "alGetSourcef") {
        ALfloat output = 0;
        const auto f = fn<decltype(&alGetSourcef)>(host_, "alGetSourcef");
        if (!f || !arg(2) || !g.can_write(arg(2), sizeof(output))) return false;
        f(u(0), i(1), &output);
        return g.write(arg(2), &output, sizeof(output));
    }
#undef SF_AUDIO_CALL
    return false;
}
} // namespace swordfare::audio

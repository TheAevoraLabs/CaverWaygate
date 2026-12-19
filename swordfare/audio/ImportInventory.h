#pragma once

namespace swordfare::audio {
// From the pinned stock Android ARM64 1.4.13 engine, Build 49.
inline constexpr const char *kCoreOpenALImports[] = {
    "alBufferData", "alDeleteBuffers", "alDeleteSources", "alDistanceModel",
    "alGenBuffers", "alGenSources", "alGetError", "alGetSourcef", "alGetSourcei",
    "alListener3f", "alListenerf", "alListenerfv",
    "alSource3f", "alSourcePause", "alSourcePlay", "alSourceRewind",
    "alSourceStop", "alSourcef", "alSourcei",
    "alcCloseDevice", "alcCreateContext", "alcDestroyContext",
    "alcGetCurrentContext", "alcMakeContextCurrent", "alcOpenDevice",
    "alcProcessContext", "alcSuspendContext",
};

inline constexpr const char *kAndroidOnlyOpenALImports[] = {
    "alcResume", "alcSuspend",
};
} // namespace swordfare::audio

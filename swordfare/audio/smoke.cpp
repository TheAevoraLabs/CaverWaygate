#include "OpenALHost.h"
#include "ImportInventory.h"
#include <cstdio>
#include <AL/al.h>

int main() {
    swordfare::audio::OpenALHost host, duplicate;
    std::string error;
    if (!host.Start(error)) { std::fprintf(stderr, "%s\n", error.c_str()); return 1; }
    if (!host.Start(error) || duplicate.Start(error) || !host.Ready()) return 2;
    for (const char *name : swordfare::audio::kCoreOpenALImports) {
        if (!host.Resolve(name)) { std::fprintf(stderr, "missing %s\n", name); return 7; }
    }
    for (const char *name : swordfare::audio::kAndroidOnlyOpenALImports) {
        if (host.Resolve(name)) return 8;
    }
    const auto gen = reinterpret_cast<decltype(&alGenBuffers)>(host.Resolve("alGenBuffers"));
    const auto drop = reinterpret_cast<decltype(&alDeleteBuffers)>(host.Resolve("alDeleteBuffers"));
    const auto upload = reinterpret_cast<decltype(&alBufferData)>(host.Resolve("alBufferData"));
    const auto gen_source = reinterpret_cast<decltype(&alGenSources)>(host.Resolve("alGenSources"));
    const auto drop_source = reinterpret_cast<decltype(&alDeleteSources)>(host.Resolve("alDeleteSources"));
    const auto source_set = reinterpret_cast<decltype(&alSourcei)>(host.Resolve("alSourcei"));
    const auto source_get = reinterpret_cast<decltype(&alGetSourcei)>(host.Resolve("alGetSourcei"));
    const auto al_error = reinterpret_cast<decltype(&alGetError)>(host.Resolve("alGetError"));
    if (!gen || !drop || !upload || !gen_source || !drop_source || !source_set || !source_get || !al_error || host.Resolve("malloc")) return 3;
    const ALshort samples[64]{};
    ALuint buffer = 0, source = 0;
    ALint attached = 0;
    gen(1, &buffer);
    upload(buffer, AL_FORMAT_MONO16, samples, sizeof(samples), 22050);
    gen_source(1, &source);
    source_set(source, AL_BUFFER, static_cast<ALint>(buffer));
    source_get(source, AL_BUFFER, &attached);
    if (!buffer || !source || attached != static_cast<ALint>(buffer) || al_error() != AL_NO_ERROR) return 4;
    drop_source(1, &source);
    drop(1, &buffer);
    if (al_error() != AL_NO_ERROR) return 5;
    host.Stop();
    host.Stop();
    if (host.Ready() || host.Resolve("alGenBuffers") || !duplicate.Start(error)) return 6;
    duplicate.Stop();
    std::puts("Swordfare OpenAL null playback context/PCM ownership: passed");
}

#include "GuestOpenAL.h"
#include "ImportInventory.h"
#include "../cpu/guest_machine.h"

#include <AL/al.h>
#include <AL/alc.h>
#include <chrono>
#include <thread>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string_view>

using swordfare::audio::GuestOpenAL;
using swordfare::cpu::CallStatus;
using swordfare::cpu::GuestMachine;

namespace {
void check(bool test, const char *message) {
    if (!test) throw std::runtime_error(message);
}
}

int main() try {
    GuestOpenAL audio;
    GuestMachine g;
    constexpr std::uint64_t code=0x10000, data=0x20000, stack=0x30000;
    // fmov s0,w2; br x7. Calling at +4 exercises integer-only calls.
    constexpr std::uint8_t instructions[]{0x40,0x00,0x27,0x1e,0xe0,0x00,0x1f,0xd6};
    check(g.map_region(code, sizeof(instructions), {true,false,true},
                       instructions, sizeof(instructions)), "map guest code");
    check(g.map_region(data, 4096, {true,true,false}), "map guest audio data");
    check(g.map_region(stack, 4096, {true,true,false}), "map stack");
    check(g.configure_thread(stack+4096), "configure thread");
    std::map<std::string_view,std::uint64_t> gates;
    const auto bind = [&](const char *name) {
        const auto gate=GuestMachine::import_begin+gates.size()*4;
        check(GuestOpenAL::Supports(name) &&
              g.bind_import(gate,[&,name](GuestMachine &cpu){ return audio.Dispatch(name,cpu); }),
              "bind audio gate");
        gates.emplace(name,gate);
    };
    for (const auto *name : swordfare::audio::kCoreOpenALImports) bind(name);
    for (const auto *name : swordfare::audio::kAndroidOnlyOpenALImports) bind(name);
    const auto call=[&](std::string_view n, std::array<std::uint64_t,8> parameters={},
                        bool fp=false) {
        parameters[7]=gates.at(n);
        return g.call(code+(fp?0:4),parameters);
    };
    const auto require=[&](std::string_view n, std::array<std::uint64_t,8> parameters={},
                           bool fp=false) {
        const auto result=call(n,parameters,fp);
        check(result.status==CallStatus::returned,n.data());
        return result.value;
    };
    check(require("alcGetCurrentContext")==0,"initial context");
    require("alcResume"); // stock app becomes active before any audio is needed
    const auto device=require("alcOpenDevice");
    check(device!=0,"open playback device");
    check(call("alcCreateContext",{device,data+4094}).status==CallStatus::import_failed,
          "reject invalid attribute pointer");
    const int attrs[]{ALC_FREQUENCY, 22050, 0};
    check(g.write(data+32,attrs,sizeof(attrs)), "guest context attributes");
    const auto ctx=require("alcCreateContext",{device,data+32});
    check(ctx && ctx!=device, "distinct device/context tokens");
    check(require("alcMakeContextCurrent",{device})==0,"reject aliased context token");
    check(require("alcMakeContextCurrent",{ctx})==1,"activate context");
    check(require("alcGetCurrentContext")==ctx,"current guest context passthrough");

    check(call("alGenBuffers",{1,data+4094}).status==CallStatus::import_failed,
          "reject straddling generation output span");
    require("alGenBuffers",{1,data});
    require("alGenSources",{1,data+4});
    ALuint buffer=0,source=0;
    check(g.read(data,&buffer,sizeof(buffer)) && g.read(data+4,&source,sizeof(source)) &&
          buffer && source,"read guest-created names");
    std::array<ALshort,64> pcm{};
    check(g.write(data+128,pcm.data(),sizeof(pcm)), "seed guest PCM");
    require("alBufferData",{buffer,AL_FORMAT_MONO16,data+128,sizeof(pcm),22050});
    check(call("alBufferData",{buffer,AL_FORMAT_MONO16,data+4090,32,22050}).status==
          CallStatus::import_failed,"reject invalid PCM pointer");
    require("alSourcei",{source,AL_BUFFER,buffer});
    require("alGetSourcei",{source,AL_BUFFER,data+8});
    ALint attachment=0;
    check(g.read(data+8,&attachment,sizeof(attachment)) &&
          attachment==static_cast<ALint>(buffer),"validate buffer attachment");

    const float sample_gain=0.625f;
    std::uint32_t fp_bits=0;
    std::memcpy(&fp_bits,&sample_gain,sizeof(fp_bits));
    require("alSourcef",{source,AL_GAIN,fp_bits},true);
    require("alGetSourcef",{source,AL_GAIN,data+12});
    float gain=0;
    check(g.read(data+12,&gain,sizeof(gain)) && gain==sample_gain,"guest FP register round trip");
    check(call("alGetSourcef",{source,AL_GAIN,code}).status==CallStatus::import_failed,
          "reject nonwritable getter output");

    require("alcResume"); // already active
    require("alcSuspend");
    require("alcSuspend"); // already suspended
    require("alSourcePlay",{source});
    const auto source_state = [&]() {
        require("alGetSourcei",{source,AL_SOURCE_STATE,data+16});
        ALint state = 0;
        check(g.read(data+16,&state,sizeof(state)), "get source state");
        return state;
    };
    std::this_thread::sleep_for(std::chrono::milliseconds(75));
    check(source_state()==AL_PLAYING,"device suspension prevents mixer consuming the short source");
    require("alcResume");
    require("alcResume");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (source_state()==AL_PLAYING && std::chrono::steady_clock::now()<deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    check(source_state()==AL_STOPPED,"device resume consumes the short source");
    require("alSourcePlay",{source});
    require("alSourcePause",{source});
    require("alSourceRewind",{source});
    require("alSourceStop",{source});
    require("alcSuspendContext",{ctx});
    require("alcProcessContext",{ctx});
    require("alDeleteSources",{1,data+4});
    check(call("alSourcePlay",{source}).status==CallStatus::import_failed,"deleted source rejected");
    require("alDeleteBuffers",{1,data});
    check(require("alGetError")==AL_NO_ERROR,"real AL playback operations succeeded");
    check(require("alcCloseDevice",{device})==0,"cannot close while context exists");
    require("alcDestroyContext",{ctx});
    check(require("alcGetCurrentContext")==0 && require("alcCloseDevice",{device})==1,
          "destroy context then close device");
    std::puts("Swordfare A64 guest audio: context/PCM/playback, FP, pointers and handle lifetime passed");
    return 0;
} catch (const std::exception &error) {
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}

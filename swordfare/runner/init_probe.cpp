// SPDX-License-Identifier: GPL-3.0-only
#include "../abi/backend.hpp"
#include "../android/runtime.h"
#include "../audio/GuestOpenAL.h"
#include "../audio/MusicPlayer.h"
#include "../graphics/Gles1Context.h"
#include "../graphics/GuestGles1.h"
#include "../platform/guest_files.h"
#include "../platform/guest_format.h"
#include "../cpu/guest_machine.h"
#include "../loader/plan.h"
#include "../platform/bionic.h"
#include "../platform/guest_locale.h"
#include "../platform/guest_math.h"
#include "../platform/guest_numeric.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <cstring>
#include <chrono>
#include <ctime>
#include <unistd.h>
#include <iostream>
#include <map>
#include <random>
#include <fstream>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using swordfare::cpu::GuestMachine;
using swordfare::cpu::CallStatus;
using swordfare::loader::Import;
using Word = std::uint64_t;

constexpr Word heap_base = 0x20000000;
constexpr std::size_t heap_size = 32u << 20;
constexpr Word stack_base = 0x28000000;
constexpr std::size_t stack_size = 2u << 20;
constexpr Word tls_base = 0x29000000;
constexpr Word jni_base = 0x29400000;
constexpr Word jni_heap = 0x29500000;
constexpr Word jni_gates = GuestMachine::import_begin + 0x4000;
constexpr Word vm_gates = GuestMachine::import_begin + 0x5000;
constexpr Word io_base = 0x29001000;
// Bionic's NDK bits/struct_file.h: LP64 legacy FILE is 152 bytes.
// These are guest stream identities, dispatched by the host, not host FILE*.
constexpr Word file_slots = io_base + 32;
constexpr std::size_t file_stride = 152;

struct Cleanup { Word fn, arg, dso; };

bool store_word(GuestMachine& guest, Word address, Word value) {
    std::array<unsigned char, 8> bytes{};
    for (unsigned i = 0; i < bytes.size(); ++i)
        bytes[i] = static_cast<unsigned char>(value >> (i * 8));
    return guest.write(address, bytes.data(), bytes.size());
}

bool get_string(GuestMachine& guest, Word address, std::string& value, size_t limit) {
    if (!address || limit > UINT64_MAX - address)
        return false;
    for (std::size_t i = 0; i < limit; ++i) {
        char c;
        if (!guest.read(address + i, &c, 1))
            return false;
        if (!c) return true;
        value.push_back(c);
    }
    return false;
}

class Probe {
public:
    Probe() : libc(guest, heap_base, heap_size) {}

    bool initialize_memory() {
        if (!guest.map_region(heap_base, heap_size, {true, true, false}) ||
            !guest.map_region(stack_base, stack_size, {true, true, false}) ||
            !guest.map_region(tls_base, 4096, {true, true, false}) ||
            !guest.map_region(io_base, 4096, {true, true, false}) ||
            !guest.configure_thread(stack_base + stack_size, tls_base))
            return false;
        // Bionic's AArch64 stack-guard slot is TPIDR_EL0[5]. The runner
        // supplies its own per-process guard rather than modifying guest code.
        std::random_device random;
        const Word guard = ((static_cast<Word>(random()) << 32) | random()) & ~Word{0xff};
        if (!store_word(guest, tls_base + 40, guard))
            return false;
        formatter = std::make_unique<swordfare::platform::GuestFormat>(guest,heap_base,
            [](Word stream, std::string_view bytes) {
                if (stream != 0 && stream != file_slots + file_stride &&
                    stream != file_slots + 2 * file_stride) return false;
                std::FILE* out = stream == file_slots + 2 * file_stride ? stderr : stdout;
                return std::fwrite(bytes.data(),1,bytes.size(),out) == bytes.size();
            });
        if (::initstate_r(1,rng_state.data(),rng_state.size(),&rng) != 0) return false;
        locale = std::make_unique<swordfare::platform::GuestLocale>(guest,heap_base);
        for (Word i = 0; i < 3; ++i)
            if (!store_word(guest, io_base + 8 * i, file_slots + i * file_stride))
                return false;
        return true;
    }

    bool prepare_android(const std::filesystem::path& assets, const std::filesystem::path& state, bool visible) {
        constexpr Word env = jni_base, jni_table = jni_base + 0x20;
        constexpr Word vm = jni_base + 8, vm_table = jni_base + 0x800;
        constexpr std::size_t heap_len = 2u << 20;
        if (!guest.map_region(jni_base, 4096, {true,true,false}) ||
            !guest.map_region(jni_heap, heap_len, {true,true,false}) ||
            !store_word(guest, env, jni_table) || !store_word(guest, vm, vm_table))
            return false;
        swordfare::android::AssetOverlays overlays;
        if (const auto root=std::getenv("SWORDF_DEV_GLOBAL_ASSETS"))
            overlays.global_root=std::filesystem::canonical(root);
        if (const auto root=std::getenv("SWORDF_DEV_SELECTED_ASSETS"))
            overlays.selected_mod_root=std::filesystem::canonical(root);
        android = std::make_unique<swordfare::android::Runtime>(
            swordfare::android::GuestMemory{
                [this](auto a, auto p, auto n) { return guest.read(a,p,n); },
                [this](auto a, auto p, auto n) { return guest.write(a,p,n); },
            }, swordfare::android::Layout{env, vm, jni_heap, heap_len}, assets, overlays);
        files = std::make_unique<swordfare::platform::GuestFiles>(guest, heap_base, state, assets);
        for (const auto& root : {overlays.global_root,overlays.selected_mod_root})
            if (!root.empty() && !files->allow_asset_overlay(root))
                throw std::runtime_error("Invalid Kiwi asset overlay root");
        android->set_asset_fd_opener([this](const auto& path) { return files->open_asset_fd(path); });
        std::string graphics_error;
        context = swordfare::Gles1Context::Create(960,540,visible,graphics_error);
        if (!context) throw std::runtime_error("SDL3/GLES context: " + graphics_error);
        graphics = std::make_unique<swordfare::graphics::GuestGles1>(*context, 0x29800000);
        if (!graphics->Initialize(guest)) return false;
        auto bind_table = [&](Word table, Word gate, unsigned start, unsigned end, bool machine) {
            for (unsigned i = start; i < end; ++i) {
                const Word pc = gate + 4 * i;
                if (!store_word(guest, table + 8 * i, pc) ||
                    !guest.bind_import(pc, [this, machine, i](GuestMachine& cpu) {
                        swordfare::android::Arguments args{};
                        for (std::size_t lane = 0; lane < args.size(); ++lane)
                            args[lane] = cpu.read_register(lane);
                        const auto result = machine ? android->vm(i, args) : android->jni(i, args);
                        if (!result) {
                            failure = (machine ? "JavaVM[" : "JNIEnv[") +
                                      std::to_string(i) + "]: " + android->diagnostic();
                            return false;
                        }
                        return cpu.write_register(0, *result);
                    }))
                    return false;
            }
            return true;
        };
        native_class = android->register_class("com/touchfoo/swordigo/Native");
        if (!native_class || !android->register_method(native_class,
                "isGoogleGameServicesAvailable", "()Z", true,
                [](auto, const auto&) -> swordfare::android::Result { return 0; }))
            return false; // The desktop profile has no Google Play Services.
        if (!android->register_method(native_class, "loadSnapshot", "(Ljava/lang/String;D)V", true,
                [this](auto, const auto& args) -> swordfare::android::Result {
                    if (args.size() != 2 || !android->string_value(args[0])) return std::nullopt;
                    // No authenticated cloud provider on the desktop runner.
                    // No snapshot is reported as downloaded; local saves are separate.
                    if (!offline_snapshot_reported) {
                        std::cerr << "Google Play cloud snapshots unavailable in offline profile\n";
                        offline_snapshot_reported = true;
                    }
                    return 0;
                }))
            return false;
        // GameServices.reportAchievementProgress only submits while connected.
        // The original gameplay bookkeeping remains in the engine/saves.
        if (!android->register_method(native_class, "reportAchievementProgress",
                "(Ljava/lang/String;IZ)V", true,
                [this](auto, const auto& args) -> swordfare::android::Result {
                    if (args.size()!=3 || !android->string_value(args[0])) return std::nullopt;
                    if (!offline_achievement_reported) {
                        std::cerr << "Google Play achievements not submitted from offline profile\n";
                        offline_achievement_reported=true;
                    }
                    return 0;
                })) return false;
        preference_file = state / "desktop-platform.txt";
        {
            std::ifstream in(preference_file);
            if (!(in >> entered_age >> privacy_consent >> explicit_consent) || entered_age > 130) {
                entered_age = 0;
                privacy_consent = explicit_consent = false;
            }
        }
        using Outcome = swordfare::android::Result;
        if (!android->register_method(native_class,"isAgeKnown","()Z",true,
                [this](auto,const auto&) -> Outcome { return entered_age != 0; }) ||
            !android->register_method(native_class,"knownAge","()I",true,
                [this](auto,const auto&) -> Outcome { return entered_age; }) ||
            !android->register_method(native_class,"isAgeOfConsent","()Z",true,
                [this](auto,const auto&) -> Outcome { return entered_age >= 16; }) ||
            !android->register_method(native_class,"enteredAge","(I)V",true,
                [this](auto,const auto& args) -> Outcome {
                    if (args.size() != 1 || args[0] > 130) return std::nullopt;
                    entered_age = static_cast<unsigned>(args[0]);
                    return save_preferences() ? Outcome{0} : std::nullopt;
                }) ||
            !android->register_method(native_class,"hasPrivacyConsent","()Z",true,
                [this](auto,const auto&) -> Outcome { return privacy_consent; }) ||
            !android->register_method(native_class,"isExplicitPrivacyConsent","()Z",true,
                [this](auto,const auto&) -> Outcome { return explicit_consent; }) ||
            !android->register_method(native_class,"receivedPrivacyConsent","(Z)V",true,
                [this](auto,const auto& args) -> Outcome {
                    if (args.size() != 1) return std::nullopt;
                    privacy_consent = true;
                    explicit_consent = explicit_consent || args[0] != 0;
                    return save_preferences() ? Outcome{0} : std::nullopt;
                }) ||
            !android->register_method(native_class,"withdrawPrivacyConsent","()V",true,
                [this](auto,const auto&) -> Outcome {
                    privacy_consent = false; explicit_consent = true;
                    return save_preferences() ? Outcome{0} : std::nullopt;
                }) ||
            !android->register_method(native_class,"getPlatformConsentState","()I",true,
                [](auto,const auto&) -> Outcome { return 1; }) || // No platform ad SDK on desktop.
            !android->register_method(native_class,"startAdsAndAnalytics","()V",true,
                [](auto,const auto&) -> Outcome { return 0; })) // Desktop runner performs no tracking.
            return false;
        music = std::make_unique<swordfare::audio::MusicPlayer>(assets / "music");
        const Word mc = android->register_class("com/touchfoo/swordigo/MusicPlayer");
        music_object = android->register_object(mc);
        auto method = [&](const char* name, const char* descriptor, auto handler) {
            return android->register_method(mc,name,descriptor,false,
                [this,handler](auto, const auto& args) -> swordfare::android::Result {
                    if (handler(args)) return 0;
                    failure = "MusicPlayer: " + music->LastError();
                    return std::nullopt;
                });
        };
        if (!music_object ||
            !android->register_method(mc,"loadFile","(Ljava/lang/String;)Z",false,
                [this](auto, const auto& args) -> swordfare::android::Result {
                    if (args.size() != 1) return std::nullopt;
                    const auto name = android->string_value(args[0]);
                    if (!name) return std::nullopt;
                    return music->LoadFile(*name) ? 1 : 0;
                }) ||
            !method("play","()V",[this](const auto&) { return music->Play(); }) ||
            !method("pause","()V",[this](const auto&) { return music->Pause(); }) ||
            !method("stop","()V",[this](const auto&) { return music->Stop(); }) ||
            !method("setLooping","(Z)V",[this](const auto& a) {
                return a.size() == 1 && music->SetLooping(a[0] != 0);
            }) ||
            !method("setVolume","(F)V",[this](const auto& a) {
                if (a.size() != 1) return false;
                const auto bits = static_cast<std::uint32_t>(a[0]);
                float volume;
                std::memcpy(&volume,&bits,4);
                return music->SetVolume(volume);
            }))
            return false;
        return bind_table(jni_table, jni_gates, 4, 233, false) &&
               bind_table(vm_table, vm_gates, 3, 8, true);
    }

    // The producer accepts only the fingerprinted build-49 ELF. These offsets
    // are that exact build's dynamic JNI exports, independently checked in IDA.
    bool try_android_start(Word base) {
        // Guest cwd is its confined state root. Relative paths let the
        // original recursive mkdir walk without probing host parent directories.
        const Word files = android->make_string("files");
        const Word cache = android->make_string("cache");
        const auto env = jni_base;
        if (!files || !cache) return false;
        return call("Native.setFilesDir", 0, base + 0x507ad0, {env,native_class,files}) &&
               call("Native.setCacheDir", 0, base + 0x507bf4, {env,native_class,cache}) &&
               call("Native.setAssetManager", 0, base + 0x507d18,
                    {env,native_class,android->asset_manager()}) &&
               call("Native.handleApplicationLaunch", 0, base + 0x508604, {env,native_class}) &&
               call("MusicPlayer.initMusicPlayer", 0, base + 0x50b580, {env,music_object}) &&
               call("Native.setupNativeInterface", 0, base + 0x507a7c, {env,native_class}) &&
               call("Native.setupApplication", 0, base + 0x507df4, {env,native_class});
    }

    bool save_preferences() {
        const auto pending = preference_file.string() + ".tmp";
        {
            std::ofstream out(pending,std::ios::trunc);
            if (!(out << entered_age << ' ' << privacy_consent << ' ' << explicit_consent << '\n'))
                return false;
            out.close();
            if (!out) return false;
        }
        std::error_code error;
        std::filesystem::rename(pending,preference_file,error);
        return !error;
    }

    bool begin_view(Word base) {
        constexpr Word env = jni_base;
        return resize(base) &&
            // An offline desktop has zero restored entitlements. Publish the
            // original lifecycle completion without reporting any purchases
            // or changing the game's entitlement decisions.
            call("Native.startedRestoringPurchases",0,base+0x509ca8,{env,native_class}) &&
            call("Native.finishedRestoringPurchases",0,base+0x509cbc,{env,native_class}) &&
            call("Native.applicationDidBecomeActive", 0, base + 0x508c54, {env,native_class});
    }

    bool view_and_frame(Word base, bool interactive, std::size_t frames) {
        constexpr Word env = jni_base;
        if (!begin_view(base)) return false;
        if (interactive && !input_and_draw_loop(base)) return false;
        if (!interactive) {
            if (const auto wanted = std::getenv("SWORDF_SMOKE_FRAMES")) {
                char* end = nullptr;
                const auto value = std::strtoul(wanted,&end,10);
                if (*wanted == '\0' || *end != '\0' || value < 1 || value > 6000) return false;
                frames = value;
            }
            struct TouchStep { std::size_t frame; Word phase; float x, y; };
            std::vector<TouchStep> touches;
            if (const auto source = std::getenv("SWORDF_SMOKE_TOUCHES")) {
                std::ifstream in(source);
                TouchStep event;
                bool pressed = false;
                while (in >> event.frame >> event.phase >> event.x >> event.y) {
                    if (touches.size() >= 128 || event.frame >= frames || !std::isfinite(event.x) ||
                        !std::isfinite(event.y) || event.x < 0 || event.x > 960 || event.y < 0 || event.y > 540 ||
                        (event.phase != 1 && event.phase != 2 && event.phase != 4) ||
                        (event.phase == 1) == pressed ||
                        (!touches.empty() && event.frame <= touches.back().frame))
                        return false;
                    if (event.phase != 4) pressed = event.phase == 1;
                    touches.push_back(event);
                }
                if (!in.eof() || pressed || touches.empty()) return false;
            }
            std::size_t next = 0;
            float last_x = 0, last_y = 0;
            for (std::size_t frame = 0; frame < frames; ++frame) {
                if (next < touches.size() && touches[next].frame == frame) {
                    const auto tap = touches[next++];
                    if (!send_touch(base,tap.phase,tap.x,tap.y,
                                    tap.phase==1 ? tap.x : last_x,tap.phase==1 ? tap.y : last_y))
                        return false;
                    last_x = tap.x; last_y = tap.y;
                }
                if (!can_draw_frame(base)) return false;
                if (frame + 1 < frames) {
                    std::string error;
                    if (!context->Swap(error)) { std::cerr << "display swap: " << error << '\n'; return false; }
                    SDL_Delay(8);
                }
            }
            std::cout << "stock_frames_returned=" << frames << '\n';
        }
        // Read the host framebuffer before swap: reaching draw() alone
        // does not establish that the guest produced anything visible.
        using ReadPixels = void (*)(int,int,int,int,unsigned,unsigned,void*);
        auto read = reinterpret_cast<ReadPixels>(context->GetProcAddress("glReadPixels"));
        if (!read) return false;
        std::array<std::uint32_t,64 * 64> pixels{};
        read(448,238,64,64,0x1908,0x1401,pixels.data());
        std::size_t different = 0;
        for (const auto pixel : pixels) different += pixel != pixels.front();
        std::cout << "frame_center_nonuniform_pixels=" << different << " of " << pixels.size() << '\n';
        if (const auto capture = std::getenv("SWORDF_SMOKE_FRAME")) {
            int width = 0, height = 0;
            if (!context->DrawableSize(width,height) || width > 4096 || height > 4096)
                return false;
            std::vector<std::uint32_t> frame(static_cast<std::size_t>(width)*height);
            read(0,0,width,height,0x1908,0x1401,frame.data());
            for (int y=0; y<height/2; ++y)
                std::swap_ranges(frame.begin()+y*width,frame.begin()+(y+1)*width,
                                 frame.begin()+(height-y-1)*width);
            std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> surface(
                SDL_CreateSurfaceFrom(width,height,SDL_PIXELFORMAT_RGBA32,frame.data(),width*4),
                SDL_DestroySurface);
            if (!surface || !SDL_SaveBMP(surface.get(),capture)) {
                std::cerr << "frame capture: " << SDL_GetError() << '\n';
                return false;
            }
        }
        std::string error;
        if (!context->Swap(error)) { std::cerr << "display swap: " << error << '\n'; return false; }
        if (!call("Native.handleApplicationQuit", 0, base + 0x508614, {env,native_class}))
            return false;
        return true;
    }

    std::optional<Word> resolve(const Import& entry) {
        if (entry.type == 1) { // STT_OBJECT
            if (entry.name == "stdin") return io_base;
            if (entry.name == "stdout") return io_base + 8;
            if (entry.name == "stderr") return io_base + 16;
            if (entry.name == "__sF") return file_slots;
            return std::nullopt;
        }
        if (entry.type != 2) return std::nullopt; // STT_FUNC
        const auto it = bound.find(entry.name);
        if (it != bound.end()) return it->second;
        const Word gate = GuestMachine::import_begin + 4 * bound.size();
        if (gate >= GuestMachine::import_end) return std::nullopt;
        const auto& name = entry.name;
        if (!libc.bind(name, gate) && !guest.bind_import(gate, [this, name](GuestMachine& m) {
            return dispatch(name, m);
        })) return std::nullopt;
        bound.emplace(name, gate);
        return gate;
    }

    bool dispatch(const std::string& name, GuestMachine& m) {
        if (trace.size() == 20) trace.erase(trace.begin());
        trace.push_back({name, m.read_register(30)});
        if (swordfare::platform::GuestLocale::has_import(name)) {
            if (locale->dispatch(name)) return true;
            failure = "guest locale call failed: " + name;
            return false;
        }
        if (files) {
            if (const auto handler = files->dispatch(name)) return (*handler)(m);
        }
        if (graphics && swordfare::graphics::GuestGles1::Supports(name)) {
            if (graphics->Dispatch(name,m)) return true;
            failure = "guest GLES call rejected: " + name;
            return false;
        }
        if (graphics && name == "eglGetProcAddress") {
            std::string symbol;
            if (!get_string(m,m.read_register(0),symbol,256)) return false;
            const auto it = bound.find(symbol);
            return m.write_register(0, it != bound.end() &&
                swordfare::graphics::GuestGles1::Supports(symbol) ? it->second : 0);
        }
        if (swordfare::audio::GuestOpenAL::Supports(name)) {
            if (audio.Dispatch(name,m)) return true;
            failure = "guest OpenAL call rejected: " + name;
            return false;
        }
        if (swordfare::platform::has_guest_numeric_import(name))
            return swordfare::platform::dispatch_guest_numeric(name,m,heap_base);
        if (swordfare::platform::has_guest_math_import(name))
            return swordfare::platform::dispatch_guest_math(name, m);
        if (android && name.compare(0, 6, "AAsset") == 0) {
            swordfare::android::Arguments args{};
            for (std::size_t lane = 0; lane < args.size(); ++lane)
                args[lane] = m.read_register(lane);
            const auto result = android->asset(name, args);
            if (!result) { failure = name + ": " + android->diagnostic(); return false; }
            return m.write_register(0, *result);
        }
        if (name == "pthread_mutex_init" || name == "pthread_mutex_lock" ||
            name == "pthread_mutex_unlock" || name == "pthread_mutex_destroy") {
            return mutex(name, m);
        }
        if (name == "dl_iterate_phdr") {
            // Report the actual guest ELF only. Host libraries and the
            // synthetic import functions are not guest-loaded objects.
            constexpr Word info = io_base + 1536, module_name = info + 32;
            Word phoff = 0;
            std::uint16_t phnum = 0;
            if (!m.read(image_base+32,&phoff,sizeof phoff) ||
                !m.read(image_base+56,&phnum,sizeof phnum) || phoff > 4096 || phnum > 128)
                return false;
            const char name[] = "libswordigo.so";
            std::array<Word,4> v{image_base,module_name,image_base+phoff,phnum};
            if (!m.write(module_name,name,sizeof name) || !m.write(info,v.data(),sizeof v))
                return false;
            return m.schedule_callback(m.read_register(0),{info,sizeof v,m.read_register(1)},
                                       [](GuestMachine&) { return true; });
        }
        if (name == "pthread_key_create") {
            const auto target = m.read_register(0);
            if (keys.size() >= 128 || next_key == UINT32_MAX) return m.write_register(0,EAGAIN);
            if (!m.can_write(target,4)) return m.write_register(0,EINVAL);
            const auto key = next_key++;
            if (!m.write(target,&key,sizeof key)) return false;
            keys.emplace(key,ThreadKey{m.read_register(1),0});
            return m.write_register(0,0);
        }
        if (name == "pthread_key_delete" || name == "pthread_getspecific" ||
            name == "pthread_setspecific") {
            const auto key = static_cast<std::uint32_t>(m.read_register(0));
            const auto it = keys.find(key);
            if (name == "pthread_getspecific")
                return m.write_register(0,it == keys.end() ? 0 : it->second.value);
            if (it == keys.end()) return m.write_register(0,EINVAL);
            if (name == "pthread_key_delete") keys.erase(it);
            else it->second.value=m.read_register(1);
            return m.write_register(0,0);
        }
        if (name == "pthread_cond_broadcast") {
            // Bionic LP64 returns immediately if the waiter count is zero.
            // A blocking wait is not admitted by this single-thread probe.
            const auto address = m.read_register(0);
            std::array<std::uint32_t,2> condition{};
            if (!address || address % 4 || !m.read(address,condition.data(),sizeof condition))
                return m.write_register(0,EINVAL);
            if (condition[0] == 0xdeadc04d) return m.write_register(0,EINVAL);
            if (condition[1] != 0) { failure = "condition has unsupported guest waiters"; return false; }
            return m.write_register(0,0);
        }
        if (name == "pthread_once") {
            const Word control = m.read_register(0);
            const Word fn = m.read_register(1);
            std::uint32_t state = 0;
            if (control % 4 || !m.read(control, &state, sizeof state) || state > 2)
                return false;
            if (state == 2) return m.write_register(0, 0);
            // A running initializer on this single guest thread would recurse.
            if (state == 1) { failure = "recursive pthread_once"; return false; }
            state = 1;
            if (!m.write(control, &state, sizeof state)) return false;
            if (m.schedule_callback(fn, {}, [control](GuestMachine& cpu) {
                const std::uint32_t complete = 2;
                return cpu.write(control, &complete, sizeof complete) &&
                       cpu.write_register(0, 0);
            })) return true;
            state = 0;
            m.write(control, &state, sizeof state);
            return false;
        }
        if (name == "__cxa_atexit") {
            if (atexit_.size() >= 4096 || !m.read_register(0)) return false;
            atexit_.push_back({m.read_register(0), m.read_register(1), m.read_register(2)});
            return m.write_register(0, 0);
        }
        if (name == "__system_property_get") {
            std::string key;
            if (!get_string(m, m.read_register(0), key, 128)) return false;
            const char* value = key == "ro.arch" ? "arm64" : "";
            const auto length = std::strlen(value);
            return m.write(m.read_register(1), value, length + 1) &&
                   m.write_register(0, length);
        }
        if (name == "perror") {
            std::string label;
            std::uint32_t code;
            if ((m.read_register(0) && !get_string(m,m.read_register(0),label,4096)) ||
                !m.read(heap_base,&code,sizeof code)) return false;
            if (!label.empty()) std::cerr << label << ": ";
            std::cerr << "guest errno " << code << '\n';
            return true;
        }
        if (name == "rand") {
            std::int32_t value = 0;
            return ::random_r(&rng,&value) == 0 && m.write_register(0,static_cast<Word>(value));
        }
        if (name == "getpid") return m.write_register(0, static_cast<Word>(::getpid()));
        if (name == "syscall") {
            const Word nr = m.read_register(0);
            if (nr == 178) // Android AArch64 __NR_gettid; one guest thread on runner main.
                return m.write_register(0, static_cast<Word>(::getpid()));
            failure = "unsupported Android syscall " + std::to_string(nr);
            return false;
        }
        if (name == "time") {
            const auto now = static_cast<Word>(std::time(nullptr));
            return (!m.read_register(0) || store_word(m, m.read_register(0), now)) &&
                   m.write_register(0, now);
        }
        if (name == "clock") {
            const auto ticks = std::clock();
            if (ticks < 0) return m.write_register(0, Word(-1));
            return m.write_register(0, static_cast<Word>(
                static_cast<long double>(ticks) * 1'000'000 / CLOCKS_PER_SEC));
        }
        if (name == "localtime") {
            static_assert(sizeof(std::time_t) == 8, "Linux runner requires 64-bit time_t");
            struct GuestTm {
                std::int32_t second, minute, hour, day, month, year, weekday, yearday, daylight;
                std::uint32_t padding;
                std::int64_t offset;
                Word zone;
            };
            static_assert(sizeof(GuestTm) == 56, "Bionic ARM64 tm size");
            std::time_t seconds;
            if (!m.read(m.read_register(0), &seconds, sizeof seconds)) return false;
            std::tm tm{};
            if (!localtime_r(&seconds, &tm)) {
                const auto code = static_cast<std::uint32_t>(errno);
                return m.write(heap_base, &code, sizeof code) && m.write_register(0, 0);
            }
            constexpr Word result = io_base + 1024;
            constexpr Word zone = result + sizeof(GuestTm);
            GuestTm converted{tm.tm_sec, tm.tm_min, tm.tm_hour, tm.tm_mday, tm.tm_mon,
                tm.tm_year, tm.tm_wday, tm.tm_yday, tm.tm_isdst, 0, tm.tm_gmtoff,
                tm.tm_zone ? zone : 0};
            if (tm.tm_zone) {
                const auto count = strnlen(tm.tm_zone, 128);
                if (count == 128 || !m.write(zone, tm.tm_zone, count + 1)) return false;
            }
            return m.write(result, &converted, sizeof converted) && m.write_register(0, result);
        }
        if (name == "gettimeofday") {
            const auto now = std::chrono::system_clock::now().time_since_epoch();
            const auto us = std::chrono::duration_cast<std::chrono::microseconds>(now).count();
            const Word tv = m.read_register(0), tz = m.read_register(1);
            if ((tv && !m.can_write(tv,16)) || (tz && !m.can_write(tz,8))) return false;
            return (!tv || (store_word(m,tv,static_cast<Word>(us/1'000'000)) &&
                            store_word(m,tv+8,static_cast<Word>(us%1'000'000)))) &&
                   (!tz || store_word(m,tz,0)) && m.write_register(0,0);
        }
        if (const auto handler = formatter->dispatch(name)) {
            if ((*handler)(m)) return true;
            failure = "guest formatting call rejected: " + name;
            return false;
        }
        if (name == "getauxval") {
            // AT_PAGESZ for the guest's Android userspace.
            switch (m.read_register(0)) {
            case 6: return m.write_register(0, 4096); // AT_PAGESZ
            case 16: return m.write_register(0, 3);  // AT_HWCAP: baseline A64 FP/ASIMD only
            case 26: return m.write_register(0, 0);  // AT_HWCAP2: no optional features
            default:
                failure = "unsupported getauxval tag: " + std::to_string(m.read_register(0));
                return false;
            }
        }
        if (name == "abort" || name == "__assert2" || name == "__stack_chk_fail") {
            failure = "guest requested abort via " + name;
            return false;
        }
        failure = "unsupported Android import: " + name;
        return false;
    }

    bool mutex(const std::string& name, GuestMachine& m) {
        const Word address = m.read_register(0);
        std::uint16_t state;
        if (address % 4 || !m.read(address, &state, sizeof state))
            return m.write_register(0, EINVAL);
        if (name == "pthread_mutex_init") {
            std::uint32_t attr = 0;
            const Word p = m.read_register(1);
            if (p && !m.read(p, &attr, sizeof attr)) return m.write_register(0, EINVAL);
            if (attr > 2) { failure = "unsupported Bionic mutex attributes"; return false; }
            std::array<std::uint8_t, 40> image{};
            // Bionic stores the normal/recursive/error-check type in bits 14..15.
            image[1] = static_cast<std::uint8_t>(attr << 6);
            if (!m.write(address, image.data(), image.size())) return false;
            locks.erase(address);
            return m.write_register(0, 0);
        }
        const std::uint16_t type = state & 0xc000;
        if (type == 0xc000) return m.write_register(0, EINVAL);
        auto it = locks.find(address);
        const auto depth = it == locks.end() ? 0u : it->second;
        if (name == "pthread_mutex_lock") {
            if (depth && type == 0) { failure = "mutex would block single guest thread"; return false; }
            if (depth && type == 0x8000) return m.write_register(0, EDEADLK);
            if (depth >= 2048) return m.write_register(0, EAGAIN);
            const auto locked = static_cast<std::uint16_t>(type | 1 | (depth << 2));
            if (!m.write(address, &locked, sizeof locked)) return false;
            locks[address] = depth + 1;
        } else if (name == "pthread_mutex_unlock") {
            if (!depth) return m.write_register(0, EPERM);
            const auto unlocked = static_cast<std::uint16_t>(
                type | (depth > 1 ? 1 | ((depth - 2) << 2) : 0));
            if (!m.write(address, &unlocked, sizeof unlocked)) return false;
            if (depth == 1) locks.erase(address);
            else --it->second;
        } else {
            if (depth) return m.write_register(0, EBUSY);
            const std::uint16_t destroyed = 0xffff;
            if (!m.write(address, &destroyed, sizeof destroyed)) return false;
        }
        return m.write_register(0, 0);
    }

    bool resize(Word base) {
        int width = 0, height = 0;
        if (!context->DrawableSize(width,height)) return false;
        return call("Native.setApplicationViewSize", 0, base + 0x508764,
                    {jni_base,native_class,static_cast<Word>(width),static_cast<Word>(height),0,0,0});
    }

    bool can_draw_frame(Word base, float delta = 1.0f / 60.0f) {
        std::uint32_t bits;
        std::memcpy(&bits, &delta, sizeof bits);
        return call("Native.updateApplication", 0, base + 0x508a4c, {jni_base,native_class}, {bits}, 400'000'000) &&
               call("Native.drawApplication", 0, base + 0x508a68, {jni_base,native_class});
    }

    bool send_touch(Word base, Word phase, float x, float y, float previous_x, float previous_y, Word id = 1) {
        int width = 0, height = 0;
        if (!context->DrawableSize(width,height)) return false;
        y = static_cast<float>(height) - y;
        previous_y = static_cast<float>(height) - previous_y;
        auto bits = [](auto value) {
            Word result = 0;
            std::memcpy(&result, &value, sizeof value);
            return result;
        };
        const double time = static_cast<double>(SDL_GetTicksNS()) / 1e9;
        return call("Native.handleTouchEvent", 0, base + 0x508d08,
                    {jni_base,native_class,phase,id,phase==1 ? 1u:0u},
                    {bits(time),bits(x),bits(y),bits(previous_x),bits(previous_y)});
    }

    bool input_and_draw_loop(Word base) {
        const auto window = context->WindowId();
        bool quit = false, down = false;
        struct KeyTouch { SDL_Keycode primary, alternate; float x, y; bool first=false, second=false; };
        // Stock HUD defaults; pointer/touch remains usable with relocated
        // Android controls. Separate touch IDs permit moving while jumping.
        std::array<KeyTouch,3> keyboard{{
            {SDLK_LEFT,SDLK_A,0.097f,0.90f},
            {SDLK_RIGHT,SDLK_D,0.235f,0.90f},
            {SDLK_SPACE,SDLK_UP,0.904f,0.867f},
        }};
        auto key_touch=[&](std::size_t index,Word action) {
            int width=0,height=0;
            if (!context->DrawableSize(width,height)) return false;
            const float x=width*keyboard[index].x,y=height*keyboard[index].y;
            return send_touch(base,action,x,y,x,y,index+2);
        };
        float last_x = 0, last_y = 0;
        auto last = SDL_GetTicksNS();
        const char* stop_file=std::getenv("SWORDF_SESSION_STOP_FILE");
        while (!quit) {
            std::error_code stop_error;
            if (stop_file && std::filesystem::exists(stop_file,stop_error)) break;
            SDL_Event event{};
            while (SDL_PollEvent(&event)) {
                if (event.type == SDL_EVENT_QUIT ||
                    (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == window)) {
                    quit = true;
                    break;
                }
                if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED && event.window.windowID == window) {
                    if (event.window.data1 > 0 && event.window.data2 > 0 && !resize(base)) return false;
                } else if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST && event.window.windowID == window) {
                    if (down && !send_touch(base,3,last_x,last_y,last_x,last_y)) return false;
                    down = false;
                    for (std::size_t i=0;i<keyboard.size();++i) {
                        if ((keyboard[i].first || keyboard[i].second) && !key_touch(i,3)) return false;
                        keyboard[i].first=keyboard[i].second=false;
                    }
                } else if ((event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) &&
                           event.key.windowID == window && !event.key.repeat) {
                    const bool pressed=event.type==SDL_EVENT_KEY_DOWN;
                    if (pressed && event.key.key==SDLK_ESCAPE &&
                        !call("Native.handleBackButtonPress",0,base+0x508df0,{jni_base,native_class}))
                        return false;
                    for (std::size_t i=0;i<keyboard.size();++i) {
                        auto& key=keyboard[i];
                        if (event.key.key != key.primary && event.key.key != key.alternate) continue;
                        const bool before=key.first || key.second;
                        (event.key.key==key.primary ? key.first : key.second)=pressed;
                        const bool after=key.first || key.second;
                        if (before!=after && !key_touch(i,after?1:2)) return false;
                    }
                } else if ((event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                            event.type == SDL_EVENT_MOUSE_BUTTON_UP) && event.button.windowID == window &&
                           event.button.button == SDL_BUTTON_LEFT) {
                    const bool pressed = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
                    if (pressed != down) {
                        float x = event.button.x, y = event.button.y;
                        if (!context->ToDrawable(x,y)) return false;
                        if (!send_touch(base,pressed?1:2,x,y,pressed?x:last_x,pressed?y:last_y))
                            return false;
                        down = pressed;
                        last_x = x; last_y = y;
                    }
                } else if (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.windowID == window && down) {
                    float x = event.motion.x, y = event.motion.y;
                    if (!context->ToDrawable(x,y) || !send_touch(base,4,x,y,last_x,last_y))
                        return false;
                    last_x = x; last_y = y;
                }
            }
            if (quit) break;
            std::string error;
            const auto now = SDL_GetTicksNS();
            const float elapsed = std::min(0.1f, static_cast<float>(now - last) / 1e9f);
            last = now;
            if (!can_draw_frame(base,elapsed) || !context->Swap(error)) {
                if (!error.empty()) std::cerr << "display swap: " << error << '\n';
                return false;
            }
            SDL_Delay(1);
        }
        return true;
    }

    bool call(const char* phase, std::size_t index, Word address, std::array<Word, 8> args = {},
              std::array<Word, 8> floating = {}, Word tick_budget = 40'000'000) {
        failure.clear();
        trace.clear();
        const auto result = guest.call(address, args, tick_budget, floating);
        if (result.status == CallStatus::returned) return true;
        std::cerr << phase << '[' << index << "] failed status=" << static_cast<int>(result.status)
                  << " entry=0x" << std::hex << address << " pc=0x" << result.pc
                  << " fault=0x" << result.fault_address << std::dec;
        if (!failure.empty()) std::cerr << ' ' << failure;
        std::cerr << '\n';
        for (const auto& [name,lr] : trace) std::cerr << "  " << name << " lr=0x" << std::hex << lr << std::dec << '\n';
        return false;
    }

    GuestMachine guest;
    swordfare::platform::Bionic libc;
    std::map<std::string, Word> bound;
    struct ThreadKey { Word destructor, value; };
    std::map<std::uint32_t,ThreadKey> keys;
    std::uint32_t next_key = 1;
    std::vector<Cleanup> atexit_;
    std::map<Word, unsigned> locks;
    alignas(std::int32_t) std::array<char,128> rng_state{};
    ::random_data rng{};
    std::unique_ptr<swordfare::android::Runtime> android;
    std::unique_ptr<swordfare::platform::GuestFiles> files;
    std::unique_ptr<swordfare::platform::GuestLocale> locale;
    std::unique_ptr<swordfare::platform::GuestFormat> formatter;
    std::unique_ptr<swordfare::Gles1Context> context;
    std::unique_ptr<swordfare::graphics::GuestGles1> graphics;
    swordfare::audio::GuestOpenAL audio;
    std::unique_ptr<swordfare::audio::MusicPlayer> music;
    Word music_object = 0, native_class = 0, image_base = 0;
    bool offline_snapshot_reported = false, offline_achievement_reported = false;
    unsigned entered_age = 0;
    bool privacy_consent = false, explicit_consent = false;
    std::filesystem::path preference_file;
    std::string failure;
    std::vector<std::pair<std::string,Word>> trace;
};

using swordfare::loader::Plan;

bool prepare_and_initialize(Plan& image, Probe& runtime, bool with_jni,
                            const std::filesystem::path& assets = {},
                            const std::filesystem::path& state = {}, bool visible = false) {
    if (!runtime.initialize_memory()) throw std::runtime_error("could not map runner memory");
    if (with_jni && !runtime.prepare_android(assets,state,visible))
        throw std::runtime_error("could not build Android JNI tables");
    const auto missing = swordfare::loader::relocate_imports(image,[&](const Import& import) {
        return runtime.resolve(import);
    });
    if (!missing.empty()) {
        for (const auto& name : missing) std::cerr << "unresolved object/import: " << name << '\n';
        return false;
    }
    for (const auto& region : image.regions) {
        if (!runtime.guest.map_region(region.address,region.bytes.size(),
                                      {bool(region.flags&4),bool(region.flags&2),bool(region.flags&1)},
                                      region.bytes.data(),region.bytes.size()))
            throw std::runtime_error("could not map prepared guest region");
    }
    runtime.image_base=image.base;
    std::size_t i = 0;
    for (const auto pc : image.initializers)
        if (!runtime.call("initializer",i++,pc)) return false;
    std::cout << "stock_dynamic_initializers=" << i << '\n';
    return true;
}

bool load_guest_plugin(const std::filesystem::path& plan_path, Probe& runtime) {
    std::ifstream input(plan_path,std::ios::binary);
    if (!input) { std::cerr << "Could not open the selected guest plugin plan\n"; return false; }
    auto plugin=swordfare::loader::read_plan(input);
    if (plugin.base != 0x30000000) {
        std::cerr << "Kiwi preview accepts one Android ARM64 guest plugin\n";
        return false;
    }
    const auto missing=swordfare::loader::relocate_imports(plugin,[&](const Import& import)->std::optional<Word> {
        if (import.type!=2 && !(import.type==0 && import.kind==1026)) return std::nullopt;
        const auto& libc=swordfare::platform::Bionic::supported_imports();
        const bool allowed=std::find(libc.begin(),libc.end(),import.name)!=libc.end() ||
            swordfare::platform::has_guest_math_import(import.name) ||
            swordfare::platform::has_guest_numeric_import(import.name);
        if (!allowed) return std::nullopt;
        auto qualified=import;
        qualified.type=2; // Validated function JUMP_SLOT may be STT_NOTYPE under -nostdlib.
        return runtime.resolve(qualified);
    });
    if (!missing.empty()) {
        for (const auto& name : missing)
            std::cerr << "unsupported Kiwi guest import: " << name << '\n';
        return false;
    }
    for (const auto& region : plugin.regions) {
        if (!runtime.guest.map_region(region.address,region.bytes.size(),
                                      {bool(region.flags&4),bool(region.flags&2),bool(region.flags&1)},
                                      region.bytes.data(),region.bytes.size())) return false;
    }
    std::size_t callbacks=0;
    for (const auto pc : plugin.initializers) {
        if (!runtime.call("guest-plugin-init",callbacks++,pc,{}, {}, 10'000'000)) return false;
    }
    if (const auto expected=std::getenv("SWORDF_TEST_MOD_INIT_RESULT")) {
        char* end=nullptr;
        const auto value=std::strtoull(expected,&end,0);
        if (!*expected || *end || !callbacks || runtime.guest.read_register(0)!=value)
            return false;
    }
    std::cout << "kiwi_guest_lifecycle_callbacks=" << callbacks << '\n';
    return true;
}

bool run_registered_cleanup(Probe& runtime) {
    for (unsigned iteration=0;iteration<4;++iteration) {
        std::vector<std::uint32_t> pending;
        for (const auto& [id,key] : runtime.keys)
            if (key.value && key.destructor) pending.push_back(id);
        if (pending.empty()) break;
        for (const auto id : pending) {
            const auto it=runtime.keys.find(id);
            if (it==runtime.keys.end() || !it->second.value) continue;
            const auto key=it->second;
            it->second.value=0;
            if (!runtime.call("pthread-key-destructor",id,key.destructor,{key.value})) return false;
        }
    }
    while (!runtime.atexit_.empty()) {
        const auto entry = runtime.atexit_.back();
        runtime.atexit_.pop_back();
        if (!runtime.call("atexit",runtime.atexit_.size(),entry.fn,{entry.arg})) return false;
    }
    return true;
}

class StockBackend final : public swordfare::abi::Backend {
public:
    StockBackend(Plan image, swordfare::abi::Config config)
        : image_(std::move(image)), config_(std::move(config)) {}

    uint64_t capabilities() const noexcept override {
        return SWORDFARE_CAP_STEP | SWORDFARE_CAP_TOUCH | SWORDFARE_CAP_VIDEO | SWORDFARE_CAP_AUDIO;
    }
    swordfare::abi::Metrics metrics() const noexcept override { return metrics_; }
    swordfare::abi::Outcome start() override {
        if (!prepare_and_initialize(image_,runtime_,true,config_.assets_directory,config_.state_directory) ||
            !runtime_.try_android_start(image_.base)) {
            faulted_ = true;
            return {1,"Stock engine setup did not finish"};
        }
        initialized_ = true;
        if (!runtime_.begin_view(image_.base)) {
            faulted_ = true;
            return {2,"Stock viewport initialization failed"};
        }
        return {};
    }
    swordfare::abi::Outcome step(uint32_t elapsed_us) override {
        if (!runtime_.can_draw_frame(image_.base,std::min(0.1f,elapsed_us/1e6f))) {
            faulted_ = true;
            return {3,"Stock update/draw call failed"};
        }
        ++metrics_.engine_ticks;
        std::string error;
        if (!runtime_.context->Swap(error)) return {4,error};
        ++metrics_.presented_frames;
        return {};
    }
    swordfare::abi::Outcome input(const SwordfareInputV1* events,uint32_t count) override {
        int width=0,height=0;
        if (!runtime_.context->DrawableSize(width,height)) return {5,"Cannot read drawable size"};
        for (uint32_t i=0;i<count;++i) {
            const auto& input=events[i];
            if (input.id >= touches_.size() || (input.kind != SWORDFARE_INPUT_TOUCH_DOWN &&
                input.kind != SWORDFARE_INPUT_TOUCH_MOVE && input.kind != SWORDFARE_INPUT_TOUCH_UP))
                return {6,"Stock backend supports normalized touch input only"};
            const bool down=input.kind==SWORDFARE_INPUT_TOUCH_DOWN;
            auto& touch=touches_[input.id];
            if (down==touch.active) return {6,"Invalid touch transition"};
            const float x=input.value*width/65536.0f, y=input.value_y*height/65536.0f;
            if (!runtime_.send_touch(image_.base,down?1:input.kind==SWORDFARE_INPUT_TOUCH_UP?2:4,
                    x,y,down?x:touch.x,down?y:touch.y,input.id)) {
                faulted_=true;
                return {6,"Stock touch call failed"};
            }
            touch={input.kind != SWORDFARE_INPUT_TOUCH_UP,x,y};
        }
        return {};
    }
    swordfare::abi::Outcome stop() override {
        if (faulted_ || !initialized_) return {}; // The process owns and releases host resources.
        if (!runtime_.call("Native.handleApplicationQuit",0,image_.base+0x508614,{jni_base,runtime_.native_class}) ||
            !run_registered_cleanup(runtime_)) return {7,"Stock shutdown did not finish"};
        initialized_=false;
        return {};
    }
private:
    struct Touch { bool active=false; float x=0,y=0; };
    Plan image_;
    swordfare::abi::Config config_;
    Probe runtime_;
    swordfare::abi::Metrics metrics_;
    std::array<Touch,16> touches_{};
    bool initialized_=false,faulted_=false;
};

int run_abi_smoke(Plan image, const char* assets, const char* state) {
    using namespace swordfare::abi;
    auto prepared=std::make_shared<std::optional<Plan>>(std::move(image));
    Runtime runtime([prepared](Config config,Outcome& error)->std::unique_ptr<Backend> {
        if (!*prepared) { error={8,"Prepared image already consumed"}; return {}; }
        auto instance=std::make_unique<StockBackend>(std::move(**prepared),std::move(config));
        prepared->reset();
        return instance;
    });
    const auto api=swordfare_get_api(SWORDFARE_ABI_MAJOR);
    auto text=[](const char* value) {
        return SwordfareTextV1{value,static_cast<std::uint32_t>(std::strlen(value)),0};
    };
    // The subprocess receives a fingerprinted plan on stdin; no game ELF path
    // needs to be opened afresh on the native side.
    SwordfareConfigV1 config{sizeof(config),0,text("prepared-stock-build49"),text(assets),
        text(state),SWORDFARE_CAP_STEP|SWORDFARE_CAP_TOUCH|SWORDFARE_CAP_VIDEO};
    SwordfareErrorV1 error{};
    error.struct_size=sizeof error;
    SwordfareSession* session=nullptr;
    auto check=[&](SwordfareCode status) {
        if (status==SWORDFARE_OK) return true;
        std::cerr << "Swordfare ABI: " << error.message << '\n';
        return false;
    };
    if (!api || !check(api->create(runtime.native_handle(),&config,&session,&error))) return 1;
    bool ok=check(api->start(session,&error));
    for (unsigned i=0;ok&&i<120;++i) ok=check(api->step(session,16667,&error));
    SwordfareStatusV1 status{};
    status.struct_size=sizeof status;
    if (ok) ok=check(api->get_status(session,&status,&error));
    if (ok) {
        std::cout << "stock_abi_ticks=" << status.engine_ticks
                  << " stock_abi_presented_frames=" << status.presented_frames << '\n';
        ok=check(api->stop(session,&error));
    }
    const bool destroyed=check(api->destroy(session,&error));
    return ok&&destroyed?0:1;
}

} // namespace

int main(int argc, char** argv) {
    try {
        const bool abi = argc == 4 && std::string(argv[1]) == "--abi-smoke";
        const bool play = argc == 4 && std::string(argv[1]) == "--play";
        const bool smoke = argc == 4 && std::string(argv[1]) == "--menu-smoke";
        const bool draw = play || smoke || (argc == 4 && std::string(argv[1]) == "--first-frame");
        if (argc != 1 && (argc != 4 || (std::string(argv[1]) != "--through-jni" && !draw && !abi)))
            throw std::runtime_error("expected --through-jni, --first-frame, --menu-smoke or --play with ASSETS FRESH_STATE; or no arguments");
        const bool through_jni = argc == 4;
        auto image = swordfare::loader::read_plan(std::cin);
        if (abi) return run_abi_smoke(std::move(image),argv[2],argv[3]);
        Probe runtime;
        if (!prepare_and_initialize(image,runtime,through_jni,through_jni?argv[2]:"",
                                    through_jni?argv[3]:"",play)) return 1;
        if (through_jni) {
            const std::filesystem::path state(argv[3]);
            if (!std::filesystem::is_directory(state / "files") ||
                !std::filesystem::is_directory(state / "cache"))
                throw std::runtime_error("JNI diagnostic needs precreated private files/cache directories");
            if (!runtime.try_android_start(image.base)) return 1;
            std::cout << "stock_jni_setup_application_returned=true\n";
            if (const auto plugin=std::getenv("SWORDF_DEV_PLUGIN_PLAN"))
                if (!load_guest_plugin(plugin,runtime)) return 1;
            if (draw) {
                if (!runtime.view_and_frame(image.base, play, smoke ? 120 : 1)) return 1;
                std::cout << "stock_first_frame_and_quit_returned=true\n";
            }
        }
        // The diagnostic probe exits after initialization; it is not the game lifecycle.
        if (!run_registered_cleanup(runtime)) return 1;
        std::cout << "registered_destructors_finished=true\n";
        if (runtime.android && runtime.android->asset_overlay_hits())
            std::cout << "kiwi_overlay_asset_reads=" << runtime.android->asset_overlay_hits() << '\n';
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "swordfare-init: " << ex.what() << '\n';
        return 1;
    }
}

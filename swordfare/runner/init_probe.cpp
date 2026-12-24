#include "stock_ui_scale.h"
#include "session_log.h"
#include "stock_controls.h"
#include "text_entry.h"
// SPDX-License-Identifier: GPL-3.0-only
#include "../abi/backend.hpp"
#include "../android/runtime.h"
#include "../android/device_profile.h"
#include "../android/jni_table.h"
#include "../audio/GuestOpenAL.h"
#include "../audio/MusicPlayer.h"
#include "../graphics/Gles1Context.h"
#include "../graphics/GuestGles1.h"
#include "../platform/guest_files.h"
#include "../platform/guest_dladdr.h"
#include "../platform/guest_pthread.h"
#include "../platform/guest_format.h"
#include "../cpu/guest_machine.h"
#include "../loader/plan.h"
#include "../loader/multi_link.h"
#include "../sre/lifecycle.h"
#include "../sre/gameplay_hooks.h"
#include "../platform/bionic.h"
#include "../platform/guest_locale.h"
#include "../platform/guest_math.h"
#include "../platform/guest_numeric.h"
#include "../platform/host_process.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <cstring>
#include <chrono>
#include <ctime>
#include <iostream>
#include <map>
#include <list>
#include <random>
#include <sstream>
#include <set>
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
constexpr Word jni_text_scratch = 0x29700000;
constexpr Word jni_gates = GuestMachine::import_begin + 0x4000;
constexpr Word vm_gates = GuestMachine::import_begin + 0x5000;
constexpr Word sre_subscribe_gate = GuestMachine::import_begin + 0x6000;
constexpr Word sre_telemetry_gate = GuestMachine::import_begin + 0x6008;
constexpr Word io_base = 0x29001000;
constexpr Word environment_base = 0x29002000;
// Guest configuration only. These values never come from the launcher or
// host process environment; TMPDIR resolves through the private guest VFS.
constexpr std::array<std::pair<std::string_view,std::string_view>,2> guest_environment{{
    {"LANG","C.UTF-8"}, {"TMPDIR","/data/user/0/com.touchfoo.swordigo/cache"}
}};
constexpr Word thread_area=0x56000000;
constexpr Word thread_stride=0x200000;
constexpr Word thread_stack_limit=0x100000, thread_tls_offset=0x1ff000;
constexpr std::size_t thread_slots=8;
constexpr Word dl_hook_token=0x7ffffff30000, dl_stock_token=0x7ffffff30010;
constexpr std::string_view plugin_platform_functions[]{
    "__android_log_print","__android_log_vprint","__android_log_write","__android_log_buf_write","puts","__register_atfork","__cxa_atexit","__cxa_finalize",
    "clock_gettime","dlopen","dlsym","dlclose","dladdr","__system_property_get","android_get_device_api_level",
    "__stack_chk_fail","__assert2","abort","android_set_abort_message",
    "getpid","getauxval","getenv","time","syscall","dl_iterate_phdr",
    "pthread_mutex_init","pthread_mutex_destroy","pthread_mutex_lock","pthread_mutex_unlock",
    "pthread_mutexattr_init","pthread_mutexattr_destroy","pthread_mutexattr_settype","pthread_mutexattr_gettype",
    "pthread_cond_init","pthread_cond_destroy","pthread_cond_wait","pthread_cond_timedwait",
    "pthread_cond_signal","pthread_cond_broadcast","pthread_condattr_init","pthread_condattr_destroy",
    "pthread_condattr_getclock","pthread_condattr_setclock",
    "pthread_key_create","pthread_key_delete","pthread_setspecific","pthread_getspecific","pthread_once",
    "pthread_create","pthread_join","pthread_detach","pthread_self",
    "eglGetProcAddress"
};
// Bionic's NDK bits/struct_file.h: LP64 legacy FILE is 152 bytes.
// These are guest stream identities, dispatched by the host, not host FILE*.
constexpr Word file_slots = io_base + 32;
constexpr std::size_t file_stride = 152;

struct Cleanup { Word fn, arg, dso; };

// Android exposes these as pointer objects, not as character arrays. Keep
// both the slot and the bytes in guest memory. Media decoding is intentionally
// unavailable in this desktop harness (no claim of successful decode).
constexpr Word media_keys_base=0x29900000;
constexpr std::array<std::pair<std::string_view,std::string_view>,6> media_keys{{
    {"AMEDIAFORMAT_KEY_COLOR_FORMAT","color-format"}, {"AMEDIAFORMAT_KEY_FRAME_RATE","frame-rate"},
    {"AMEDIAFORMAT_KEY_HEIGHT","height"}, {"AMEDIAFORMAT_KEY_MIME","mime"},
    {"AMEDIAFORMAT_KEY_STRIDE","stride"}, {"AMEDIAFORMAT_KEY_WIDTH","width"}
}};

std::optional<Word> unavailable_media_result(std::string_view name) {
    constexpr Word unsupported=static_cast<Word>(-10002); // AMEDIA_ERROR_UNSUPPORTED
    if (name=="AMediaExtractor_setDataSourceFd" || name=="AMediaExtractor_selectTrack" ||
        name=="AMediaExtractor_seekTo" || name=="AMediaCodec_configure" ||
        name=="AMediaCodec_start" || name=="AMediaCodec_stop" || name=="AMediaCodec_flush" ||
        name=="AMediaCodec_queueInputBuffer" || name=="AMediaCodec_releaseOutputBuffer" ||
        name=="AMediaCodec_delete" || name=="AMediaFormat_delete" || name=="AMediaExtractor_delete")
        return unsupported;
    if (name=="AMediaExtractor_readSampleData" || name=="AMediaExtractor_getSampleTime") return Word(-1);
    if (name=="AMediaCodec_dequeueInputBuffer" || name=="AMediaCodec_dequeueOutputBuffer") return unsupported;
    if (name=="AMediaExtractor_new" || name=="AMediaCodec_createDecoderByType" ||
        name=="AMediaExtractor_getTrackCount" || name=="AMediaExtractor_getTrackFormat" ||
        name=="AMediaCodec_getOutputFormat" || name=="AMediaCodec_getInputBuffer" ||
        name=="AMediaCodec_getOutputBuffer" || name=="AMediaExtractor_advance" ||
        name=="AMediaFormat_getString" || name=="AMediaFormat_getInt32") return Word(0);
    return std::nullopt;
}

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

bool human_logs=false;
using swordfare::runner::SessionLog;

class Probe {
public:
    Probe() : guest(std::getenv("SWORDF_DISABLE_RW_PAGE_TABLE") == nullptr),
              libc(guest, heap_base, heap_size) {}
    ~Probe() {
        if (human_logs) {
            guest_console(false,{});
            guest_console(true,{});
        }
    }

    bool guest_console(bool error,std::string_view bytes) {
        if (!human_logs) {
            auto* stream=error || std::getenv("SWORDF_RCSP_EVENTS") ? stderr : stdout;
            return bytes.empty() ? std::fflush(stream)==0
                                 : std::fwrite(bytes.data(),1,bytes.size(),stream)==bytes.size();
        }
        auto& line=console_lines[error?1:0];
        const auto flush=[&] {
            const bool ok=line.empty() || SessionLog::guest_line(error,line);
            line.clear();
            return ok;
        };
        if (bytes.empty()) return flush();
        for (const auto c:bytes) {
            if (c=='\n') {
                if (!flush()) return false;
            } else if (c!='\r') {
                line+=c;
                if (line.size()==8192 && !flush()) return false;
            }
        }
        return true;
    }

    std::array<std::string,2> console_lines;

    bool initialize_memory() {
        std::array<std::uint8_t,4096> env{};
        for (std::size_t i=0;i<guest_environment.size();++i) {
            if (guest_environment[i].second.size()>=256) return false;
            std::memcpy(env.data()+i*256,guest_environment[i].second.data(),guest_environment[i].second.size());
        }
        if (!guest.map_region(environment_base,env.size(),{true,false,false},env.data(),env.size()) ||
            !guest.map_region(heap_base, heap_size, {true, true, false}) ||
            !guest.map_region(stack_base, stack_size, {true, true, false}) ||
            !guest.map_region(tls_base, 4096, {true, true, false}) ||
            !guest.map_region(io_base, 4096, {true, true, false}) ||
            !guest.configure_thread(stack_base + stack_size, tls_base))
            return false;
        // Bionic's AArch64 stack-guard slot is TPIDR_EL0[5]. The runner
        // supplies its own per-process guard rather than modifying guest code.
        std::random_device random;
        const Word guard = ((static_cast<Word>(random()) << 32) | random()) & ~Word{0xff};
        thread_guard=guard;
        if (!store_word(guest, tls_base + 40, guard))
            return false;
        formatter = std::make_unique<swordfare::platform::GuestFormat>(guest,heap_base,
            [this](Word stream, std::string_view bytes) {
                if (stream != 0 && stream != file_slots + file_stride &&
                    stream != file_slots + 2 * file_stride) return false;
                return bytes.empty() || guest_console(stream==file_slots+2*file_stride,bytes);
            },[this](std::size_t n){return libc.allocate(n);},
            human_logs ? swordfare::platform::GuestFormat::TaggedLog(
                [](bool is_android,unsigned priority,std::string_view tag,std::string_view msg) {
                    constexpr std::array<std::string_view,8> syslog{"F","F","F","E","W","I","I","D"};
                    return SessionLog::emit(is_android ? SessionLog::android_priority(priority) : syslog[priority&7],
                        is_android?"Android":"Syslog",tag.empty()?"guest":tag,msg);
                }) : swordfare::platform::GuestFormat::TaggedLog{});
        if (::initstate_r(1,rng_state.data(),rng_state.size(),&rng) != 0) return false;
        locale = std::make_unique<swordfare::platform::GuestLocale>(guest,heap_base);
        for (Word i = 0; i < 3; ++i)
            if (!store_word(guest, io_base + 8 * i, file_slots + i * file_stride))
                return false;
        return true;
    }

    std::vector<std::filesystem::path> instance_asset_roots;
    struct KiwiMount { std::string id;std::filesystem::path package,writable; };
    std::vector<KiwiMount> instance_kiwi_mounts;
    bool prepare_android(const std::filesystem::path& assets, const std::filesystem::path& state, bool visible) {
        constexpr Word env = jni_base, jni_table = jni_base + 0x20;
        constexpr Word vm = jni_base + 8, vm_table = jni_base + 0x800;
        constexpr std::size_t heap_len = 2u << 20;
        if (!guest.map_region(jni_heap,heap_len,{true,true,false}) ||
            !guest.map_region(jni_text_scratch,4096,{true,true,false})) return false;
        const auto shared_resources = std::getenv("SWORDF_SHARED_RESOURCES") != nullptr;
        swordfare::android::AssetOverlays overlays;
        for (const auto& root:instance_asset_roots)
            if (std::filesystem::is_directory(root/"resources")) overlays.instance_roots.push_back(root);
        if (const auto root=std::getenv("SWORDF_DEV_GLOBAL_ASSETS"))
            overlays.global_root=std::filesystem::canonical(root);
        if (const auto root=std::getenv("SWORDF_DEV_SELECTED_ASSETS"))
            overlays.selected_mod_root=std::filesystem::canonical(root);
        android = std::make_unique<swordfare::android::Runtime>(
            swordfare::android::GuestMemory{
                [this](auto a, auto p, auto n) { return guest.read(a,p,n); },
                [this](auto a, auto p, auto n) { return guest.write(a,p,n); },
            }, swordfare::android::Layout{env, vm, jni_heap, heap_len}, assets, overlays, shared_resources);
        files = std::make_unique<swordfare::platform::GuestFiles>(guest, heap_base, state, assets,
            [this](bool error,std::string_view bytes){return guest_console(error,bytes);});
        if (const auto saves=std::getenv("SWORDF_SHARED_DOCUMENTS")) {
            if (std::getenv("SWORDF_DEV_PLUGIN_PLAN") || std::getenv("SWORDF_DEV_PLUGIN_DIR") ||
                !overlays.global_root.empty() || !overlays.selected_mod_root.empty())
                throw std::runtime_error("Kiwi development sessions cannot use Waygate shared saves");
            if (!files->use_shared_documents(saves))
                throw std::runtime_error("Invalid Waygate shared save folder");
        }
        for (const auto& root : {overlays.global_root,overlays.selected_mod_root})
            if (!root.empty() && !files->allow_asset_overlay(root))
                throw std::runtime_error("Invalid Kiwi asset overlay root");
        for (const auto& root : overlays.instance_roots)
            if (!files->allow_asset_overlay(root/"resources",swordfare::android::AssetOverlays::max_instance_roots,true))
                throw std::runtime_error("Invalid Waygate instance asset overlay root");
        for (const auto& mount:instance_kiwi_mounts)
            if (!files->mount_kiwi_mod(mount.id,mount.package,mount.writable))
                throw std::runtime_error("Cannot mount selected Kiwi package: "+mount.id);
        android->set_asset_fd_opener([this](const auto& path) { return files->open_asset_fd(path); });
        std::string graphics_error;
        using DisplayMode = swordfare::Gles1Context::DisplayMode;
        int width=960,height=540;
        auto display_mode=DisplayMode::Auto;
        if (const auto size=std::getenv("SWORDF_WINDOW_SIZE")) {
            if (std::strcmp(size,"auto")!=0) {
                display_mode=DisplayMode::WindowedPreset;
                if (std::strcmp(size,"640x360")==0) {width=640;height=360;}
                else if (std::strcmp(size,"1280x720")==0) {width=1280;height=720;}
                else if (std::strcmp(size,"960x540")!=0) throw std::runtime_error("Invalid Legacy window size");
                display_resolution = width==640 ? "compact" : width==1280 ? "sharp" : "default";
            }
        }
        if (const auto mode=std::getenv("SWORDF_WINDOW_MODE")) {
            if (std::strcmp(mode,"fullscreen")==0) {
                if (visible) display_mode=DisplayMode::Fullscreen;
            } else if (std::strcmp(mode,"windowed")!=0) {
                throw std::runtime_error("Invalid Legacy display mode");
            }
        }
        if (visible && display_mode==DisplayMode::Auto) {
            width=1920;height=1080; // fit 16:9 within the selected usable display
        }
        unsigned samples=0;
        if (const auto value=std::getenv("SWORDF_EDGE_SAMPLES")) {
            if (std::strcmp(value,"4")==0) samples=4;
            else if (std::strcmp(value,"0")!=0) throw std::runtime_error("Invalid Legacy edge sample request");
        }
        using FixedFunctionApi=swordfare::Gles1Context::FixedFunctionApi;
        auto requested=(visible || shared_resources) ? FixedFunctionApi::DesktopCompatibility :
                                                       FixedFunctionApi::NativeGles;
        if (const auto api=std::getenv("SWORDF_FFP_CONTEXT")) {
            if (std::strcmp(api,"gles")==0) requested=FixedFunctionApi::NativeGles;
            else if (std::strcmp(api,"compat")==0) requested=FixedFunctionApi::DesktopCompatibility;
            else throw std::runtime_error("Invalid Legacy fixed-function context preference");
        }
        if (const auto layout=std::getenv("SWORDF_HUD_LAYOUT")) {
            if (std::strcmp(layout,"phone")==0) tablet_hud=false;
            else if (std::strcmp(layout,"tablet")!=0) throw std::runtime_error("Invalid Legacy HUD layout");
        }
        context = swordfare::Gles1Context::Create(display_mode,width,height,visible,graphics_error,samples,requested);
        if (context) {
            int px=0,py=0;
            context->DrawableSize(px,py);
            std::cout<<"legacy_renderer="<<context->Version()<<" device="<<context->Renderer()
                     <<" drawable="<<px<<'x'<<py<<" fullscreen="<<context->IsFullscreen()
                     <<" samples="<<context->Samples()
                     <<" layout="<<(tablet_hud ? "tablet" : "phone")<<std::endl;
            if (requested==FixedFunctionApi::DesktopCompatibility && !context->DesktopCompatibility())
                std::cerr<<"Legacy: desktop fixed-function context unavailable; using native GLES 1.1\n";
        }
        if (!context) throw std::runtime_error("SDL3/GLES context: " + graphics_error);
        const auto setting=[](const char* key) {
            const char* raw=std::getenv(key);
            if (!raw) return 100u;
            char* end=nullptr;
            const auto value=std::strtoul(raw,&end,10);
            if (!*raw || *end || value>150) throw std::runtime_error(std::string("Invalid ")+key);
            return static_cast<unsigned>(value);
        };
        if (!context->SetCanvas(setting("SWORDF_RENDER_SCALE"),setting("SWORDF_VIEW_ZOOM"),graphics_error))
            throw std::runtime_error(graphics_error);
        graphics = std::make_unique<swordfare::graphics::GuestGles1>(*context, 0x29800000);
        if (!graphics->Initialize(guest)) return false;
        if (human_logs) {
            int render_w=0,render_h=0;
            context->RenderSize(render_w,render_h);
            SessionLog::emit("I","Host","Display",std::string(context->DesktopCompatibility()
                ?"SDL3 desktop GL compatibility":"SDL3 native GLES 1.x")+" | render "+
                std::to_string(render_w)+"x"+std::to_string(render_h)+" | scale "+
                std::to_string(context->RenderScale())+"% | zoom "+std::to_string(context->ViewZoom())+"%");
        }
        // Reserve guest trampolines before executing any constructor.
        // eglGetProcAddress itself cannot add bindings from inside a call.
        for (const auto& name:swordfare::graphics::GuestGles1::Entrypoints())
            if (!resolve(Import{0,0,1026,2,false,name})) return false;
        if (!android->register_device_profile()) return false;
        native_class = android->register_class("com/touchfoo/swordigo/Native");
        // The SDL host has no Android Activity. Represent that as a real
        // nullable JNI field, not a fake launcher/activity object.
        if (!android->register_null_static_object(native_class,"mainActivity","Ljava/lang/Object;"))
            return false;
        stock_controls.set_jni(jni_base,native_class);
        using TextOutcome=swordfare::android::Result;
        if (!android->register_method(native_class,"startTextInput","(Ljava/lang/String;)V",true,
                [this](auto,const auto& args)->TextOutcome {
                    if (args.size()!=1) return std::nullopt;
                    const auto initial=args[0] ? android->string_value(args[0]) : std::optional<std::string>{""};
                    if (!initial) return std::nullopt;
                    text_entry.open(swordfare::runner::TextEntry::valid(*initial)?*initial:std::string{});
                    ++text_opened;
                    return 0;
                }) ||
            !android->register_method(native_class,"stopTextInput","()V",true,
                [this](auto,const auto& args)->TextOutcome {
                    if (!args.empty()) return std::nullopt;
                    text_entry.close();
                    return 0;
                })) return false;
        const auto identity_string=[&](const char* method,std::string result) {
            return android->register_method(native_class,method,"()Ljava/lang/String;",true,
                [this,result=std::move(result)](auto,const auto& args)->swordfare::android::Result{
                    if (!args.empty()) return std::nullopt;
                    const auto ref=android->make_string(result);
                    return ref ? swordfare::android::Result{ref} : std::nullopt;
                });
        };
        if (!identity_string("getStoreName","offline") || !identity_string("getAnalyticsId","")) return false;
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
        // Stock Java gets the interval from RemoteConfig using the
        // supplied default. The offline runner has no remote config or
        // AdsHelper: load is inert and show reports no ad, never success.
        if (!android->register_method(native_class,"getInterstitialAdInterval",
                "(Ljava/lang/String;I)I",true,
                [this](auto,const auto& args) -> Outcome {
                    if (args.size() != 2 || !android->string_value(args[0])) return std::nullopt;
                    if (!offline_interstitial_reported) {
                        std::cerr << "Interstitial ads unavailable in offline profile\n";
                        offline_interstitial_reported=true;
                    }
                    return static_cast<std::uint32_t>(args[1]);
                }) ||
            !android->register_method(native_class,"loadInterstitialAd","()V",true,
                [](auto,const auto& args) -> Outcome {
                    return args.empty() ? Outcome{0} : std::nullopt;
                }) ||
            !android->register_method(native_class,"showInterstitialAd","(D)Z",true,
                [](auto,const auto& args) -> Outcome {
                    return args.size()==1 ? Outcome{0} : std::nullopt;
                }))
            return false;
        std::vector<std::filesystem::path> music_roots;
        for (const auto& root:instance_asset_roots)
            if (std::filesystem::is_directory(root/"music")) music_roots.push_back(root/"music");
        music = std::make_unique<swordfare::audio::MusicPlayer>(
            (shared_resources ? assets.parent_path() : assets) / "music", std::move(music_roots));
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
        if (!swordfare::android::publish_jni_tables(guest,*android,
                {env,vm,jni_table,vm_table,jni_gates,vm_gates},failure)) {
            std::cerr << "JNI table setup: "<<failure<<'\n';
            return false;
        }
        return true;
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
        return call("Native.setFilesDir", 0, jni_entry(base,"Java_com_touchfoo_swordigo_Native_setFilesDir"), {env,native_class,files}) &&
               call("Native.setCacheDir", 0, jni_entry(base,"Java_com_touchfoo_swordigo_Native_setCacheDir"), {env,native_class,cache}) &&
               call("Native.setAssetManager", 0, jni_entry(base,"Java_com_touchfoo_swordigo_Native_setAssetManager"),
                    {env,native_class,android->asset_manager()}) &&
               call("Native.handleApplicationLaunch", 0, jni_entry(base,"Java_com_touchfoo_swordigo_Native_handleApplicationLaunch"), {env,native_class}) &&
               call("MusicPlayer.initMusicPlayer", 0, jni_entry(base,"Java_com_touchfoo_swordigo_MusicPlayer_initMusicPlayer"), {env,music_object}) &&
               call("Native.setupNativeInterface", 0, jni_entry(base,"Java_com_touchfoo_swordigo_Native_setupNativeInterface"), {env,native_class}) &&
               call("Native.setupApplication", 0, jni_entry(base,"Java_com_touchfoo_swordigo_Native_setupApplication"), {env,native_class});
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
            call("Native.startedRestoringPurchases",0,jni_entry(base,"Java_com_touchfoo_swordigo_Native_startedRestoringPurchases"),{env,native_class}) &&
            call("Native.finishedRestoringPurchases",0,jni_entry(base,"Java_com_touchfoo_swordigo_Native_finishedRestoringPurchases"),{env,native_class}) &&
            call("Native.applicationDidBecomeActive", 0, jni_entry(base,"Java_com_touchfoo_swordigo_Native_applicationDidBecomeActive"), {env,native_class});
    }

    bool view_and_frame(Word base, bool interactive, std::size_t frames) {
        constexpr Word env = jni_base;
        if (!begin_view(base)) return false;
        stock_controls.enable_touch_hud_policy();
        if (human_logs)
            SessionLog::emit("I","Host","Boot","---------------- Game ready ----------------");
        if (std::getenv("SWORDF_RCSP_EVENTS"))
            std::cout << "RCSP/1 ready" << std::endl;
        if (interactive && !input_and_draw_loop(base)) return false;
        if (!interactive) {
            if (const auto wanted = std::getenv("SWORDF_SMOKE_FRAMES")) {
                char* end = nullptr;
                const auto value = std::strtoul(wanted,&end,10);
                if (*wanted == '\0' || *end != '\0' || value < 1 || value > 6000) return false;
                frames = value;
            }
            struct TouchStep { std::size_t frame; Word phase; float x,y; Word id=1; };
            std::vector<TouchStep> touches;
            std::size_t max_touches=0;
            if (const auto source = std::getenv("SWORDF_SMOKE_TOUCHES")) {
                std::ifstream in(source);
                std::set<Word> pressed;
                std::string line;
                while (std::getline(in,line)) {
                    if (line.size()>128 || touches.size()>=128) return false;
                    std::istringstream row(line);
                    TouchStep event{};
                    if (!(row>>event.frame>>event.phase>>event.x>>event.y)) return false;
                    row>>std::ws;
                    if (!row.eof() && (!(row>>event.id) || !(row>>std::ws).eof())) return false;
                    if (!event.id || event.id>64 || event.frame>=frames || !std::isfinite(event.x) ||
                        !std::isfinite(event.y) || event.x<0 || event.x>960 || event.y<0 || event.y>540 ||
                        event.phase<1 || event.phase>4 ||
                        (event.phase==1)==(pressed.count(event.id)!=0) ||
                        (!touches.empty() && event.frame<touches.back().frame)) return false;
                    if (event.phase==1) pressed.insert(event.id);
                    if (event.phase==2 || event.phase==3) pressed.erase(event.id);
                    max_touches=std::max(max_touches,pressed.size());
                    touches.push_back(event);
                }
                if (!in.eof() || !pressed.empty() || touches.empty()) return false;
            }
            struct KeyStep { std::size_t frame;std::string op,text; };
            std::vector<KeyStep> keys_replay;
            if (const auto source=std::getenv("SWORDF_SMOKE_KEYS")) {
                std::ifstream in(source);
                std::string line;
                while (std::getline(in,line)) {
                    if (line.size()>1080 || keys_replay.size()>=128) return false;
                    std::istringstream row(line);
                    KeyStep step{};
                    if (!(row>>step.frame>>step.op) || step.frame>=frames ||
                        (!keys_replay.empty() && step.frame<keys_replay.back().frame)) return false;
                    if (step.op=="text" || step.op=="key-down" || step.op=="key-up") {
                        if (row.get()!=' ' || !std::getline(row,step.text) ||
                            !swordfare::runner::TextEntry::valid(step.text)) return false;
                    } else if (step.op!="select-all" && step.op!="backspace" &&
                               step.op!="enter" && step.op!="escape" &&
                               step.op!="f3" && step.op!="shift-f3" && step.op!="ctrl-f3") return false;
                    keys_replay.push_back(std::move(step));
                }
                if (!in.eof() || keys_replay.empty()) return false;
            }
            std::size_t key_next=0;
            int replay_w=0,replay_h=0;
            if (!context->DrawableSize(replay_w,replay_h)) return false;
            const float replay_x_scale=replay_w/960.f,replay_y_scale=replay_h/540.f;
            std::size_t next = 0;
            std::map<Word,std::pair<float,float>> previous;
            const bool profile=std::getenv("SWORDF_SMOKE_TIMINGS")!=nullptr;
            const bool pc_profile=profile && std::getenv("SWORDF_SMOKE_PC_PROFILE");
            if (pc_profile) guest.set_profile_slice(1'000'000);
            std::vector<FrameTimes> samples;
            if(profile) samples.reserve(frames);
            for (std::size_t frame = 0; frame < frames; ++frame) {
                FrameTimes times{};
                const auto start=std::chrono::steady_clock::now();
                while (next<touches.size() && touches[next].frame==frame) {
                    auto tap=touches[next++];
                    tap.x*=replay_x_scale;tap.y*=replay_y_scale;
                    if (!context->ToRender(tap.x,tap.y)) return false;
                    const auto last=tap.phase==1 ? std::pair{tap.x,tap.y} : previous.at(tap.id);
                    if (!send_touch(base,tap.phase,tap.x,tap.y,last.first,last.second,tap.id)) return false;
                    if (tap.phase==2 || tap.phase==3) previous.erase(tap.id);
                    else previous[tap.id]={tap.x,tap.y};
                }
                while (key_next<keys_replay.size() && keys_replay[key_next].frame==frame) {
                    const auto& key=keys_replay[key_next++];
                    if (key.op=="f3" || key.op=="shift-f3" || key.op=="ctrl-f3") {
                        const SDL_Keymod mod = key.op=="shift-f3" ? SDL_KMOD_SHIFT
                                             : key.op=="ctrl-f3"  ? SDL_KMOD_CTRL : 0;
                        handle_f3_key(SDLK_F3, true, mod);
                        continue;
                    }
                    if (key.op=="key-down" || key.op=="key-up") {
                        const auto code=SDL_GetKeyFromName(key.text.c_str());
                        if (code==SDLK_UNKNOWN) return false;
                        if (handle_f3_key(code, key.op=="key-down", 0)) continue;
                        if (!desktop_key(base,0,SDL_SCANCODE_UNKNOWN,code,
                                         key.op=="key-down",0)) return false;
                        continue;
                    }
                    if (!text_entry.active()) {
                        std::cerr<<"Legacy text smoke: input was not active at frame "<<frame<<'\n';
                        return false;
                    }
                    SDL_Event event{};
                    if (key.op=="text") {
                        event.type=SDL_EVENT_TEXT_INPUT;
                        event.text.text=key.text.c_str();
                    } else {
                        event.type=SDL_EVENT_KEY_DOWN;
                        event.key.key=key.op=="select-all" ? SDLK_A : key.op=="enter" ? SDLK_RETURN :
                                      key.op=="escape" ? SDLK_ESCAPE : SDLK_BACKSPACE;
                        if (key.op=="select-all") event.key.mod=SDL_KMOD_CTRL;
                    }
                    if (!text_event(base,event)) return false;
                }
                const auto after_input=std::chrono::steady_clock::now();
                times.input=elapsed_ms(start,after_input);
                if (!can_draw_frame(base,1.0f/60.0f,&times,pc_profile?frame:SIZE_MAX)) return false;
                const auto before_swap=std::chrono::steady_clock::now();
                if (frame + 1 < frames) {
                    std::string error;
                    if (!context->Swap(error)) { std::cerr << "display swap: " << error << '\n'; return false; }
                    if (!profile) SDL_Delay(8);
                }
                const auto end=std::chrono::steady_clock::now();
                times.present=elapsed_ms(before_swap,end);
                times.total=elapsed_ms(start,end);
                record_frame_timing(times);
                if(profile) samples.push_back(times);
            }
            if(profile && android) {
                const auto stats=android->asset_io_stats();
                std::cout << "asset_opens="<<stats.opens<<" direct_asset_bytes="<<stats.bytes_read
                          <<" buffer_materializations="<<stats.materializations<<"\n";
            }
            if(profile) {
                const auto low=std::min<std::size_t>(300,samples.size()-1);
                report_timings(samples,0,samples.size(),"all");
                report_timings(samples,low,samples.size(),"after_frame_300");
            }
            std::cout<<"stock_death_ads_skipped="<<stock_controls.death_skipped_ads()
                     <<" stock_death_auto_continues="<<stock_controls.death_auto_continues()<<'\n';
            if (!touches.empty() || !keys_replay.empty())
                std::cout<<"desktop_touch_hud_hidden_frames="<<stock_controls.hud_hidden_frames()<<'\n';
            if (!touches.empty())
                std::cout<<"stock_touch_events="<<next<<" max_concurrent_touches="<<max_touches<<'\n';
            if (!keys_replay.empty()) {
                std::cout<<"stock_text_events="<<key_next<<" opened="<<text_opened
                         <<" changed="<<text_changed<<" finished="<<text_finished<<'\n';
                std::cout<<"stock_control_presses="<<stock_controls.presses()
                         <<" stock_control_releases="<<stock_controls.releases()<<'\n'
                         <<"stock_skill_selected="<<stock_controls.skill_selected()
                         <<" stock_skill_locked="<<stock_controls.skill_locked()<<'\n';
                const auto& counts=stock_controls.button_presses();
                std::cout<<"stock_control_buttons=";
                bool first=true;
                for (std::size_t i=1;i<counts.size();++i) if (counts[i]) {
                    if (!first) std::cout<<',';
                    std::cout<<i<<':'<<counts[i];
                    first=false;
                }
                std::cout<<'\n';
            }
            if (!clear_desktop_inputs()) return false;
            std::cout << "stock_frames_returned=" << frames << '\n';
        }
        if (!capture_frame()) return false;
        std::string error;
        if (!context->Swap(error)) { std::cerr << "display swap: " << error << '\n'; return false; }
        if (!call("Native.handleApplicationQuit", 0, jni_entry(base,"Java_com_touchfoo_swordigo_Native_handleApplicationQuit"), {env,native_class}))
            return false;
        return true;
    }

    bool capture_frame() {
        // Read the host framebuffer before swap: reaching draw() alone
        // does not establish that the guest produced anything visible.
        using ReadPixels = void (*)(int,int,int,int,unsigned,unsigned,void*);
        auto read = reinterpret_cast<ReadPixels>(context->GetProcAddress("glReadPixels"));
        if (!read) return false;
        std::array<std::uint32_t,64 * 64> pixels{};
        int drawable_w=0,drawable_h=0;
        if(!context->RenderSize(drawable_w,drawable_h) || drawable_w<64 || drawable_h<64) return false;
        read((drawable_w-64)/2,(drawable_h-64)/2,64,64,0x1908,0x1401,pixels.data());
        std::size_t different = 0;
        for (const auto pixel : pixels) different += pixel != pixels.front();
        std::cout << "frame_center_nonuniform_pixels=" << different << " of " << pixels.size() << '\n';
        if (const auto capture = std::getenv("SWORDF_SMOKE_FRAME")) {
            int width = 0, height = 0;
            if (!context->RenderSize(width,height) || width > 4096 || height > 4096)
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
        return true;
    }

    std::optional<Word> resolve(const Import& entry) {
        if (entry.type == 1) { // STT_OBJECT
            if (entry.name == "stdin") return io_base;
            if (entry.name == "stdout") return io_base + 8;
            if (entry.name == "stderr") return io_base + 16;
            if (entry.name == "__sF") return file_slots;
            for (std::size_t i=0;i<media_keys.size();++i) {
                if (entry.name!=media_keys[i].first) continue;
                if (!media_keys_ready) {
                    std::array<std::uint8_t,4096> page{};
                    for (std::size_t j=0;j<media_keys.size();++j) {
                        const Word offset=64+32*j;
                        const Word address=media_keys_base+offset;
                        for (unsigned b=0;b<8;++b) page[j*8+b]=address>>(8*b);
                        std::memcpy(page.data()+offset,media_keys[j].second.data(),media_keys[j].second.size());
                    }
                    if (!guest.map_region(media_keys_base,page.size(),{true,false,false},page.data(),page.size()))
                        return std::nullopt;
                    media_keys_ready=true;
                }
                return media_keys_base+i*8;
            }
            return std::nullopt;
        }
        // Some NDK links leave this weak callable as STT_NOTYPE in both the
        // GOT and PLT. Accept only this named ABI entry, not arbitrary NOTYPE.
        const bool tls_registration=entry.type==0 && entry.name=="__cxa_thread_atexit_impl" &&
            (entry.kind==1025 || entry.kind==1026);
        if (entry.type != 2 && !tls_registration) return std::nullopt; // STT_FUNC
        const auto it = bound.find(entry.name);
        if (it != bound.end()) return it->second;
        const Word gate = GuestMachine::import_begin + 4 * bound.size();
        if (gate >= GuestMachine::import_end) return std::nullopt;
        const auto& name = entry.name;
        bound_names.emplace(gate,name);
        if (!libc.bind(name, gate) && !guest.bind_import(gate, [this, name](GuestMachine& m) {
            return dispatch(name, m);
        })) return std::nullopt;
        bound.emplace(name, gate);
        return gate;
    }

    bool finalize_guest(GuestMachine& m,Word dso) {
        const auto it=std::find_if(atexit_.rbegin(),atexit_.rend(),[dso](const auto& entry){
            return !dso || entry.dso==dso;
        });
        if (it==atexit_.rend()) {
            fork_callbacks_.erase(std::remove_if(fork_callbacks_.begin(),fork_callbacks_.end(),
                [dso](const auto& record){return !dso || record[3]==dso;}),fork_callbacks_.end());
            return m.write_register(0,0);
        }
        const auto entry=*it;
        atexit_.erase(std::next(it).base());
        return m.schedule_callback(entry.fn,{entry.arg},[this,dso](auto& guest){
            return finalize_guest(guest,dso);
        });
    }

    bool memory_call(std::string_view name,GuestMachine& m,unsigned first=0) {
        using E=GuestMachine::VmError;
        const auto arg=[&](unsigned i) {return m.read_register(first+i);};
        const auto error=[&](std::uint32_t value) {
            return m.write(m.errno_address(heap_base),&value,sizeof value) &&
                m.write_register(0,Word(-1));
        };
        const auto reply=[&](GuestMachine::VmResult result) {
            switch (result.error) {
            case E::none:return m.write_register(0,result.address);
            case E::invalid:return error(EINVAL);
            case E::no_memory:return error(ENOMEM);
            case E::busy:return error(EBUSY);
            case E::exists:return error(EEXIST);
            case E::protection:return error(EACCES);
            }
            return false;
        };
        const auto permissions=[](Word prot) {
            // Linux/Bionic PROT_READ, PROT_WRITE, PROT_EXEC (not host flags).
            return swordfare::cpu::Permissions{bool(prot&1),bool(prot&2),bool(prot&4)};
        };
        if (name=="mmap" || name=="mmap64") {
            constexpr Word private_anon=0x22, no_replace=0x100000;
            const Word prot=arg(2),flags=arg(3);
            if (prot&~Word{7} || !arg(1) || arg(5)%GuestMachine::vm_page_size) return error(EINVAL);
            if ((flags&~no_replace)!=private_anon) return error(ENOTSUP);
            return reply(m.map_anonymous(arg(0),arg(1),permissions(prot),bool(flags&no_replace)));
        }
        if (name=="munmap") return reply({0,m.unmap_anonymous(arg(0),arg(1))});
        if (name=="mprotect") {
            if (arg(2)&~Word{7}) return error(EINVAL);
            return reply({0,m.protect_anonymous(arg(0),arg(1),permissions(arg(2)))});
        }
        if (name=="mremap") {
            if (arg(3)&~Word{1}) return error(ENOTSUP); // Only MREMAP_MAYMOVE.
            return reply(m.remap_anonymous(arg(0),arg(1),arg(2),bool(arg(3))));
        }
        return false;
    }

    bool dispatch(const std::string& name, GuestMachine& m) {
        if (name=="strerror_r") {
            // Bionic imports the POSIX int-returning symbol, never glibc's
            // pointer-returning GNU overload. Copy into guest storage.
            const auto code=static_cast<int>(m.read_register(0));
            const Word dest=m.read_register(1),capacity=m.read_register(2);
            if (!capacity) return m.write_register(0,ERANGE);
            const auto message=std::error_code(code,std::generic_category()).message();
            const auto count=std::min<Word>(capacity-1,message.size());
            if (!m.can_write(dest,count+1)) return m.write_register(0,EFAULT);
            const char nul=0;
            return (!count || m.write(dest,message.data(),count)) &&
                m.write(dest+count,&nul,1) && m.write_register(0,count<message.size()?ERANGE:0);
        }
        if (name=="socket") {
            // This guest backend is offline. Do not create host sockets
            // or let guest debug services bind host loopback ports.
            constexpr std::uint32_t denied=EAFNOSUPPORT;
            return m.write(m.errno_address(heap_base),&denied,sizeof denied) &&
                m.write_register(0,Word(-1));
        }
        if (name=="sigemptyset" || name=="sigfillset" ||
            name=="sigaltstack" || name=="sigaction" || name=="raise") {
            const auto error=[&](std::uint32_t value) {
                return m.write(m.errno_address(heap_base),&value,sizeof value) &&
                    m.write_register(0,Word(-1));
            };
            if (name=="sigemptyset" || name=="sigfillset") {
                // Bionic AArch64 sigset_t holds all 64 signal bits.
                const auto dest=m.read_register(0);
                if (!m.can_write(dest,8)) return error(EFAULT);
                return store_word(m,dest,name=="sigfillset"?UINT64_MAX:0) && m.write_register(0,0);
            }
            // Optional guest crash capture may continue without a signal
            // handler. Never register guest addresses with host sigaction,
            // replace the host's stack, or report a fake installation.
            if (!signals_unavailable_reported) {
                std::cerr<<"Android guest signals are unavailable; Swordfare retains crash reporting\n";
                signals_unavailable_reported=true;
            }
            return error(ENOSYS);
        }
        if (name=="getenv") {
            std::string key;
            if (!get_string(m,m.read_register(0),key,4096)) {
                failure="invalid guest getenv name";
                return false;
            }
            for (std::size_t i=0;i<guest_environment.size();++i)
                if (key==guest_environment[i].first) return m.write_register(0,environment_base+i*256);
            return m.write_register(0,0); // Unset inside this guest, regardless of the host.
        }
        if (name=="mmap" || name=="mmap64" || name=="munmap" || name=="mprotect" || name=="mremap")
            return memory_call(name,m);
        if (const auto unavailable=unavailable_media_result(name)) {
            if (!media_unavailable_reported) {
                std::cerr<<"MediaNDK decoding is unavailable in the desktop guest\n";
                media_unavailable_reported=true;
            }
            return m.write_register(0,*unavailable);
        }
        if (name=="__cxa_thread_atexit_impl") {
            const Word fn=m.read_register(0), id=m.current_thread();
            if (!id || !m.can_execute(fn,4)) return m.write_register(0,Word(-1));
            auto& list=thread_atexit_[id];
            if (list.size()>=4096) return m.write_register(0,Word(-1));
            // Guest DSOs stay mapped until process exit; callbacks always
            // execute on the guest thread that owns the thread-local object.
            list.push_back({fn,m.read_register(1),m.read_register(2)});
            return m.write_register(0,0);
        }
        if (name=="dlopen") {
            std::string lib;
            if (!get_string(m,m.read_register(0),lib,256)) return m.write_register(0,0);
            if (swordfare::sre::GameplayHooks::runtime_library(lib) ||
                lib=="/data/data/net.kiwi.launcher/cache/libGlossHook.so")
                return m.write_register(0,dl_hook_token);
            return m.write_register(0,lib=="libswordigo.so"?dl_stock_token:0);
        }
        if (name=="dlsym") {
            const auto handle=m.read_register(0);
            std::string symbol;
            if (!get_string(m,m.read_register(1),symbol,256)) return m.write_register(0,0);
            std::optional<Word> addr;
            if (!handle || handle==dl_stock_token) addr=gameplay_hooks.stock_symbol(symbol);
            if (!addr && (!handle || handle==dl_hook_token)) addr=gameplay_hooks.resolve(symbol);
            return m.write_register(0,addr.value_or(0));
        }
        if (name=="dladdr") return guest_dladdr.dispatch(m);
        if (name=="dlclose") {
            const auto handle=m.read_register(0);
            return m.write_register(0,(handle==dl_hook_token || handle==dl_stock_token)?0:UINT64_MAX);
        }
        if (name=="clock_gettime") {
            const auto id=static_cast<std::int32_t>(m.read_register(0));
            const Word out=m.read_register(1);
            const auto fail=[&](std::uint32_t error){
                return m.write(m.errno_address(heap_base),&error,sizeof error) && m.write_register(0,UINT64_MAX);
            };
            using swordfare::host::GuestClock;
            switch (static_cast<GuestClock>(id)) {
                case GuestClock::RealTime: case GuestClock::Monotonic: case GuestClock::BootTime:
                case GuestClock::ProcessCpu: case GuestClock::ThreadCpu: break;
                default: return fail(EINVAL);
            }
            if (!m.can_write(out,16)) return fail(EFAULT);
            swordfare::host::ClockValue now;
            if (const int err=swordfare::host::clock_time(static_cast<GuestClock>(id),now)) return fail(err);
            return store_word(m,out,now.seconds) && store_word(m,out+8,now.nanoseconds) && m.write_register(0,0);
        }
        if (name=="__register_atfork") {
            // The guest has no fork service. Registrations are scoped to the
            // guest DSO and never forwarded to the launcher's pthread runtime.
            if (fork_callbacks_.size()>=4096) return m.write_register(0,ENOMEM);
            fork_callbacks_.push_back({m.read_register(0),m.read_register(1),m.read_register(2),m.read_register(3)});
            return m.write_register(0,0);
        }
        if (name=="__cxa_finalize") return finalize_guest(m,m.read_register(0));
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
                graphics->Available(symbol) ? it->second : 0);
        }
        if (swordfare::audio::GuestOpenAL::Supports(name)) {
            if (audio.Dispatch(name,m)) return true;
            failure = "guest OpenAL call rejected: " + name;
            return false;
        }
        if (swordfare::platform::has_guest_numeric_import(name))
            return swordfare::platform::dispatch_guest_numeric(name,m,m.errno_address(heap_base));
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
        if (auto service=pthreads.dispatch(name)) return (*service)(m);
        if (name=="pthread_create" || name=="pthread_join" || name=="pthread_detach" || name=="pthread_self")
            return thread_call(name,m);
        if (name=="pthread_mutexattr_init" || name=="pthread_mutexattr_destroy" ||
            name=="pthread_mutexattr_settype" || name=="pthread_mutexattr_gettype") {
            const Word attr=m.read_register(0),arg=m.read_register(1);
            const auto result=[&](int value){return m.write_register(0,value);};
            std::uint32_t type=0;
            if (!attr || attr%4 || !m.can_write(attr,4)) return result(EINVAL);
            if (name=="pthread_mutexattr_init") return m.write(attr,&type,4) && result(0);
            if (!m.read(attr,&type,4) || type>2) return result(EINVAL);
            if (name=="pthread_mutexattr_gettype")
                return m.can_write(arg,4) ? m.write(arg,&type,4) && result(0) : result(EINVAL);
            if (name=="pthread_mutexattr_destroy") type=UINT32_MAX;
            else {
                if (arg>2) return result(EINVAL);
                type=static_cast<std::uint32_t>(arg);
            }
            return m.write(attr,&type,4) && result(0);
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
            keys.emplace(key,ThreadKey{m.read_register(1),{}});
            return m.write_register(0,0);
        }
        if (name == "pthread_key_delete" || name == "pthread_getspecific" ||
            name == "pthread_setspecific") {
            const auto key = static_cast<std::uint32_t>(m.read_register(0));
            const auto it = keys.find(key);
            if (name=="pthread_getspecific") {
                if (it==keys.end()) return m.write_register(0,0);
                const auto value=it->second.values.find(m.current_thread());
                return m.write_register(0,value==it->second.values.end()?0:value->second);
            }
            if (it == keys.end()) return m.write_register(0,EINVAL);
            if (name == "pthread_key_delete") keys.erase(it);
            else it->second.values[m.current_thread()]=m.read_register(1);
            return m.write_register(0,0);
        }
        if (name=="pthread_cond_init" || name=="pthread_cond_destroy" || name=="pthread_cond_wait" ||
            name=="pthread_cond_timedwait" || name=="pthread_cond_signal" || name=="pthread_cond_broadcast" ||
            name=="pthread_condattr_init" || name=="pthread_condattr_destroy" ||
            name=="pthread_condattr_setclock" || name=="pthread_condattr_getclock")
            return condition(name,m);
        if (name == "pthread_once") {
            const Word control = m.read_register(0);
            const Word fn = m.read_register(1);
            std::uint32_t state = 0;
            if (control % 4 || !m.read(control, &state, sizeof state) || state > 2)
                return false;
            if (state == 2) return m.write_register(0, 0);
            if (state==1) {
                const auto owner=once_owners.find(control);
                if (owner==once_owners.end() || owner->second==m.current_thread()) {
                    failure="invalid or recursive pthread_once";return false;
                }
                return m.retry_import_after_yield();
            }
            state=1;
            if (!m.write(control,&state,sizeof state)) return false;
            once_owners[control]=m.current_thread();
            if (m.schedule_callback(fn, {}, [this,control](GuestMachine& cpu) {
                once_owners.erase(control);
                const std::uint32_t complete = 2;
                return cpu.write(control,&complete,sizeof complete) && cpu.write_register(0,0);
            })) return true;
            once_owners.erase(control);
            state = 0;
            m.write(control, &state, sizeof state);
            return false;
        }
        if (name == "__cxa_atexit") {
            if (atexit_.size() >= 4096 || !m.read_register(0)) return false;
            atexit_.push_back({m.read_register(0), m.read_register(1), m.read_register(2)});
            return m.write_register(0, 0);
        }
        if (name=="android_get_device_api_level")
            return m.write_register(0,swordfare::android::device::sdk);
        if (name == "__system_property_get") {
            std::string key;
            if (!get_string(m, m.read_register(0), key, 128)) return false;
            const std::string value(swordfare::android::device::property(key));
            return m.write(m.read_register(1),value.c_str(),value.size()+1) &&
                   m.write_register(0,value.size());
        }
        if (name == "perror") {
            std::string label;
            std::uint32_t code;
            if ((m.read_register(0) && !get_string(m,m.read_register(0),label,4096)) ||
                !m.read(m.errno_address(heap_base),&code,sizeof code)) return false;
            const auto message=(label.empty()?"":label+": ")+"guest errno "+std::to_string(code);
            return human_logs ? SessionLog::emit("E","Guest","perror",message)
                              : guest_console(true,message+"\n");
        }
        if (name=="srand") {
            return ::srandom_r(static_cast<unsigned>(m.read_register(0)),&rng)==0;
        }
        if (name == "rand") {
            std::int32_t value = 0;
            return ::random_r(&rng,&value) == 0 && m.write_register(0,static_cast<Word>(value));
        }
        if (name == "getpid") return m.write_register(0, swordfare::host::process_id());
        if (name == "syscall") {
            const Word nr = m.read_register(0);
            if (nr == 178) { // Android AArch64 __NR_gettid.
                // Preserve main's existing getpid/gettid equality. Workers
                // have distinct virtual IDs and never create host threads.
                const Word id=m.current_thread();
                return m.write_register(0,id==1 ? swordfare::host::process_id() : id);
            }
            if (nr==222) return memory_call("mmap",m,1);
            if (nr==215) return memory_call("munmap",m,1);
            if (nr==226) return memory_call("mprotect",m,1);
            if (nr==216) return memory_call("mremap",m,1);
            if (nr==278) { // Android AArch64 __NR_getrandom, not a general syscall passthrough.
                const Word dest=m.read_register(1), requested=m.read_register(2), flags=m.read_register(3);
                const auto fail=[&](std::uint32_t code) {
                    return m.write(m.errno_address(heap_base),&code,sizeof code) &&
                        m.write_register(0,Word(-1));
                };
                constexpr auto supported_flags=swordfare::host::guest_random_nonblock |
                    swordfare::host::guest_random_entropy_pool;
                if (flags & ~Word{supported_flags}) return fail(EINVAL);
                std::array<std::uint8_t,4096> buffer{};
                const auto size=std::min<Word>(requested,buffer.size());
                if (size && !m.can_write(dest,size)) return fail(EFAULT);
                // Linux permits short reads. Return the actual count so the
                // guest can retry, and never substitute deterministic data.
                const auto read=swordfare::host::kernel_random(buffer.data(),size,static_cast<unsigned>(flags));
                if (read.error) return fail(read.error);
                return (!read.bytes || m.write(dest,buffer.data(),read.bytes)) && m.write_register(0,read.bytes);
            }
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
        if (name=="localtime" || name=="localtime_r") {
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
                return m.write(m.errno_address(heap_base), &code, sizeof code) && m.write_register(0, 0);
            }
            constexpr Word local_result=io_base+1024;
            constexpr Word zone=local_result+sizeof(GuestTm);
            const Word result=name=="localtime_r"?m.read_register(1):local_result;
            if (!m.can_write(result,sizeof(GuestTm))) {
                const std::uint32_t fault=EFAULT;
                return m.write(m.errno_address(heap_base),&fault,sizeof fault) && m.write_register(0,0);
            }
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
        if (name=="android_set_abort_message") {
            std::string value;
            if (m.read_register(0) && !get_string(m,m.read_register(0),value,1024)) return false;
            for (char& c:value) if (static_cast<unsigned char>(c)<32 || c==127) c=' ';
            guest_abort_message=std::move(value);return true;
        }
        if (name == "abort" || name == "__assert2" || name == "__stack_chk_fail") {
            failure = "guest requested abort via " + name;
            if (!guest_abort_message.empty()) failure+=": "+guest_abort_message;
            return false;
        }
        failure = "unsupported Android import: " + name;
        return false;
    }

    bool prepare_guest_threads() {
        if (threads_ready) return true;
        for (std::size_t i=0;i<thread_slots;++i) {
            const Word slot=thread_area+i*thread_stride;
            // The page below each stack is unmapped. TLS is a separate mapping.
            if (!guest.map_region(slot+4096,thread_stack_limit,{true,true,false}) ||
                !guest.map_region(slot+thread_tls_offset,4096,{true,true,false})) return false;
        }
        threads_ready=true;
        return true;
    }

    void reclaim_thread(std::size_t slot) {
        const Word id=threads[slot].id;
        if (id && guest.release_thread(id)) {
            for (auto& key:keys) key.second.values.erase(id);
            thread_atexit_.erase(id);
            threads[slot]={};
        }
    }

    bool thread_call(const std::string& name,GuestMachine& m) {
        const Word first=m.read_register(0), second=m.read_register(1);
        const auto result=[&](Word value){return m.write_register(0,value);};
        if (name=="pthread_self") return result(m.current_thread());
        if (name=="pthread_join" || name=="pthread_detach") {
            if (name=="pthread_join" && first==m.current_thread()) return result(EDEADLK);
            for (std::size_t i=0;i<threads.size();++i) {
                auto& thread=threads[i];
                if (!thread.id || first!=thread.id) continue;
                if (thread.detached) return result(EINVAL);
                if (name=="pthread_detach") {
                    if (thread.joiner) return result(EINVAL);
                    thread.detached=true;
                    reclaim_thread(i);
                    return result(0);
                }
                if (second && !m.can_write(second,8)) return result(EINVAL);
                if (thread.joiner && thread.joiner!=m.current_thread()) return result(EINVAL);
                if (const auto value=m.thread_result(first)) {
                    if (second && !store_word(m,second,*value)) return false;
                    reclaim_thread(i);
                    return result(0);
                }
                thread.joiner=m.current_thread();
                return m.park_import();
            }
            return result(ESRCH);
        }
        if (!threads_ready) return result(EAGAIN);
        if (!first || first%8 || !m.can_write(first,8)) return result(EINVAL);
        const auto attr=pthreads.decode_attr(second);
        if (!attr || attr->stack_base || attr->stack_size<16 ||
            attr->stack_size>thread_stack_limit || attr->guard_size>4096) return result(EINVAL);
        for (std::size_t i=0;i<threads.size();++i) {
            if (threads[i].detached) reclaim_thread(i);
            if (threads[i].id) continue;
            const Word slot=thread_area+i*thread_stride, tls=slot+thread_tls_offset;
            const Word top=(slot+4096+attr->stack_size)&~Word{15};
            const std::array<std::uint8_t,4096> zero{};
            if (!m.write(tls,zero.data(),zero.size()) || !store_word(m,tls+40,thread_guard)) return false;
            for (Word at=slot+4096;at<top;) {
                const auto n=std::min<Word>(zero.size(),top-at);
                if (!m.write(at,zero.data(),n)) return false;
                at+=n;
            }
            constexpr Word errno_offset=0x100;
            if (next_thread>=INT32_MAX) return result(EAGAIN);
            const Word id=next_thread++, fn=m.read_register(2), arg=m.read_register(3);
            if (!fn || fn%4) return result(EINVAL);
            if (!m.start_thread(id,fn,arg,top,tls,tls+errno_offset,
                    [this,i](GuestMachine& cpu) {return run_worker_destructor(i,cpu);}))
                return result(EINVAL);
            threads[i]={id,0,attr->detached,{},{},0,0};
            return store_word(m,first,id) && result(0);
        }
        return result(EAGAIN);
    }

    bool run_worker_destructor(std::size_t slot,GuestMachine& m) {
        auto& thread=threads[slot];
        if (auto it=thread_atexit_.find(thread.id);it!=thread_atexit_.end() && !it->second.empty()) {
            if (++thread.tls_cleanup_count>4096) return false;
            const auto entry=it->second.back();
            it->second.pop_back();
            return m.schedule_callback(entry.fn,{entry.arg},[](GuestMachine&){return true;});
        }
        for (;;) {
            if (thread.cleanup_next==thread.cleanup_keys.size()) {
                if (thread.cleanup_pass==4) {
                    if (thread.joiner) m.wake_thread(thread.joiner);
                    return true;
                }
                ++thread.cleanup_pass;
                thread.cleanup_next=0;
                thread.cleanup_keys.clear();
                for (const auto& [key,state]:keys) {
                    const auto value=state.values.find(thread.id);
                    if (state.destructor && value!=state.values.end() && value->second)
                        thread.cleanup_keys.push_back(key);
                }
                if (thread.cleanup_keys.empty()) {
                    if (thread.joiner) m.wake_thread(thread.joiner);
                    return true;
                }
            }
            const auto it=keys.find(thread.cleanup_keys[thread.cleanup_next++]);
            if (it==keys.end() || !it->second.destructor) continue;
            const auto value=it->second.values.find(thread.id);
            if (value==it->second.values.end() || !value->second) continue;
            const Word arg=value->second;
            value->second=0;
            return m.schedule_callback(it->second.destructor,{arg},[](GuestMachine&){return true;});
        }
    }

    bool wait_mutex(Word address,GuestMachine& m) {
        mutex_waiters[address].insert(m.current_thread());
        return m.park_import();
    }
    void notify_mutex(Word address,GuestMachine& m) {
        const auto it=mutex_waiters.find(address);
        if (it==mutex_waiters.end()) return;
        for (const auto id:it->second) m.wake_thread(id);
        mutex_waiters.erase(it);
    }

    bool condition(std::string_view name,GuestMachine& m) {
        using Clock=GuestMachine::WaitClock;
        const Word cond=m.read_register(0),arg=m.read_register(1),tid=m.current_thread();
        const auto result=[&](int value){return m.write_register(0,value);};
        if (name.compare(0,16,"pthread_condattr")==0) {
            Word flags=0;
            if (!cond || cond%8 || !m.can_write(cond,8)) return result(EINVAL);
            if (name=="pthread_condattr_init") return store_word(m,cond,0) && result(0);
            if (!m.read(cond,&flags,sizeof flags) || flags>3) return result(EINVAL);
            if (name=="pthread_condattr_destroy") return store_word(m,cond,0xdeada11d) && result(0);
            if (name=="pthread_condattr_setclock") {
                if (arg>1) return result(EINVAL);
                return store_word(m,cond,(flags&1)|(arg<<1)) && result(0);
            }
            const std::uint32_t clock=(flags>>1)&1;
            return m.can_write(arg,4) ? m.write(arg,&clock,4) && result(0) : result(EINVAL);
        }

        // Bionic LP64 pthread_cond_t: 32-bit sequence/flags, 32-bit
        // waiter count and 40 reserved bytes. Track waiters in the guest
        // scheduler, not via a native futex or pthread object.
        std::array<std::uint32_t,2> image{};
        if (!cond || cond%4 || !m.can_write(cond,48) || !m.read(cond,image.data(),sizeof image))
            return result(EINVAL);
        const auto queued=[&] {
            return std::count_if(condition_waiters.begin(),condition_waiters.end(),
                                 [&](const auto& w){return w.condition==cond;});
        };
        const auto publish=[&] {
            image[1]=static_cast<std::uint32_t>(queued());
            return m.write(cond,image.data(),sizeof image);
        };
        if (name=="pthread_cond_init") {
            if (queued()) return result(EBUSY);
            Word attr=0;
            if (arg && (arg%8 || !m.read(arg,&attr,8) || attr>3)) return result(EINVAL);
            if (attr&1) return result(ENOTSUP); // no process-shared guest address spaces
            image[0]=static_cast<std::uint32_t>(attr&2);
            return publish() && result(0);
        }
        if (image[0]==0xdeadc04d) return result(EINVAL);
        if (image[0]&1) return result(ENOTSUP);
        if (name=="pthread_cond_destroy") {
            if (queued()) return result(EBUSY);
            image[0]=0xdeadc04d;
            return publish() && result(0);
        }
        if (name=="pthread_cond_signal" || name=="pthread_cond_broadcast") {
            bool signalled=false;
            const auto now=Clock::now();
            for (auto& waiter:condition_waiters) {
                if (waiter.condition!=cond || waiter.outcome) continue;
                if (waiter.deadline && *waiter.deadline<=now) {
                    waiter.outcome=ETIMEDOUT;
                    m.wake_thread(waiter.thread);
                } else if (!signalled || name=="pthread_cond_broadcast") {
                    waiter.outcome=0;
                    m.wake_thread(waiter.thread);
                    signalled=true;
                }
            }
            if (signalled) image[0]+=4; // preserve the low flag bits
            return publish() && result(0);
        }

        auto waiter=std::find_if(condition_waiters.begin(),condition_waiters.end(),
                                 [&](const auto& w){return w.thread==tid;});
        const auto owner=locks.find(arg);
        if (waiter!=condition_waiters.end()) {
            if (waiter->condition!=cond || waiter->mutex!=arg) return result(EINVAL);
            if (!waiter->outcome) {
                if (!waiter->deadline || *waiter->deadline>Clock::now())
                    return m.park_import(waiter->deadline);
                waiter->outcome=ETIMEDOUT;
            }
            if (owner!=locks.end()) return wait_mutex(arg,m);
            const int outcome=*waiter->outcome;
            // The caller must own its original mutex again before either a
            // normal wake or timeout is published to the guest.
            if (!mutex("pthread_mutex_lock",m,arg) || m.read_register(0)) return false;
            condition_waiters.erase(waiter);
            return publish() && result(outcome);
        }
        if (owner==locks.end() || owner->second.owner!=tid) return result(EPERM);
        if (owner->second.depth!=1) return result(EINVAL);

        std::optional<Clock::time_point> deadline;
        if (name=="pthread_cond_timedwait") {
            std::array<std::int64_t,2> abs{};
            const Word ptr=m.read_register(2);
            if (!ptr || !m.read(ptr,abs.data(),sizeof abs) || abs[1]<0 || abs[1]>=1'000'000'000)
                return result(EINVAL);
            const auto now=Clock::now();
            using swordfare::host::GuestClock;
            swordfare::host::ClockValue guest_now;
            if (const int err=swordfare::host::clock_time((image[0]&2)?GuestClock::Monotonic:GuestClock::RealTime,guest_now))
                return result(err);
            if (abs[0]<guest_now.seconds || (abs[0]==guest_now.seconds && abs[1]<=guest_now.nanoseconds)) {
                deadline=now;
            } else {
                // Convert the two guest ABI clocks explicitly; do not assume
                // steady_clock shares the host CLOCK_MONOTONIC epoch.
                using Seconds=std::chrono::duration<long double>;
                const Seconds delay((static_cast<long double>(abs[0])-guest_now.seconds) +
                                    (abs[1]-guest_now.nanoseconds)/1'000'000'000.L);
                deadline=delay>=Clock::time_point::max()-now?Clock::time_point::max():
                    now+std::chrono::ceil<Clock::duration>(delay);
            }
        }
        condition_waiters.push_back({tid,cond,arg,deadline,{}});
        // Cooperative dispatch is atomic: publish the waiter and release
        // the mutex before another guest thread is allowed to signal.
        if (!publish() || !mutex("pthread_mutex_unlock",m,arg) || m.read_register(0))
            return false;
        return m.write_register(0,cond) && m.park_import(deadline);
    }

    bool mutex(std::string_view name, GuestMachine& m,Word explicit_address=0) {
        const Word address = explicit_address?explicit_address:m.read_register(0);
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
        const auto depth = it == locks.end() ? 0u : it->second.depth;
        const Word owner=it == locks.end()?0:it->second.owner;
        if (name == "pthread_mutex_lock") {
            if (owner && owner!=m.current_thread()) return wait_mutex(address,m);
            if (depth && type == 0) { failure = "mutex would block single guest thread"; return false; }
            if (depth && type == 0x8000) return m.write_register(0, EDEADLK);
            if (depth >= 2048) return m.write_register(0, EAGAIN);
            const auto locked = static_cast<std::uint16_t>(type | 1 | (depth << 2));
            if (!m.write(address, &locked, sizeof locked)) return false;
            locks[address] = {m.current_thread(),depth+1};
        } else if (name == "pthread_mutex_unlock") {
            if (!depth || owner!=m.current_thread()) return m.write_register(0, EPERM);
            const auto unlocked = static_cast<std::uint16_t>(
                type | (depth > 1 ? 1 | ((depth - 2) << 2) : 0));
            if (!m.write(address, &unlocked, sizeof unlocked)) return false;
            if (depth == 1) {
                locks.erase(address);
                notify_mutex(address,m);
            } else --it->second.depth;
        } else {
            if (depth) return m.write_register(0, EBUSY);
            const std::uint16_t destroyed = 0xffff;
            if (!m.write(address, &destroyed, sizeof destroyed)) return false;
        }
        return m.write_register(0, 0);
    }

    bool retain_stock_jni(const swordfare::loader::Plan& image) {
        jni_stock_base=image.base;
        for (const auto& symbol:image.exports) {
            if (symbol.type!=2 || symbol.name.compare(0,26,"Java_com_touchfoo_swordigo")!=0) continue;
            const auto [it,inserted]=stock_jni.emplace(symbol.name,symbol.address);
            if (!inserted && it->second!=symbol.address) return false;
        }
        return !stock_jni.empty();
    }

    Word jni_entry(Word base,std::string_view name) const {
        const auto it=stock_jni.find(name);
        if (base!=jni_stock_base || it==stock_jni.end())
            throw std::runtime_error("Missing guest JNI export: "+std::string(name));
        return it->second;
    }

    bool resize(Word base) {
        int width = 0, height = 0;
        std::string error;
        if (!context->RefreshCanvas(error)) {
            std::cerr<<"Legacy: "<<error<<"; restoring native render size\n";
            if (!context->SetCanvas(100,100,error)) return false;
        }
        if (!context->RenderSize(width,height)) return false;
        // Experimental engines can rasterize fonts and build caches on the
        // first resize. Keep a finite startup budget; leave stock and later
        // interactive resizes on the existing limit.
        const Word budget=experimental_guest ? (first_viewport?1'600'000'000:400'000'000) : 40'000'000;
        first_viewport=false;
        return call("Native.setApplicationViewSize", 0, jni_entry(base,"Java_com_touchfoo_swordigo_Native_setApplicationViewSize"),
                    {jni_base,native_class,static_cast<Word>(width),static_cast<Word>(height),tablet_hud?1ull:0ull,0,0},
                    {},budget);
    }

    using Clock=std::chrono::steady_clock;
    struct FrameTimes { double input=0, update=0, draw=0, present=0, total=0; };
    static double elapsed_ms(Clock::time_point a,Clock::time_point b) {
        return std::chrono::duration<double,std::milli>(b-a).count();
    }
    static void report_timings(const std::vector<FrameTimes>& samples,std::size_t first,
                               std::size_t last,const char* label) {
        std::vector<double> time;
        time.reserve(last-first);
        FrameTimes mean{};
        double worst_update=0;
        std::size_t worst_at=first;
        for(std::size_t i=first;i<last;++i) {
            const auto& x=samples[i];
            if(x.update>worst_update){worst_update=x.update;worst_at=i;}
            mean.input+=x.input;mean.draw+=x.draw;mean.update+=x.update;mean.present+=x.present;
            time.push_back(x.total);
        }
        std::sort(time.begin(),time.end());
        const auto n=time.size();
        std::cout << "perf_"<<label<<" frames="<<n<<" p50_ms="<<time[n/2]
                  <<" p95_ms="<<time[(n-1)*95/100]<<" p99_ms="<<time[(n-1)*99/100]
                  <<" max_ms="<<time.back()<<" mean_input_ms="<<mean.input/n
                  <<" mean_update_ms="<<mean.update/n<<" mean_draw_ms="<<mean.draw/n
                  <<" mean_present_ms="<<mean.present/n<<" worst_update_frame="<<worst_at
                  <<" worst_update_ms="<<worst_update<<"\n";
    }

    bool game_update_callbacks(std::uint32_t event, Word delta_bits) {
        for (const auto& callback : sre_hooks) {
            if (callback.event!=event) continue;
            if (!call("SRE lifecycle callback",event,callback.address,{}, {delta_bits},1'000'000))
                return false;
            ++sre_callbacks_run;
        }
        return true;
    }

    bool can_draw_frame(Word base, float delta = 1.0f / 60.0f,FrameTimes* profile=nullptr,std::size_t pc_frame=SIZE_MAX) {
        std::uint32_t bits;
        std::memcpy(&bits, &delta, sizeof bits);
        const auto start=profile?Clock::now():Clock::time_point{};
        if (!game_update_callbacks(SWORDF_SRE_BEFORE_UPDATE_V1,bits)) return false;
        if (!call("Native.updateApplication", 0, jni_entry(base,"Java_com_touchfoo_swordigo_Native_updateApplication"), {jni_base,native_class}, {bits}, 400'000'000))
            return false;
        if (!stock_controls.update(control_invoke())) return false;
        const auto after_update=profile?Clock::now():Clock::time_point{};
        if (pc_frame!=SIZE_MAX && elapsed_ms(start,after_update)>30.0) {
            const auto report=guest.recent_pc_profile();
            std::cout<<"pc_profile frame="<<pc_frame<<" update_ms="<<elapsed_ms(start,after_update)
                     <<" ticksamples="<<report.total_samples<<" retained="<<report.retained_samples<<"\n";
            std::size_t shown=0;
            for (const auto& row:guest.recent_import_times()) {
                if (shown++==10) break;
                const auto n=bound_names.find(row.gate);
                std::cout<<"  host_gate="<<(n==bound_names.end()?"JNI/VM":n->second)
                         <<" calls="<<row.calls<<" ms="<<row.nanoseconds/1e6<<"\n";
            }
            for (const auto& sample:report.sites) {
                if (sample.pc==0) break;
                std::cout<<"  pc=0x"<<std::hex<<sample.pc<<std::dec<<" count="<<sample.count<<"\n";
            }
        }
        if (!game_update_callbacks(SWORDF_SRE_AFTER_UPDATE_V1,bits)) return false;
        if (!stock_controls.draw_with_touch_hud(control_invoke(),[&] {
            return call("Native.drawApplication",0,
                jni_entry(base,"Java_com_touchfoo_swordigo_Native_drawApplication"),{jni_base,native_class});
        })) return false;
        if (profile) {
            profile->update=elapsed_ms(start,after_update);
            profile->draw=elapsed_ms(after_update,Clock::now());
        }
        return true;
    }

    bool send_touch(Word base, Word phase, float x, float y, float previous_x, float previous_y,
                    Word id = 1,int height_override = 0) {
        int width = 0, height = height_override;
        if (!height && !context->RenderSize(width,height)) return false;
        y = static_cast<float>(height) - y;
        previous_y = static_cast<float>(height) - previous_y;
        auto bits = [](auto value) {
            Word result = 0;
            std::memcpy(&result, &value, sizeof value);
            return result;
        };
        if (!stock_controls.pointer(phase,id,control_invoke())) return false;
        const double time = static_cast<double>(SDL_GetTicksNS()) / 1e9;
        Word taps=0;
        if (id && id<=tap_candidates.size()) {
            auto& tap=tap_candidates[id-1];
            // Stock Android GameView keeps tapCount on release, unless the
            // pointer moved more than 70 px or stayed down over two seconds.
            if (phase==1) tap={x,y,time,true};
            if (tap.eligible &&
                (std::hypot(x-tap.x,y-tap.y)>70.f || time-tap.start>2.0))
                tap.eligible=false;
            if (phase!=3 && tap.eligible) taps=1;
            if (phase==2 || phase==3) tap={};
        }
        return call("Native.handleTouchEvent", 0, jni_entry(base,"Java_com_touchfoo_swordigo_Native_handleTouchEvent"),
                    {jni_base,native_class,phase,id,taps},
                    {bits(time),bits(x),bits(y),bits(previous_x),bits(previous_y)},
                    experimental_guest ? 400'000'000 : 40'000'000);
    }

    bool notify_text(Word base,const std::string& value) {
        const Word ref=android->begin_text_callback(value,jni_text_scratch,4096);
        if (!ref) return false;
        const bool ok=call("Native.textInputTextDidChange",0,
            jni_entry(base,"Java_com_touchfoo_swordigo_Native_textInputTextDidChange"),
            {jni_base,native_class,ref});
        android->end_text_callback(ref);
        if (ok) ++text_changed;
        return ok;
    }

    bool text_event(Word base,const SDL_Event& event) {
        if (!text_entry.active()) return true;
        if (event.type==SDL_EVENT_TEXT_INPUT)
            return !event.text.text || !text_entry.replace(event.text.text) ||
                   notify_text(base,text_entry.text());
        if (event.type!=SDL_EVENT_KEY_DOWN) return true;
        const auto key=event.key.key;
        const bool shortcut=(event.key.mod & (SDL_KMOD_CTRL|SDL_KMOD_GUI)) &&
                            !(event.key.mod & SDL_KMOD_ALT);
        const bool selecting=event.key.mod & SDL_KMOD_SHIFT;
        if (key==SDLK_RETURN || key==SDLK_KP_ENTER || key==SDLK_ESCAPE) {
            if (event.key.repeat) return true;
            const auto opening=text_opened;
            const auto previous=text_entry.original();
            if (key==SDLK_ESCAPE && previous!=text_entry.text() && !notify_text(base,previous))
                return false;
            if (!text_entry.active() || opening!=text_opened) return true;
            if (key==SDLK_ESCAPE)
                return call("Native.handleBackButtonPress",0,
                    jni_entry(base,"Java_com_touchfoo_swordigo_Native_handleBackButtonPress"),
                    {jni_base,native_class});
            // The native delegate may reject Return; only its stopTextInput
            // callback releases SDL focus. Do not force the field closed.
            const bool ok=call("Native.textInputDidFinish",0,
                jni_entry(base,"Java_com_touchfoo_swordigo_Native_textInputDidFinish"),
                {jni_base,native_class});
            if (ok) ++text_finished;
            return ok;
        }
        if (shortcut && key==SDLK_A) {text_entry.select_all();return true;}
        if (shortcut && (key==SDLK_C || key==SDLK_X)) {
            const auto selection=text_entry.selection();
            if (selection.empty() || !SDL_SetClipboardText(selection.c_str()) || key==SDLK_C)
                return true;
            return !text_entry.replace({}) || notify_text(base,text_entry.text());
        }
        if (shortcut && key==SDLK_V) {
            std::unique_ptr<char,decltype(&SDL_free)> paste(SDL_GetClipboardText(),SDL_free);
            return !paste || !*paste || !text_entry.replace(paste.get()) ||
                   notify_text(base,text_entry.text());
        }
        if (key==SDLK_BACKSPACE || key==SDLK_DELETE)
            return !text_entry.erase(key==SDLK_BACKSPACE) || notify_text(base,text_entry.text());
        if (key==SDLK_LEFT || key==SDLK_RIGHT || key==SDLK_HOME || key==SDLK_END)
            text_entry.move(key==SDLK_LEFT || key==SDLK_HOME ? -1 : 1,selecting,
                            key==SDLK_HOME || key==SDLK_END);
        return true;
    }

    swordfare::desktop::StockControls::Invoke control_invoke() {
        return [this](const char* label,Word entry,const std::array<Word,8>& args) {
            return call(label,0,entry,args);
        };
    }
    bool clear_desktop_inputs() {
        desktop_bindings.cancel_all([](auto,bool){});
        return stock_controls.cancel(control_invoke());
    }
    bool desktop_key(Word base,SDL_KeyboardID device,SDL_Scancode physical,
                     SDL_Keycode key,bool down,SDL_Keymod mod) {
        if (text_entry.active()) return true;
        if (down && (mod&(SDL_KMOD_CTRL|SDL_KMOD_ALT|SDL_KMOD_GUI))) return true;
        if (!stock_controls.identified()) {
            return !down || key!=SDLK_ESCAPE || call("Native.handleBackButtonPress",0,
                jni_entry(base,"Java_com_touchfoo_swordigo_Native_handleBackButtonPress"),
                {jni_base,native_class});
        }
        auto invoke=control_invoke();
        if (down && (key==SDLK_RETURN || key==SDLK_KP_ENTER)) return stock_controls.skip(invoke);
        if (down && key==SDLK_BACKSPACE) return stock_controls.backspace(invoke);
        if (down && key>=SDLK_1 && key<=SDLK_4) return stock_controls.select_skill(key-SDLK_1,invoke);
        if (down && key>=SDLK_KP_1 && key<=SDLK_KP_4) return stock_controls.select_skill(key-SDLK_KP_1,invoke);
        bool ok=true;
        desktop_bindings.key(device,physical,key,down,[&](auto a,bool press) {
            ok=stock_controls.event(a,press,invoke);
        });
        return ok;
    }

    bool input_and_draw_loop(Word base) {
        const auto window = context->WindowId();
        bool quit = false, down = false, minimized = false;
        // SDL reports button events only for controllers that were opened.
        struct Gamepads {
            bool initialized=SDL_InitSubSystem(SDL_INIT_GAMEPAD);
            std::map<SDL_JoystickID,SDL_Gamepad*> devices;
            void add(SDL_JoystickID id) {
                if (initialized && !devices.count(id))
                    if (auto* pad=SDL_OpenGamepad(id)) devices.emplace(id,pad);
            }
            void remove(SDL_JoystickID id) {
                const auto it=devices.find(id);
                if (it==devices.end()) return;
                SDL_CloseGamepad(it->second);devices.erase(it);
            }
            ~Gamepads() {
                while (!devices.empty()) remove(devices.begin()->first);
                if (initialized) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
            }
        } gamepads;
        if (gamepads.initialized) {
            int n=0;
            auto* ids=SDL_GetGamepads(&n);
            if (ids) {
                for (int i=0;i<n;++i) gamepads.add(ids[i]);
                SDL_free(ids);
            }
        }
        int last_width=0,last_height=0,last_render_w=0,last_render_h=0;
        if (!context->DrawableSize(last_width,last_height) ||
            !context->RenderSize(last_render_w,last_render_h)) return false;
        struct Finger { Word id; float x,y; };
        std::map<std::pair<SDL_TouchID,SDL_FingerID>,Finger> fingers;
        float last_x = 0, last_y = 0;
        auto last = SDL_GetTicksNS();
        const auto cancel_input=[&]() {
            if (down && !send_touch(base,3,last_x,last_y,last_x,last_y,1,last_render_h)) return false;
            down=false;
            for (const auto& entry:fingers) {
                const auto& finger=entry.second;
                if (!send_touch(base,3,finger.x,finger.y,finger.x,finger.y,finger.id,last_render_h)) return false;
            }
            fingers.clear();
            return clear_desktop_inputs();
        };
        SDL_Window* text_window=SDL_GetWindowFromID(window);
        if (!text_window) return false;
        struct StopSdlText {
            SDL_Window* window;
            ~StopSdlText() { if (SDL_TextInputActive(window)) SDL_StopTextInput(window); }
        } stop_sdl_text{text_window};
        Word opened=0;
        bool attempted=false;
        bool text_focused=(SDL_GetWindowFlags(text_window)&SDL_WINDOW_INPUT_FOCUS)!=0;
        const auto sync_sdl_text=[&]() {
            if (opened!=text_opened) {
                // Release movement touches before arbitrary keys become text.
                opened=text_opened;
                attempted=false;
                if (text_entry.active() && !cancel_input()) return false;
            }
            const bool wanted=text_entry.active() && text_focused && !minimized;
            if (!wanted) {
                if (SDL_TextInputActive(text_window)) SDL_StopTextInput(text_window);
                attempted=false;
            } else if (!attempted && !SDL_TextInputActive(text_window)) {
                attempted=true;
                if (!SDL_StartTextInput(text_window))
                    std::cerr<<"Legacy text input: "<<SDL_GetError()<<'\n';
            }
            return true;
        };
        const char* stop_file=std::getenv("SWORDF_SESSION_STOP_FILE");
        const char* display_control=std::getenv("SWORDF_DISPLAY_CONTROL");
        const auto apply_display_command=[&]() {
            if (!display_control) return;
            const std::filesystem::path incoming(display_control);
            auto claimed=incoming;
            claimed.replace_extension("display-active");
            std::error_code ec;
            std::filesystem::rename(incoming,claimed,ec);
            if (ec) return; // No new command, or the session is closing.
            std::array<char,65> buffer{};
            std::ifstream in(claimed,std::ios::binary);
            in.read(buffer.data(),buffer.size()-1);
            const auto count=in.gcount();
            in.close();
            std::filesystem::remove(claimed,ec);
            if (count<=0 || count>=static_cast<std::streamsize>(buffer.size()-1)) return;
            const std::string_view cmd(buffer.data(),static_cast<std::size_t>(count));
            const auto space=cmd.find(' ');
            if (cmd.back()!='\n' || space==std::string_view::npos || space>=cmd.size()-1) return;
            const auto mode=cmd.substr(0,space), size=cmd.substr(space+1,cmd.size()-space-2);
            if (mode!="windowed" && mode!="fullscreen") return;
            using Mode=swordfare::Gles1Context::DisplayMode;
            auto display=Mode::WindowedPreset;
            int width=960,height=540;
            const char* name="default";
            if (size=="640x360") { width=640;height=360;name="compact"; }
            else if (size=="1280x720") { width=1280;height=720;name="sharp"; }
            else if (size=="auto") { display=Mode::Auto;width=1920;height=1080;name="auto"; }
            else if (size!="960x540") return;
            if (mode=="fullscreen") display=Mode::Fullscreen;
            std::string error;
            if (!cancel_input() || !context->SetDisplayMode(display,width,height,error)) {
                std::cerr<<"Legacy display settings: "<<error<<'\n';
                std::cout<<"RCSP/1 display-error"<<std::endl;
                return;
            }
            display_resolution=name;
            int w=0,h=0;
            context->DrawableSize(w,h);
            std::cout<<"legacy_display_applied fullscreen="<<context->IsFullscreen()
                     <<" drawable="<<w<<'x'<<h<<" preset="<<display_resolution<<std::endl;
        };
        while (!quit) {
            const auto frame_start=Clock::now();
            std::error_code stop_error;
            if (stop_file && std::filesystem::exists(stop_file,stop_error)) break;
            if (!minimized) apply_display_command();
            if (!sync_sdl_text()) return false;
            SDL_Event event{};
            while (SDL_PollEvent(&event)) {
                if (!sync_sdl_text()) return false;
                if (event.type == SDL_EVENT_QUIT ||
                    (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED && event.window.windowID == window)) {
                    quit = true;
                    break;
                }
                if (event.type == SDL_EVENT_WINDOW_MINIMIZED && event.window.windowID == window) {
                    if (!cancel_input()) return false;
                    minimized=true;
                } else if ((event.type == SDL_EVENT_WINDOW_RESTORED ||
                            event.type == SDL_EVENT_WINDOW_MAXIMIZED) && event.window.windowID == window) {
                    minimized=false;
                } else if (event.type == SDL_EVENT_WINDOW_FOCUS_LOST && event.window.windowID == window) {
                    text_focused=false;
                    if (!minimized && !cancel_input()) return false;
                } else if (event.type==SDL_EVENT_WINDOW_FOCUS_GAINED && event.window.windowID==window) {
                    text_focused=true;
                } else if (text_entry.active() && text_focused && !minimized &&
                           ((event.type==SDL_EVENT_TEXT_INPUT && event.text.windowID==window) ||
                            ((event.type==SDL_EVENT_KEY_DOWN || event.type==SDL_EVENT_KEY_UP) &&
                             event.key.windowID==window))) {
                    if (!text_event(base,event)) return false;
                } else if ((event.type == SDL_EVENT_KEY_DOWN || event.type == SDL_EVENT_KEY_UP) &&
                           event.key.windowID == window && !event.key.repeat && !minimized) {
                    const bool pressed=event.type==SDL_EVENT_KEY_DOWN;
                    if (handle_f3_key(event.key.key, pressed, event.key.mod)) continue;
                    if (pressed && event.key.key==SDLK_F10) {
                        const std::array<unsigned,4> scales{100,85,70,55};
                        const auto next=[](const auto& options,unsigned current) {
                            const auto found=std::find(options.begin(),options.end(),current);
                            return found==options.end() || std::next(found)==options.end() ?
                                options.front() : *std::next(found);
                        };
                        const auto scale=next(scales,context->RenderScale());
                        const auto zoom=context->ViewZoom();
                        if (!cancel_input()) return false;
                        std::string error;
                        if (!context->SetCanvas(scale,zoom,error)) {
                            std::cerr<<"Legacy: "<<error<<'\n';
                            continue;
                        }
                        if (!resize(base) || !context->RenderSize(last_render_w,last_render_h)) return false;
                        std::cout<<"legacy_canvas render="<<last_render_w<<'x'<<last_render_h
                                 <<" scale="<<scale<<" zoom="<<zoom<<std::endl;
                        continue;
                    }
                    if (pressed && (event.key.key==SDLK_F12 || event.key.key==SDLK_F11)) {
                        if (!cancel_input()) return false;
                        std::string error;
                        if (!context->SetFullscreen(!context->IsFullscreen(),error)) {
                            std::cerr<<"Legacy fullscreen: "<<error<<'\n';
                        } else {
                            int w=0,h=0;
                            context->DrawableSize(w,h);
                            std::cout<<"legacy_fullscreen="<<context->IsFullscreen()
                                     <<" drawable="<<w<<'x'<<h<<" zoom="<<context->ViewZoom()<<std::endl;
                        }
                        continue;
                    }
                    if (pressed && event.key.key==SDLK_F4 && display_control) {
                        if (!cancel_input()) return false;
                        int w=0,h=0;
                        if (context->DrawableSize(w,h)) {
                            std::cout<<"RCSP/1 display-settings {\"fullscreen\":"
                                     <<(context->IsFullscreen() ? "true" : "false")
                                     <<",\"resolution\":\""<<display_resolution
                                     <<"\",\"pixelWidth\":"<<w<<",\"pixelHeight\":"<<h<<'}'<<std::endl;
                        }
                        continue;
                    }
                    if (!desktop_key(base,event.key.which,event.key.scancode,event.key.key,
                                     pressed,event.key.mod)) return false;
                } else if (event.type==SDL_EVENT_GAMEPAD_ADDED) {
                    gamepads.add(event.gdevice.which);
                } else if (event.type==SDL_EVENT_GAMEPAD_REMOVED) {
                    bool ok=true;
                    auto invoke=control_invoke();
                    desktop_bindings.cancel_controller(event.gdevice.which,[&](auto a,bool) {
                        if (ok) ok=stock_controls.cancel_action(a,invoke);
                    });
                    gamepads.remove(event.gdevice.which);
                    if (!ok) return false;
                } else if (!minimized && text_focused && !text_entry.active() &&
                           (event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN || event.type==SDL_EVENT_GAMEPAD_BUTTON_UP) &&
                           gamepads.devices.count(event.gbutton.which)) {
                    bool ok=true;
                    auto invoke=control_invoke();
                    desktop_bindings.controller(event.gbutton.which,
                        static_cast<SDL_GamepadButton>(event.gbutton.button),
                        event.type==SDL_EVENT_GAMEPAD_BUTTON_DOWN,[&](auto a,bool press) {
                            ok=stock_controls.event(a,press,invoke);
                        });
                    if (!ok) return false;
                } else if (!minimized && (event.type==SDL_EVENT_FINGER_DOWN || event.type==SDL_EVENT_FINGER_MOTION ||
                           event.type==SDL_EVENT_FINGER_UP || event.type==SDL_EVENT_FINGER_CANCELED) &&
                           event.tfinger.windowID==window && event.tfinger.touchID!=SDL_MOUSE_TOUCHID) {
                    const auto& touch=event.tfinger;
                    const auto key=std::pair{touch.touchID,touch.fingerID};
                    auto current=fingers.find(key);
                    if (event.type==SDL_EVENT_FINGER_DOWN) {
                        if (current!=fingers.end() || fingers.size()>=12) continue;
                    } else if (current==fingers.end()) continue;
                    if (event.type==SDL_EVENT_FINGER_CANCELED) {
                        const auto f=current->second;
                        if (!send_touch(base,3,f.x,f.y,f.x,f.y,f.id,last_render_h)) return false;
                        fingers.erase(current);
                        continue;
                    }
                    int w=0,h=0;
                    if (!std::isfinite(touch.x) || !std::isfinite(touch.y) || !context->DrawableSize(w,h)) continue;
                    float x=w*std::clamp(touch.x,0.f,1.f),y=h*std::clamp(touch.y,0.f,1.f);
                    if (!context->ToRender(x,y)) continue;
                    if (event.type==SDL_EVENT_FINGER_DOWN) {
                        Word id=16;
                        while (std::any_of(fingers.begin(),fingers.end(),[id](const auto& item){return item.second.id==id;})) ++id;
                        if (!send_touch(base,1,x,y,x,y,id)) return false;
                        fingers.emplace(key,Finger{id,x,y});
                    } else {
                        auto& finger=current->second;
                        const bool up=event.type==SDL_EVENT_FINGER_UP;
                        if (!send_touch(base,up?2:4,x,y,finger.x,finger.y,finger.id)) return false;
                        if (up) fingers.erase(current); else { finger.x=x;finger.y=y; }
                    }
                } else if (!minimized && (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
                            event.type == SDL_EVENT_MOUSE_BUTTON_UP) && event.button.windowID == window &&
                           event.button.button == SDL_BUTTON_LEFT && event.button.which!=SDL_TOUCH_MOUSEID) {
                    const bool pressed = event.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
                    if (pressed != down) {
                        float x = event.button.x, y = event.button.y;
                        if (!context->ToDrawable(x,y) || !context->ToRender(x,y)) return false;
                        if (!send_touch(base,pressed?1:2,x,y,pressed?x:last_x,pressed?y:last_y))
                            return false;
                        down = pressed;
                        last_x = x; last_y = y;
                    }
                } else if (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.windowID == window && event.motion.which!=SDL_TOUCH_MOUSEID && down && !minimized) {
                    float x = event.motion.x, y = event.motion.y;
                    if (!context->ToDrawable(x,y) || !context->ToRender(x,y) || !send_touch(base,4,x,y,last_x,last_y))
                        return false;
                    last_x = x; last_y = y;
                }
            }
            if (quit) break;
            std::string error;
            const auto now = SDL_GetTicksNS();
            const float elapsed = std::min(0.1f, static_cast<float>(now - last) / 1e9f);
            last = now;
            int pixel_w=0,pixel_h=0;
            if (minimized || !context->DrawableSize(pixel_w,pixel_h)) {
                SDL_Delay(16);
                continue;
            }
            const auto after_input=Clock::now();
            if (pixel_w!=last_width || pixel_h!=last_height) {
                if (!cancel_input() || !resize(base) || !context->RenderSize(last_render_w,last_render_h)) return false;
                last_width=pixel_w; last_height=pixel_h;
            }
            FrameTimes times{};
            times.input=elapsed_ms(frame_start,after_input);
            if (!can_draw_frame(base,elapsed,&times)) return false;
            const auto before_swap=Clock::now();
            if (!context->Swap(error)) {
                if (!error.empty()) std::cerr << "display swap: " << error << '\n';
                return false;
            }
            const auto after_swap=Clock::now();
            times.present=elapsed_ms(before_swap,after_swap);
            times.total=elapsed_ms(frame_start,after_swap);
            record_frame_timing(times);
            SDL_Delay(1);
        }
        return clear_desktop_inputs();
    }

    bool call(const char* phase, std::size_t index, Word address, std::array<Word, 8> args = {},
              std::array<Word, 8> floating = {}, Word tick_budget = 40'000'000) {
        failure.clear();
        const auto result = guest.call(address, args, tick_budget, floating);
        if (result.status == CallStatus::returned) {
            for (std::size_t i=0;i<threads.size();++i)
                if (threads[i].detached) reclaim_thread(i);
            return true;
        }
        std::cerr << phase << '[' << index << "] failed status=" << static_cast<int>(result.status)
                  << " entry=0x" << std::hex << address << " pc=0x" << result.pc
                  << " fault=0x" << result.fault_address << std::dec;
        if (!failure.empty()) std::cerr << ' ' << failure;
        std::cerr << '\n';
        for (const auto& entry : guest.recent_imports()) {
            const auto name=bound_names.find(entry.gate);
            std::cerr << "  ";
            if (name!=bound_names.end()) std::cerr << name->second;
            else std::cerr << "gate 0x" << std::hex << entry.gate;
            std::cerr << " lr=0x" << std::hex << entry.caller_lr << std::dec << '\n';
        }
        return false;
    }

    GuestMachine guest;
    swordfare::desktop::StockControls stock_controls{guest};
    swordfare::desktop::DesktopBindings desktop_bindings;
    struct TapCandidate {float x=0,y=0;double start=0;bool eligible=false;};
    std::array<TapCandidate,64> tap_candidates{};
    swordfare::platform::GuestDladdr guest_dladdr{guest};
    swordfare::sre::Lifecycle sre_hooks;
    swordfare::sre::GameplayHooks gameplay_hooks{guest};
    std::uint64_t sre_callbacks_run=0;
    swordfare::platform::Bionic libc;
    std::map<std::string, Word> bound;
    std::map<Word,std::string> bound_names;
    struct ThreadKey { Word destructor;std::map<Word,Word> values; };
    std::map<Word,Word> once_owners;
    swordfare::platform::GuestPthread pthreads{guest,[this]{return guest.current_thread();},
        [this]{return guest.retry_import_after_yield();}};
    struct Worker {
        Word id=0,joiner=0;
        bool detached=false;
        std::vector<std::uint32_t> cleanup_keys;
        std::size_t cleanup_next=0;
        unsigned cleanup_pass=0,tls_cleanup_count=0;
    };
    std::array<Worker,thread_slots> threads{};
    Word next_thread=2,thread_guard=0;
    bool threads_ready=false;
    std::map<std::uint32_t,ThreadKey> keys;
    std::uint32_t next_key = 1;
    std::map<std::string_view,Word,std::less<>> stock_jni;
    Word jni_stock_base=0;
    std::vector<Cleanup> atexit_;
    std::map<Word,std::vector<Cleanup>> thread_atexit_;
    bool media_keys_ready=false,media_unavailable_reported=false;
    std::vector<std::array<Word,4>> fork_callbacks_;
    struct MutexOwner { Word owner;unsigned depth; };
    std::map<Word,MutexOwner> locks;
    std::map<Word,std::set<Word>> mutex_waiters;
    struct ConditionWaiter {
        Word thread,condition,mutex;
        std::optional<GuestMachine::WaitClock::time_point> deadline;
        std::optional<int> outcome;
    };
    std::list<ConditionWaiter> condition_waiters;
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
    bool offline_interstitial_reported = false;
    bool signals_unavailable_reported = false;
    unsigned entered_age = 0;
    bool privacy_consent = false, explicit_consent = false;
    std::filesystem::path preference_file;
    std::string failure, guest_abort_message;
    std::string display_resolution = "auto";
    bool tablet_hud = true,experimental_guest=false,first_viewport=true;
    swordfare::runner::TextEntry text_entry;
    Word text_opened=0,text_changed=0,text_finished=0;

    std::uint32_t f3_mode = SWORDF_F3_OFF_V1;
    std::uint32_t orig_debug_toggle_seq = 0;
    std::uint32_t enabled_mod_count = 0;
    std::uint64_t guest_mapped_bytes = 0;
    std::string stock_sha256_prefix, stock_build_id_prefix;
    std::array<FrameTimes, SWORDF_TELEMETRY_MAX_SAMPLES_V1> telemetry_ring{};
    std::size_t telemetry_ring_head = 0, telemetry_ring_count = 0;
    float telemetry_smoothed_fps = 0.0f;

    bool handle_f3_key(SDL_Keycode key, bool down, SDL_Keymod mod) {
        if (key != SDLK_F3) return false;
        if (!down) return true;
        const bool shift = (mod & SDL_KMOD_SHIFT) != 0;
        const bool ctrl = (mod & SDL_KMOD_CTRL) != 0;
        const bool alt_gui = (mod & (SDL_KMOD_ALT | SDL_KMOD_GUI)) != 0;
        if (!alt_gui) {
            if (ctrl && !shift) {
                ++orig_debug_toggle_seq;
            } else if (shift && !ctrl) {
                f3_mode = (f3_mode == SWORDF_F3_EXPANDED_V1)
                        ? SWORDF_F3_COMPACT_V1 : SWORDF_F3_EXPANDED_V1;
            } else if (!ctrl && !shift) {
                f3_mode = (f3_mode == SWORDF_F3_OFF_V1)
                        ? SWORDF_F3_COMPACT_V1 : SWORDF_F3_OFF_V1;
            }
        }
        return true;
    }

    void record_frame_timing(const FrameTimes& t) {
        telemetry_ring[telemetry_ring_head] = t;
        telemetry_ring_head = (telemetry_ring_head + 1) % telemetry_ring.size();
        if (telemetry_ring_count < telemetry_ring.size()) ++telemetry_ring_count;
        if (t.total > 0.05) {
            const float inst = static_cast<float>(1000.0 / t.total);
            telemetry_smoothed_fps = telemetry_smoothed_fps <= 0.0f
                ? inst : (telemetry_smoothed_fps * 0.9f + inst * 0.1f);
        }
    }

    SwordfareTelemetrySnapshotV1 build_telemetry_snapshot() const {
        SwordfareTelemetrySnapshotV1 snap{};
        snap.struct_size = sizeof(SwordfareTelemetrySnapshotV1);
        snap.version = SWORDF_TELEMETRY_VERSION_V1;
        snap.f3_mode = f3_mode;
        snap.orig_debug_toggle_seq = orig_debug_toggle_seq;
        if (context) {
            if (context->IsFullscreen()) snap.flags |= SWORDF_TELEMETRY_FLAG_FULLSCREEN;
            if (context->DesktopCompatibility()) snap.flags |= SWORDF_TELEMETRY_FLAG_DESKTOP_GL;
            int rw = 0, rh = 0, dw = 0, dh = 0;
            if (context->RenderSize(rw, rh)) {
                snap.render_width = static_cast<std::uint32_t>(std::max(0, rw));
                snap.render_height = static_cast<std::uint32_t>(std::max(0, rh));
            }
            if (context->DrawableSize(dw, dh)) {
                snap.drawable_width = static_cast<std::uint32_t>(std::max(0, dw));
                snap.drawable_height = static_cast<std::uint32_t>(std::max(0, dh));
            }
            snap.render_scale_pct = context->RenderScale();
            snap.view_zoom = static_cast<float>(context->ViewZoom()) / 100.0f;
            const std::string ren = context->DesktopCompatibility() ? "GLES1 (Desktop GL)" : "GLES1 (Mesa)";
            std::snprintf(snap.renderer_name, sizeof(snap.renderer_name), "%s", ren.c_str());
        }
        if (telemetry_ring_count > 0) {
            snap.flags |= SWORDF_TELEMETRY_FLAG_HAS_TIMINGS;
            snap.host_fps = telemetry_smoothed_fps;
            const std::size_t newest_idx = (telemetry_ring_head + telemetry_ring.size() - 1) % telemetry_ring.size();
            const auto& newest = telemetry_ring[newest_idx];
            snap.frame_time_ms = static_cast<float>(newest.total);
            snap.input_ms = static_cast<float>(newest.input);
            snap.update_ms = static_cast<float>(newest.update);
            snap.draw_ms = static_cast<float>(newest.draw);
            snap.present_ms = static_cast<float>(newest.present);
            snap.total_ms = static_cast<float>(newest.total);

            std::array<float, SWORDF_TELEMETRY_MAX_SAMPLES_V1> sorted{};
            double sum = 0.0;
            float worst = 0.0f;
            std::size_t missed = 0;
            const std::size_t oldest = (telemetry_ring_count == telemetry_ring.size())
                ? telemetry_ring_head : 0;
            for (std::size_t i = 0; i < telemetry_ring_count; ++i) {
                const std::size_t idx = (oldest + i) % telemetry_ring.size();
                const float ms = static_cast<float>(telemetry_ring[idx].total);
                snap.frame_samples_ms[i] = ms;
                sorted[i] = ms;
                sum += ms;
                if (ms > worst) worst = ms;
                if (ms > 16.67f) ++missed;
            }
            std::sort(sorted.begin(), sorted.begin() + telemetry_ring_count);
            snap.sample_count = static_cast<std::uint32_t>(telemetry_ring_count);
            snap.mean_ms = static_cast<float>(sum / static_cast<double>(telemetry_ring_count));
            snap.p95_ms = sorted[(telemetry_ring_count - 1) * 95 / 100];
            snap.p99_ms = sorted[(telemetry_ring_count - 1) * 99 / 100];
            snap.worst_ms = worst;
            snap.missed_budget_pct = 100.0f * static_cast<float>(missed) / static_cast<float>(telemetry_ring_count);
        }
        snap.enabled_mod_count = enabled_mod_count;
        snap.active_hook_count = static_cast<std::uint32_t>(gameplay_hooks.installed());
        snap.sre_callback_count = static_cast<std::uint32_t>(sre_hooks.size());
        snap.guest_anonymous_bytes = static_cast<std::uint64_t>(guest.anonymous_bytes());
        snap.guest_mapped_bytes = guest_mapped_bytes;
#if defined(__x86_64__)
        std::snprintf(snap.host_arch, sizeof(snap.host_arch), "x86_64");
#elif defined(__aarch64__)
        std::snprintf(snap.host_arch, sizeof(snap.host_arch), "arm64");
#else
        std::snprintf(snap.host_arch, sizeof(snap.host_arch), "unknown");
#endif
        std::snprintf(snap.guest_arch, sizeof(snap.guest_arch), "arm64");
        std::snprintf(snap.backend_name, sizeof(snap.backend_name), "Dynarmic JIT");
        std::snprintf(snap.elf_sha256_prefix, sizeof(snap.elf_sha256_prefix), "%s", stock_sha256_prefix.c_str());
        std::snprintf(snap.elf_build_id_prefix, sizeof(snap.elf_build_id_prefix), "%s", stock_build_id_prefix.c_str());
        return snap;
    }
};

using swordfare::loader::Plan;

bool prepare_and_initialize(Plan& image, Probe& runtime, bool with_jni,
                            const std::filesystem::path& assets = {},
                            const std::filesystem::path& state = {}, bool visible = false) {
    runtime.experimental_guest=image.experimental;
    if (human_logs) {
        SessionLog::emit("I","Host","Boot","---------------- Guest startup ----------------");
#if defined(SWORDF_BUILD_REVISION)
        SessionLog::emit("I","Host","Build","Swordfare " SWORDF_BUILD_REVISION " | Dynarmic AArch64");
#else
        SessionLog::emit("I","Host","Build","Swordfare | Dynarmic AArch64");
#endif
        SessionLog::emit("I","Host","Guest",image.experimental?"Experimental Android ARM64 image":
            "Stock Swordigo 1.4.13 build 49 | Android 10 / API 29");
        if (!image.stock_build_id.empty())
            SessionLog::emit("I","Host","Loader","ELF build ID "+image.stock_build_id);
        SessionLog::emit("I","Host","Loader",std::to_string(image.regions.size())+" regions, "+
            std::to_string(image.imports.size())+" imports, "+std::to_string(image.initializers.size())+" initializers");
    }
    if (with_jni) {
        const char* mode=std::getenv("SWORDF_UI_SCALE");
        if (mode && std::strcmp(mode,"desktop")!=0 && std::strcmp(mode,"stock")!=0)
            throw std::runtime_error("Invalid Legacy UI scale; use desktop or stock");
        const bool desktop=!mode || std::strcmp(mode,"desktop")==0;
        const bool applied=desktop && swordfare::runner::apply_stock_desktop_ui_grid(image);
        if (desktop && !applied && !image.experimental)
            std::cerr<<"Legacy: Desktop UI is unavailable for this image; retaining stock UI sizing\n";
        std::cout<<"legacy_ui_grid="<<(applied?"960x640":"native")<<std::endl;
    }
    if (!runtime.initialize_memory() || (with_jni && !runtime.prepare_guest_threads())) throw std::runtime_error("could not map runner memory");
    if (with_jni && (!runtime.retain_stock_jni(image) || !runtime.prepare_android(assets,state,visible)))
        throw std::runtime_error("could not build Android JNI tables from guest ELF exports");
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
        runtime.guest_mapped_bytes += region.bytes.size();
    }
    if (!image.stock_sha256.empty())
        runtime.stock_sha256_prefix = image.stock_sha256.substr(0, 12);
    if (!image.stock_build_id.empty())
        runtime.stock_build_id_prefix = image.stock_build_id.substr(0, 12);
    if (!runtime.guest_dladdr.add_mapped_module(image, "libswordigo.so"))
        throw std::runtime_error("could not catalog loaded stock guest image");
    runtime.image_base=image.base;
    if (with_jni && !image.experimental && !runtime.stock_controls.configure(image))
        std::cerr<<"Legacy: desktop gameplay bindings unavailable for this stock image; touch still works\n";
    std::size_t i = 0;
    for (const auto pc : image.initializers)
        if (!runtime.call("initializer",i++,pc)) return false;
    std::cout << (image.experimental ? "experimental_dynamic_initializers=" : "stock_dynamic_initializers=") << i << '\n';
    return true;
}

bool load_guest_plugins(const char* directory,const char* single,Probe& runtime,const Plan& stock) {
    std::vector<std::filesystem::path> paths;
    if (directory) {
        for (unsigned i=0;i<swordfare::sre::Lifecycle::max_modules;++i) {
            auto entry=std::filesystem::path(directory)/(std::to_string(i)+".plan");
            if (!std::filesystem::is_regular_file(entry) || std::filesystem::is_symlink(entry)) break;
            paths.push_back(std::move(entry));
        }
    } else if (single) paths.emplace_back(single);
    if (paths.empty()) { std::cerr << "No selected guest plugin plans\n"; return false; }
    std::vector<Plan> plans;
    plans.reserve(paths.size());
    for (std::size_t i=0;i<paths.size();++i) {
        std::ifstream input(paths[i],std::ios::binary);
        if (!input) return false;
        auto plan=swordfare::loader::read_plan(input);
        if (plan.base!=0x30000000+i*(64ull<<20) || plan.basename.empty()) {
            std::cerr << "Invalid Kiwi guest plan version or slot\n"; return false;
        }
        plans.push_back(std::move(plan));
    }
    std::vector<swordfare::loader::LinkModule> modules;
    for (auto& plan:plans) {
        modules.push_back({plan.basename,plan.soname,plan.needed,&plan,{}});
        for (const auto& sym:plan.exports)
            modules.back().exports.push_back({sym.name,sym.address,sym.size,sym.type});
    }
    if (!runtime.guest.bind_import(sre_subscribe_gate,[&runtime](GuestMachine& guest) {
        return guest.write_register(0,runtime.sre_hooks.subscribe(
            static_cast<std::uint32_t>(guest.read_register(0)), guest.read_register(1)));
    })) return false;
    if (!runtime.guest.bind_import(sre_telemetry_gate,[&runtime](GuestMachine& guest) {
        const Word out_ptr = guest.read_register(0);
        const std::uint32_t out_size = static_cast<std::uint32_t>(guest.read_register(1));
        if (!out_ptr || (out_ptr % 4) != 0 || out_size < 8 ||
            out_size > sizeof(SwordfareTelemetrySnapshotV1))
            return guest.write_register(0, SWORDF_SRE_INVALID_V1);
        const auto snap = runtime.build_telemetry_snapshot();
        if (!guest.write(out_ptr, &snap, out_size))
            return guest.write_register(0, SWORDF_SRE_INVALID_V1);
        return guest.write_register(0, SWORDF_SRE_OK_V1);
    })) return false;
    if (!runtime.gameplay_hooks.configure(stock,plans)) return false;
    const auto order=swordfare::loader::link_modules(modules,
        [](std::string_view name) {
            return name=="libc.so" || name=="libm.so" || name=="libdl.so" || name=="libswordigo.so" ||
                   name=="libandroid.so" || name=="liblog.so" ||
                   name=="libEGL.so" || name=="libGLESv1_CM.so" ||
                   swordfare::sre::GameplayHooks::runtime_library(name);
        },
        [&](const Import& imp)->std::optional<Word> {
            if (imp.type==2) {
                if (imp.name=="swordfare_sre_subscribe_v1") return sre_subscribe_gate;
                if (imp.name=="swordfare_sre_get_telemetry_v1") return sre_telemetry_gate;
                if (const auto hook=runtime.gameplay_hooks.resolve(imp.name)) return hook;
            }
            if (const auto stock_export=runtime.gameplay_hooks.stock_symbol(imp.name,imp.type)) return stock_export;
            if (imp.type==1 && (imp.name=="__sF" || imp.name=="stdin" || imp.name=="stdout" || imp.name=="stderr"))
                return runtime.resolve(imp);
            if (imp.type!=2) return std::nullopt;
            const auto& libc=swordfare::platform::Bionic::supported_imports();
            const bool allowed=std::find(libc.begin(),libc.end(),imp.name)!=libc.end() ||
                std::find(std::begin(plugin_platform_functions),std::end(plugin_platform_functions),imp.name)!=std::end(plugin_platform_functions) ||
                swordfare::platform::has_guest_math_import(imp.name) ||
                swordfare::platform::has_guest_numeric_import(imp.name) ||
                (runtime.graphics && runtime.graphics->Available(imp.name)) ||
                (runtime.files && runtime.files->dispatch(imp.name).has_value()) ||
                (runtime.formatter && runtime.formatter->dispatch(imp.name).has_value()) ||
                runtime.pthreads.dispatch(imp.name).has_value();
            return allowed ? runtime.resolve(imp) : std::nullopt;
        },true);
    runtime.enabled_mod_count = static_cast<std::uint32_t>(plans.size());
    for (const auto& plan:plans) {
        for (const auto& region : plan.regions) {
            if (!runtime.guest.map_region(region.address,region.bytes.size(),
                                          {bool(region.flags&4),bool(region.flags&2),bool(region.flags&1)},
                                          region.bytes.data(),region.bytes.size())) return false;
            runtime.guest_mapped_bytes += region.bytes.size();
        }
        if (!runtime.guest_dladdr.add_mapped_module(plan))
            throw std::runtime_error("could not catalog loaded guest plugin");
    }
    if (!runtime.prepare_guest_threads()) return false;
    std::size_t callbacks=0;
    for (const auto i:order) {
        const auto& plugin=plans[i];
        runtime.sre_hooks.begin_module(plugin);
        runtime.gameplay_hooks.begin_module(i);
        for (const auto pc:plugin.initializers) {
            if (!runtime.call("guest-plugin-init",callbacks++,pc,{}, {}, 10'000'000)) return false;
        }
        runtime.sre_hooks.end_module();
        runtime.gameplay_hooks.end_module();
    }
    if (const auto expected=std::getenv("SWORDF_TEST_MOD_INIT_RESULT")) {
        char* end=nullptr;
        const auto value=std::strtoull(expected,&end,0);
        if (!*expected || *end || !callbacks || runtime.guest.read_register(0)!=value) return false;
    }
    std::cout << "kiwi_guest_modules=" << plans.size()
              << " kiwi_guest_lifecycle_callbacks=" << callbacks << '\n';
    std::cout << "kiwi_guest_live_hooks=" << runtime.gameplay_hooks.installed() << '\n';
    return true;
}

bool run_registered_cleanup(Probe& runtime) {
    // Bionic finalizes main-thread TLS before process-wide atexit handlers.
    // Pop first so destructors that register more TLS cleanup work in LIFO order.
    auto& main_tls=runtime.thread_atexit_[1];
    for (std::size_t i=0;!main_tls.empty();++i) {
        if (i==4096) return false;
        const auto entry=main_tls.back();
        main_tls.pop_back();
        if (!runtime.call("main TLS destructor",i,entry.fn,{entry.arg})) return false;
    }
    runtime.thread_atexit_.erase(1);
    for (unsigned iteration=0;iteration<4;++iteration) {
        std::vector<std::uint32_t> pending;
        for (const auto& [id,key] : runtime.keys)
            if (const auto value=key.values.find(1);
                value!=key.values.end() && value->second && key.destructor) pending.push_back(id);
        if (pending.empty()) break;
        for (const auto id : pending) {
            const auto it=runtime.keys.find(id);
            if (it==runtime.keys.end()) continue;
            const auto value=it->second.values.find(1);
            if (value==it->second.values.end() || !value->second) continue;
            const Word arg=value->second,fn=it->second.destructor;
            value->second=0;
            if (!runtime.call("pthread-key-destructor",id,fn,{arg})) return false;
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
            return {1,"Guest engine setup did not finish"};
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
        if (image_.experimental && metrics_.engine_ticks==120 && std::getenv("SWORDF_SMOKE_FRAME") &&
            !runtime_.capture_frame()) return {4,"Guest frame capture failed"};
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
        if (!runtime_.call("Native.handleApplicationQuit",0,runtime_.jni_entry(image_.base,"Java_com_touchfoo_swordigo_Native_handleApplicationQuit"),{jni_base,runtime_.native_class}) ||
            !run_registered_cleanup(runtime_)) return {7,"Guest shutdown did not finish"};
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
    const bool experimental=image.experimental;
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
    SwordfareConfigV1 config{sizeof(config),0,text(experimental ? "experimental-android-guest" : "prepared-stock-build49"),text(assets),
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
        std::cout << (experimental ? "experimental_abi_ticks=" : "stock_abi_ticks=") << status.engine_ticks
                  << (experimental ? " experimental_abi_presented_frames=" : " stock_abi_presented_frames=") << status.presented_frames << '\n';
        ok=check(api->stop(session,&error));
    }
    const bool destroyed=check(api->destroy(session,&error));
    return ok&&destroyed?0:1;
}

} // namespace

int main(int argc, char** argv) {
    const auto startup_mode=argc>1?std::string_view(argv[1]):std::string_view{};
    const char* style=std::getenv("SWORDF_LOG_STYLE");
    human_logs=style ? std::strcmp(style,"hybrid")==0 :
        (startup_mode=="--play" || startup_mode=="--experimental-play");
    SessionLog log(human_logs);
    try {
        if (style && std::strcmp(style,"raw")!=0 && std::strcmp(style,"hybrid")!=0)
            throw std::runtime_error("Invalid SWORDF_LOG_STYLE; use hybrid or raw");
        const auto mode=argc>1?std::string_view(argv[1]):std::string_view{};
        const bool experimental=argc==4 &&
            (mode=="--experimental-play" || mode=="--experimental-smoke");
        const bool stock_session=mode=="--play" || mode=="--menu-smoke";
        const bool instance=argc>=6 && stock_session && std::string_view(argv[4])=="--instance-mods";
        const bool abi = argc == 4 && (mode == "--abi-smoke" || mode=="--experimental-smoke");
        const bool play = (argc == 4 || instance) && (mode == "--play" || mode=="--experimental-play");
        const bool smoke = (argc == 4 || instance) && mode == "--menu-smoke";
        const bool draw = play || smoke || (argc == 4 && mode == "--first-frame");
        if (argc != 1 && !instance && (argc != 4 || (mode != "--through-jni" && !draw && !abi)))
            throw std::runtime_error("expected a Swordfare launch mode with ASSETS STATE [--instance-mods PLAN_DIRECTORY ROOT...]");
        const bool through_jni = argc == 4 || instance;
        std::filesystem::path instance_plans,kiwi_writable_parent;
        const bool kiwi_mounts=instance && argc>6 && std::string_view(argv[6])=="--kiwi-mounts";
        const int first_mod=kiwi_mounts?8:6;
        if (instance) {
            if (!std::getenv("SWORDF_SHARED_DOCUMENTS") || !std::getenv("SWORDF_SHARED_RESOURCES") ||
                std::getenv("SWORDF_DEV_PLUGIN_DIR") || std::getenv("SWORDF_DEV_PLUGIN_PLAN") ||
                std::getenv("SWORDF_DEV_GLOBAL_ASSETS") || std::getenv("SWORDF_DEV_SELECTED_ASSETS") ||
                argc<first_mod || (kiwi_mounts && argc==first_mod) ||
                static_cast<std::size_t>(argc-first_mod)>(kiwi_mounts
                    ? swordfare::platform::GuestFiles::max_kiwi_mods
                    : swordfare::android::AssetOverlays::max_instance_roots))
                throw std::runtime_error("Invalid Waygate instance mod configuration");
            instance_plans=std::filesystem::canonical(argv[5]);
            const auto state=std::filesystem::canonical(argv[3]);
            if (instance_plans.parent_path()!=state ||
                instance_plans.filename().string().compare(0,15,".instance-mods-") != 0 ||
                !std::filesystem::is_directory(instance_plans))
                throw std::runtime_error("Invalid Waygate instance mod plan directory");
            if (kiwi_mounts) {
                const auto expected=state.parent_path()/"kiwi-data";
                kiwi_writable_parent=std::filesystem::canonical(argv[7]);
                if (kiwi_writable_parent!=expected ||
                    std::filesystem::absolute(argv[7]).lexically_normal()!=expected ||
                    !std::filesystem::is_directory(kiwi_writable_parent))
                    throw std::runtime_error("Invalid Waygate Kiwi instance data directory");
            }
        }
        if (!swordfare::host::binary_plan_stdin())
            throw std::runtime_error("Unable to put the Swordfare plan pipe into binary mode");
        auto image = swordfare::loader::read_plan(std::cin);
        if (image.experimental!=experimental)
            throw std::runtime_error("Experimental guest plans require the isolated experimental runner mode");
        if (experimental && (std::getenv("SWORDF_SHARED_DOCUMENTS") || std::getenv("SWORDF_SHARED_RESOURCES") ||
            std::getenv("SWORDF_RCSP_EVENTS") || std::getenv("SWORDF_DEV_PLUGIN_DIR") ||
            std::getenv("SWORDF_DEV_PLUGIN_PLAN") || std::getenv("SWORDF_DEV_GLOBAL_ASSETS") ||
            std::getenv("SWORDF_DEV_SELECTED_ASSETS") ||
            !std::filesystem::is_regular_file(std::filesystem::path(argv[3])/".swordfare-experimental-v1")))
            throw std::runtime_error("Experimental guests require a dedicated profile without shared assets overlays, mods or saves");
        const bool rcsp = std::getenv("SWORDF_RCSP_EVENTS") != nullptr;
        if (rcsp) {
            std::cout << "RCSP/1 hello\n"
                         "RCSP/1 capabilities {\"engine\":\"legacy\",\"version\":\"1.4.13\","
                         "\"architecture\":\"aarch64\",\"renderer\":\"gles1\","
                         "\"windowPresets\":true,\"sharedSaves\":true,\"mods\":true}" << std::endl;
        }
        if (abi) return run_abi_smoke(std::move(image),argv[2],argv[3]);
        Probe runtime;
        if (instance) {
            for (int i=first_mod;i<argc;++i) {
                if (!kiwi_mounts) {
                    runtime.instance_asset_roots.emplace_back(argv[i]);
                    continue;
                }
                const auto package=std::filesystem::canonical(argv[i]);
                const auto id=package.filename().string();
                if (std::filesystem::absolute(argv[i]).lexically_normal()!=package ||
                    !std::filesystem::is_directory(package))
                    throw std::runtime_error("Invalid selected Kiwi mod package path");
                runtime.instance_asset_roots.push_back(package);
                runtime.instance_kiwi_mounts.push_back({id,package,kiwi_writable_parent/id});
            }
        }
        if (!prepare_and_initialize(image,runtime,through_jni,through_jni?argv[2]:"",
                                    through_jni?argv[3]:"",play)) return 1;
        if (through_jni) {
            const std::filesystem::path state(argv[3]);
            if (!std::filesystem::is_directory(state / "files") ||
                !std::filesystem::is_directory(state / "cache"))
                throw std::runtime_error("JNI diagnostic needs precreated private files/cache directories");
            if (!runtime.try_android_start(image.base)) return 1;
            std::cout << "stock_jni_setup_application_returned=true\n";
            const char* plugin_dir=std::getenv("SWORDF_DEV_PLUGIN_DIR");
            if (instance && std::filesystem::exists(instance_plans/"0.plan"))
                plugin_dir=instance_plans.c_str();
            const auto plugin=std::getenv("SWORDF_DEV_PLUGIN_PLAN");
            if ((plugin_dir || plugin) && !load_guest_plugins(plugin_dir,plugin,runtime,image)) return 1;
            if (draw) {
                if (!runtime.view_and_frame(image.base, play, smoke ? 120 : 1)) return 1;
                std::cout << "stock_first_frame_and_quit_returned=true\n";
            }
        }
        // The diagnostic probe exits after initialization; it is not the game lifecycle.
        if (!run_registered_cleanup(runtime)) return 1;
        std::cout << "registered_destructors_finished=true\n";
        if (rcsp) std::cout << "RCSP/1 closed" << std::endl;
        if (runtime.sre_hooks.size())
            std::cout << "sre_update_subscriptions="<<runtime.sre_hooks.size()
                      <<" sre_update_callbacks="<<runtime.sre_callbacks_run<<'\n';
        if (runtime.android && runtime.android->asset_overlay_hits())
            std::cout << "kiwi_overlay_asset_reads=" << runtime.android->asset_overlay_hits() << '\n';
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "swordfare-init: " << ex.what() << '\n';
        return 1;
    }
}

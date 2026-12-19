// SPDX-License-Identifier: GPL-3.0-only
#include "../android/runtime.h"
#include "../audio/GuestOpenAL.h"
#include "../graphics/Gles1Context.h"
#include "../graphics/GuestGles1.h"
#include "../platform/guest_files.h"
#include "../cpu/guest_machine.h"
#include "../loader/plan.h"
#include "../platform/bionic.h"
#include "../platform/guest_math.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cerrno>
#include <cstring>
#include <chrono>
#include <ctime>
#include <unistd.h>
#include <iostream>
#include <map>
#include <random>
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
        for (Word i = 0; i < 3; ++i)
            if (!store_word(guest, io_base + 8 * i, file_slots + i * file_stride))
                return false;
        return true;
    }

    bool prepare_android(const std::filesystem::path& assets, const std::filesystem::path& state) {
        constexpr Word env = jni_base, jni_table = jni_base + 0x20;
        constexpr Word vm = jni_base + 8, vm_table = jni_base + 0x800;
        constexpr std::size_t heap_len = 2u << 20;
        if (!guest.map_region(jni_base, 4096, {true,true,false}) ||
            !guest.map_region(jni_heap, heap_len, {true,true,false}) ||
            !store_word(guest, env, jni_table) || !store_word(guest, vm, vm_table))
            return false;
        android = std::make_unique<swordfare::android::Runtime>(
            swordfare::android::GuestMemory{
                [this](auto a, auto p, auto n) { return guest.read(a,p,n); },
                [this](auto a, auto p, auto n) { return guest.write(a,p,n); },
            }, swordfare::android::Layout{env, vm, jni_heap, heap_len}, assets);
        files = std::make_unique<swordfare::platform::GuestFiles>(guest, heap_base, state, assets);
        android->set_asset_fd_opener([this](const auto& path) { return files->open_asset_fd(path); });
        std::string graphics_error;
        context = swordfare::Gles1Context::Create(960,540,false,graphics_error);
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
        return bind_table(jni_table, jni_gates, 4, 233, false) &&
               bind_table(vm_table, vm_gates, 3, 8, true);
    }

    // The producer accepts only the fingerprinted build-49 ELF. These offsets
    // are that exact build's dynamic JNI exports, independently checked in IDA.
    bool try_android_start(Word base, const std::filesystem::path& state) {
        const Word files = android->make_string((state / "files").string());
        const Word cache = android->make_string((state / "cache").string());
        const auto env = jni_base;
        if (!files || !cache) return false;
        return call("Native.setFilesDir", 0, base + 0x507ad0, {env,native_class,files}) &&
               call("Native.setCacheDir", 0, base + 0x507bf4, {env,native_class,cache}) &&
               call("Native.setAssetManager", 0, base + 0x507d18,
                    {env,native_class,android->asset_manager()}) &&
               call("Native.handleApplicationLaunch", 0, base + 0x508604, {env,native_class}) &&
               call("Native.setupNativeInterface", 0, base + 0x507a7c, {env,native_class}) &&
               call("Native.setupApplication", 0, base + 0x507df4, {env,native_class});
    }

    bool view_and_frame(Word base) {
        constexpr Word env = jni_base;
        for (const Word offset : {0x6516f0ull,0x651700ull}) {
            Word object = 0, vtable = 0, value = 0;
            const bool ok = guest.read(base+offset, &object, 8) && guest.read(object, &vtable, 8)
                && guest.read(vtable+80, &value, 8);
            std::cerr << "view diagnostic: offset=0x" << std::hex << offset
                      << " object=0x" << object << " vtable=0x" << vtable
                      << " slot80=0x" << value << std::dec << " mapped=" << ok << '\n';
        }
        if (!call("Native.setApplicationViewSize", 0, base + 0x508764,
                  {env,native_class,960,540,0,0,0}) ||
            !call("Native.applicationDidBecomeActive", 0, base + 0x508c54, {env,native_class}) ||
            !call("Native.updateApplication", 0, base + 0x508a4c, {env,native_class}) ||
            !call("Native.drawApplication", 0, base + 0x508a68, {env,native_class}))
            return false;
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
        if (name == "printf") {
            std::string fmt;
            if (!get_string(m, m.read_register(0), fmt, 4096)) return false;
            std::string message;
            unsigned next = 1;
            for (std::size_t i = 0; i < fmt.size(); ++i) {
                if (fmt[i] != '%') { message.push_back(fmt[i]); continue; }
                if (++i == fmt.size()) return false;
                if (fmt[i] == '%') { message.push_back('%'); continue; }
                if (next >= 8) { failure = "guest printf ran out of register arguments"; return false; }
                const auto value = m.read_register(next++);
                switch (fmt[i]) {
                    case 's':
                        if (!value) message += "(null)";
                        else if (!get_string(m, value, message, 4096)) return false;
                        break;
                    case 'd': case 'i': message += std::to_string(static_cast<std::int32_t>(value)); break;
                    case 'u': message += std::to_string(static_cast<std::uint32_t>(value)); break;
                    case 'c': message.push_back(static_cast<char>(value)); break;
                    default:
                        failure = "unsupported guest printf conversion: %" + fmt.substr(i,1);
                        return false;
                }
                if (message.size() > 16384) return false;
            }
            const auto written = std::fwrite(message.data(), 1, message.size(), stdout);
            return m.write_register(0, written == message.size() ? written : Word(-1));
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

    bool call(const char* phase, std::size_t index, Word address, std::array<Word, 8> args = {}) {
        failure.clear();
        trace.clear();
        const auto result = guest.call(address, args, 40'000'000);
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
    std::vector<Cleanup> atexit_;
    std::map<Word, unsigned> locks;
    std::unique_ptr<swordfare::android::Runtime> android;
    std::unique_ptr<swordfare::platform::GuestFiles> files;
    std::unique_ptr<swordfare::Gles1Context> context;
    std::unique_ptr<swordfare::graphics::GuestGles1> graphics;
    swordfare::audio::GuestOpenAL audio;
    Word native_class = 0;
    std::string failure;
    std::vector<std::pair<std::string,Word>> trace;
};

} // namespace

int main(int argc, char** argv) {
    try {
        const bool draw = argc == 4 && std::string(argv[1]) == "--first-frame";
        if (argc != 1 && (argc != 4 || (std::string(argv[1]) != "--through-jni" && !draw)))
            throw std::runtime_error("expected --through-jni ASSETS FRESH_STATE or no arguments");
        const bool through_jni = argc == 4;
        auto image = swordfare::loader::read_plan(std::cin);
        Probe runtime;
        if (!runtime.initialize_memory()) throw std::runtime_error("could not map runner memory");
        if (through_jni && !runtime.prepare_android(argv[2], argv[3]))
            throw std::runtime_error("could not build Android JNI tables");
        const auto missing = swordfare::loader::relocate_imports(image, [&](const Import& import) {
            return runtime.resolve(import);
        });
        if (!missing.empty()) {
            for (const auto& name : missing) std::cerr << "unresolved object/import: " << name << '\n';
            return 1;
        }
        for (const auto& region : image.regions) {
            if (!runtime.guest.map_region(region.address, region.bytes.size(),
                                          {bool(region.flags & 4), bool(region.flags & 2),
                                           bool(region.flags & 1)},
                                          region.bytes.data(), region.bytes.size()))
                throw std::runtime_error("could not map prepared guest region");
        }
        std::size_t i = 0;
        for (const auto pc : image.initializers)
            if (!runtime.call("initializer", i++, pc)) return 1;
        std::cout << "stock_dynamic_initializers=" << i << '\n';
        if (through_jni) {
            const std::filesystem::path state(argv[3]);
            if (!std::filesystem::is_directory(state / "files") ||
                !std::filesystem::is_directory(state / "cache"))
                throw std::runtime_error("JNI diagnostic needs precreated private files/cache directories");
            if (!runtime.try_android_start(image.base, state)) return 1;
            std::cout << "stock_jni_setup_application_returned=true\n";
            if (draw) {
                if (!runtime.view_and_frame(image.base)) return 1;
                std::cout << "stock_first_frame_and_quit_returned=true\n";
            }
        }
        // The diagnostic probe exits after initialization; it is not the game lifecycle.
        while (!runtime.atexit_.empty()) {
            const auto entry = runtime.atexit_.back();
            runtime.atexit_.pop_back();
            if (!runtime.call("atexit", runtime.atexit_.size(), entry.fn, {entry.arg})) return 1;
        }
        std::cout << "registered_destructors_finished=true\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "swordfare-init: " << ex.what() << '\n';
        return 1;
    }
}

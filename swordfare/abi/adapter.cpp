#include "backend.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <new>
#include <string_view>
#include <thread>
#include <utility>

using swordfare::abi::Backend;
using swordfare::abi::Factory;
using swordfare::abi::Outcome;
using swordfare::abi::Config;

struct SwordfareRuntime {
    explicit SwordfareRuntime(Factory create) : factory(std::move(create)) {}
    Factory factory;
    std::thread::id thread = std::this_thread::get_id();
};
struct SwordfareSession {
    SwordfareSession(std::unique_ptr<Backend> backend_, std::uint64_t capabilities_)
        : backend(std::move(backend_)), capabilities(capabilities_) {}
    std::unique_ptr<Backend> backend;
    std::thread::id thread = std::this_thread::get_id();
    std::uint64_t capabilities = 0;
    std::uint64_t steps = 0;
    std::uint32_t phase = SWORDFARE_PHASE_CREATED;
    bool needs_stop = false;
};

namespace {

constexpr std::uint64_t known_capabilities =
    SWORDFARE_CAP_STEP | SWORDFARE_CAP_BUTTONS | SWORDFARE_CAP_AXES |
    SWORDFARE_CAP_TOUCH | SWORDFARE_CAP_VIDEO | SWORDFARE_CAP_AUDIO;

bool error_valid(const SwordfareErrorV1* error) noexcept {
    return !error || error->struct_size >= sizeof(*error);
}

SwordfareCode report(SwordfareErrorV1* error, SwordfareCode code,
                     std::string_view detail = {}, std::int32_t backend_code = 0) noexcept {
    if (!error) return code;
    error->code = code;
    error->backend_code = backend_code;
    std::memset(error->message, 0, sizeof(error->message));
    std::size_t length = 0;
    for (unsigned char ch : detail) {
        if (!ch || length == sizeof(error->message) - 1) break;
        // Diagnostics are bounded, printable ASCII (and cannot inject lines).
        error->message[length++] = ch >= 32 && ch <= 126 ? static_cast<char>(ch) : '?';
    }
    error->message_length = static_cast<std::uint32_t>(length);
    return code;
}

bool utf8_path(SwordfareTextV1 text) noexcept {
    if (!text.data || !text.length || text.length > SWORDFARE_PATH_LIMIT || text.reserved) return false;
    const auto* p = reinterpret_cast<const unsigned char*>(text.data);
    std::uint32_t i = 0;
    while (i < text.length) {
        const auto first = p[i++];
        if (!first) return false;
        if (first < 0x80) continue;
        unsigned tail = 0;
        std::uint32_t cp = 0, minimum = 0;
        if (first >= 0xc2 && first <= 0xdf) { tail = 1; cp = first & 0x1f; minimum = 0x80; }
        else if (first >= 0xe0 && first <= 0xef) { tail = 2; cp = first & 0x0f; minimum = 0x800; }
        else if (first >= 0xf0 && first <= 0xf4) { tail = 3; cp = first & 7; minimum = 0x10000; }
        else return false;
        if (tail > text.length - i) return false;
        while (tail--) {
            const auto c = p[i++];
            if ((c & 0xc0) != 0x80) return false;
            cp = (cp << 6) | (c & 0x3f);
        }
        if (cp < minimum || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return false;
    }
    return true;
}

SwordfareCode precheck(SwordfareSession* session, SwordfareErrorV1* error) noexcept {
    if (!error_valid(error)) return SWORDFARE_INVALID_ARGUMENT;
    if (!session) return report(error, SWORDFARE_INVALID_ARGUMENT, "null session");
    if (session->thread != std::this_thread::get_id())
        return report(error, SWORDFARE_WRONG_THREAD, "session called on another thread");
    return SWORDFARE_OK;
}

template<class Fn>
SwordfareCode invoke(SwordfareSession& session, SwordfareErrorV1* error, Fn&& fn) noexcept {
    try {
        auto outcome = fn();
        if (outcome.error) {
            session.phase = SWORDFARE_PHASE_FAILED;
            return report(error, SWORDFARE_BACKEND_FAILURE, outcome.message, outcome.error);
        }
        return report(error, SWORDFARE_OK);
    } catch (const std::bad_alloc&) {
        session.phase = SWORDFARE_PHASE_FAILED;
        return report(error, SWORDFARE_OUT_OF_MEMORY, "out of memory in backend operation");
    } catch (...) {
        session.phase = SWORDFARE_PHASE_FAILED;
        // Never pass arbitrary exception text (it may contain host paths).
        return report(error, SWORDFARE_BACKEND_FAILURE, "backend operation threw");
    }
}

SwordfareCode create(SwordfareRuntime* runtime, const SwordfareConfigV1* config,
                    SwordfareSession** out, SwordfareErrorV1* error) noexcept {
    if (!error_valid(error)) return SWORDFARE_INVALID_ARGUMENT;
    if (!out) return report(error, SWORDFARE_INVALID_ARGUMENT, "null session output");
    *out = nullptr;
    if (!runtime || !config || config->struct_size < sizeof(*config) || config->flags ||
        (config->required_capabilities & ~known_capabilities) ||
        !utf8_path(config->stock_package) || !utf8_path(config->assets_directory) ||
        !utf8_path(config->state_directory))
        return report(error, SWORDFARE_INVALID_ARGUMENT, "invalid session configuration");
    if (runtime->thread != std::this_thread::get_id())
        return report(error, SWORDFARE_WRONG_THREAD, "runtime called on another thread");
    if (!runtime->factory) return report(error, SWORDFARE_UNSUPPORTED, "no backend installed");
    try {
        Config options{
            std::string(config->stock_package.data, config->stock_package.length),
            std::string(config->assets_directory.data, config->assets_directory.length),
            std::string(config->state_directory.data, config->state_directory.length),
            config->required_capabilities,
        };
        Outcome outcome;
        auto backend = runtime->factory(std::move(options), outcome);
        if (!backend || outcome.error)
            return report(error, SWORDFARE_BACKEND_FAILURE,
                          outcome.message.empty() ? "backend creation failed" : std::string_view(outcome.message),
                          outcome.error);
        const auto available = backend->capabilities() & known_capabilities;
        if ((available & config->required_capabilities) != config->required_capabilities)
            return report(error, SWORDFARE_UNSUPPORTED, "required capability is unavailable");
        *out = new SwordfareSession(std::move(backend), available);
        return report(error, SWORDFARE_OK);
    } catch (const std::bad_alloc&) {
        return report(error, SWORDFARE_OUT_OF_MEMORY, "out of memory creating session");
    } catch (...) {
        return report(error, SWORDFARE_BACKEND_FAILURE, "backend creation threw");
    }
}

SwordfareCode start(SwordfareSession* session, SwordfareErrorV1* error) noexcept {
    if (auto check = precheck(session, error); check != SWORDFARE_OK) return check;
    if (session->phase != SWORDFARE_PHASE_CREATED)
        return report(error, SWORDFARE_INVALID_STATE, "session cannot start in this phase");
    session->needs_stop = true;
    const auto rc = invoke(*session, error, [&] { return session->backend->start(); });
    if (rc == SWORDFARE_OK) session->phase = SWORDFARE_PHASE_RUNNING;
    return rc;
}

SwordfareCode step(SwordfareSession* session, std::uint32_t elapsed_us, SwordfareErrorV1* error) noexcept {
    if (auto check = precheck(session, error); check != SWORDFARE_OK) return check;
    if (session->phase != SWORDFARE_PHASE_RUNNING)
        return report(error, SWORDFARE_INVALID_STATE, "session is not running");
    if (!elapsed_us || elapsed_us > SWORDFARE_STEP_LIMIT_US)
        return report(error, SWORDFARE_INVALID_ARGUMENT, "step duration out of range");
    if (!(session->capabilities & SWORDFARE_CAP_STEP))
        return report(error, SWORDFARE_UNSUPPORTED, "synchronous step not available");
    auto rc = invoke(*session, error, [&] { return session->backend->step(elapsed_us); });
    if (rc == SWORDFARE_OK && session->steps != UINT64_MAX) ++session->steps;
    return rc;
}

// 0 means malformed; otherwise the required capability.
std::uint64_t validate_input(const SwordfareInputV1& value) noexcept {
    constexpr int32_t one = 65536;
    switch (value.kind) {
    case SWORDFARE_INPUT_BUTTON:
        return value.id >= SWORDFARE_BUTTON_LEFT && value.id <= SWORDFARE_BUTTON_BACK &&
               (value.value == 0 || value.value == 1) && !value.value_y ? SWORDFARE_CAP_BUTTONS : 0;
    case SWORDFARE_INPUT_AXIS:
        return value.id >= SWORDFARE_AXIS_MOVE_X && value.id <= SWORDFARE_AXIS_MOVE_Y &&
               value.value >= -one && value.value <= one && !value.value_y ? SWORDFARE_CAP_AXES : 0;
    case SWORDFARE_INPUT_TOUCH_DOWN:
    case SWORDFARE_INPUT_TOUCH_MOVE:
    case SWORDFARE_INPUT_TOUCH_UP:
        return value.id < 16 && value.value >= 0 && value.value <= one &&
               value.value_y >= 0 && value.value_y <= one ? SWORDFARE_CAP_TOUCH : 0;
    default: return 0;
    }
}

SwordfareCode submit_input(SwordfareSession* session, const SwordfareInputV1* inputs,
                           std::uint32_t count, SwordfareErrorV1* error) noexcept {
    if (auto check = precheck(session, error); check != SWORDFARE_OK) return check;
    if (session->phase != SWORDFARE_PHASE_RUNNING)
        return report(error, SWORDFARE_INVALID_STATE, "session is not running");
    if (count > SWORDFARE_INPUT_LIMIT || (count && !inputs))
        return report(error, SWORDFARE_INVALID_ARGUMENT, "invalid input batch");
    if (!count) return report(error, SWORDFARE_OK);
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto cap = validate_input(inputs[i]);
        if (!cap) return report(error, SWORDFARE_INVALID_ARGUMENT, "invalid input record");
        if (!(session->capabilities & cap))
            return report(error, SWORDFARE_UNSUPPORTED, "input operation not available");
    }
    return invoke(*session, error, [&] { return session->backend->input(inputs, count); });
}

SwordfareCode get_status(SwordfareSession* session, SwordfareStatusV1* out,
                         SwordfareErrorV1* error) noexcept {
    if (auto check = precheck(session, error); check != SWORDFARE_OK) return check;
    if (!out || out->struct_size < sizeof(*out))
        return report(error, SWORDFARE_INVALID_ARGUMENT, "status structure too small");
    const auto progress = session->backend->metrics();
    out->phase = session->phase;
    out->capabilities = session->capabilities;
    out->successful_steps = session->steps;
    out->engine_ticks = progress.engine_ticks;
    out->presented_frames = (session->capabilities & SWORDFARE_CAP_VIDEO) ? progress.presented_frames : 0;
    return report(error, SWORDFARE_OK);
}

SwordfareCode stop(SwordfareSession* session, SwordfareErrorV1* error) noexcept {
    if (auto check = precheck(session, error); check != SWORDFARE_OK) return check;
    const auto rc = session->needs_stop ?
        invoke(*session, error, [&] { return session->backend->stop(); }) : report(error, SWORDFARE_OK);
    if (rc == SWORDFARE_OK) {
        session->needs_stop = false;
        session->phase = SWORDFARE_PHASE_STOPPED;
    }
    return rc;
}

SwordfareCode destroy(SwordfareSession* session, SwordfareErrorV1* error) noexcept {
    if (auto check = precheck(session, error); check != SWORDFARE_OK) return check;
    std::unique_ptr<SwordfareSession> owned(session);
    return stop(owned.get(), error);
}

constexpr SwordfareApiV1 api{
    sizeof(SwordfareApiV1), SWORDFARE_ABI_MAJOR, 0, 0,
    create, start, step, submit_input, get_status, stop, destroy,
};
static_assert(sizeof(SwordfareInputV1) == 16);

} // namespace

extern "C" const SwordfareApiV1* swordfare_get_api(std::uint32_t requested_major) {
    return requested_major == SWORDFARE_ABI_MAJOR ? &api : nullptr;
}

namespace swordfare::abi {
Runtime::Runtime(Factory factory) : runtime_(std::make_unique<SwordfareRuntime>(std::move(factory))) {}
Runtime::~Runtime() = default;
} // namespace swordfare::abi

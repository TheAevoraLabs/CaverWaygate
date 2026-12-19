#pragma once

#include "swordfare_abi.h"

#include <functional>
#include <memory>
#include <string>

namespace swordfare::abi {

struct Config {
    std::string stock_package;
    std::string assets_directory;
    std::string state_directory;
    uint64_t required_capabilities = 0;
};

struct Outcome {
    // Use stable backend-local integers for actionable diagnostics.
    int32_t error = 0;
    std::string message;
};

struct Metrics {
    uint64_t engine_ticks = 0;
    uint64_t presented_frames = 0;
};

class Backend {
public:
    virtual ~Backend() noexcept = default;
    // Report only operations this concrete instance can actually perform.
    virtual uint64_t capabilities() const noexcept = 0;
    virtual Metrics metrics() const noexcept = 0;
    virtual Outcome start() = 0;
    virtual Outcome step(uint32_t elapsed_us) = 0;
    // Synchronous borrow. Validate side effects within the backend if its
    // specific operation can fail after adapter input validation.
    virtual Outcome input(const SwordfareInputV1*, uint32_t count) = 0;
    // Accept partial startup and changes after a failed step.
    virtual Outcome stop() = 0;
};

using Factory = std::function<std::unique_ptr<Backend>(Config, Outcome&)>;

// Private C++ injection boundary. Waygate never holds this handle directly.
class Runtime {
public:
    explicit Runtime(Factory);
    ~Runtime();
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;
    SwordfareRuntime* native_handle() noexcept { return runtime_.get(); }
private:
    std::unique_ptr<SwordfareRuntime> runtime_;
};

} // namespace swordfare::abi

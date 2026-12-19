#include "backend.hpp"

#include <cstdio>
#include <stdexcept>
#include <thread>

extern "C" int swordfare_test_c(SwordfareRuntime*);
using namespace swordfare::abi;

namespace {
struct Counts { unsigned stopped = 0; unsigned destroyed = 0; };

struct TestBackend final : Backend {
    TestBackend(Config config, Counts& counts)
        : mode(std::move(config.stock_package)), counts(counts) {
        if (config.assets_directory != "/test/assets" || config.state_directory != "/test/state")
            throw std::runtime_error("wrong config");
    }
    ~TestBackend() noexcept override { ++counts.destroyed; }

    std::uint64_t capabilities() const noexcept override {
        return SWORDFARE_CAP_STEP | SWORDFARE_CAP_BUTTONS | (UINT64_C(1) << 63);
    }
    Metrics metrics() const noexcept override { return {ticks, 9}; }
    Outcome start() override {
        if (mode == "/test/fail") return {141, "x\n" + std::string(300, 'x')};
        running = true;
        return {};
    }
    Outcome step(std::uint32_t elapsed_us) override {
        if (mode == "/test/throw") throw std::runtime_error("don't expose private diagnostic");
        if (!running) return {144, "internal test state"};
        ticks += elapsed_us / 10000 + (jump ? 10 : 0);
        return {};
    }
    Outcome input(const SwordfareInputV1* value, std::uint32_t count) override {
        if (!running || count != 1 || value[0].id != SWORDFARE_BUTTON_JUMP)
            return {143, "unexpected test input batch"};
        jump = value[0].value != 0;
        return {};
    }
    Outcome stop() override {
        ++counts.stopped;
        running = false;
        return mode == "/test/fail-stop" ? Outcome{142, "cleanup failed"} : Outcome{};
    }

    std::string mode;
    Counts& counts;
    std::uint64_t ticks = 0;
    bool running = false, jump = false;
};
}

int main() {
    Counts counts;
    Runtime runtime([&](Config config, Outcome&) -> std::unique_ptr<Backend> {
        if (config.stock_package == "/test/throw-factory")
            throw std::runtime_error("factory private text");
        return std::make_unique<TestBackend>(std::move(config), counts);
    });
    if (swordfare_test_c(runtime.native_handle())) return 1;
    if (counts.stopped != 4 || counts.destroyed != 5) {
        std::fprintf(stderr, "wrong cleanup counts: %u stops, %u destructors\n", counts.stopped, counts.destroyed);
        return 1;
    }

    SwordfareConfigV1 config{sizeof(config), 0,
        {"/test/stock", 11, 0}, {"/test/assets", 12, 0}, {"/test/state", 11, 0}, 0};
    SwordfareSession* session = nullptr;
    const auto* api = swordfare_get_api(1);
    if (api->create(runtime.native_handle(), &config, &session, nullptr)) return 1;
    SwordfareCode wrong_thread = -1;
    std::thread other([&] { wrong_thread = api->destroy(session, nullptr); });
    other.join();
    if (wrong_thread != SWORDFARE_WRONG_THREAD || api->destroy(session, nullptr)) return 1;
    std::puts("Swordfare ABI: C11/C++ link, lifecycle, real backend routing, bounds, error containment, and owning thread passed");
}

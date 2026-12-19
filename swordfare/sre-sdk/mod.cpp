// Stock ARM64 1.4.13 proof; verifies math without touching live game state.
#include <stddef.h>
#include <caver/core/Vector2.h>

static_assert(sizeof(float) == 4 && sizeof(Caver::Vector2) == 8);
static_assert(alignof(Caver::Vector2) == 4);
static_assert(offsetof(Caver::Vector2, x) == 0 && offsetof(Caver::Vector2, y) == 4);

// Return value is a development diagnostic, not part of Kiwi's init contract.
extern "C" __attribute__((visibility("default"))) int mod_init() noexcept {
    const Caver::Vector2 direction(0.0f, -1.0f);
    const float angle = direction.Angle();
    return angle > 4.70f && angle < 4.72f ? 0x535245 : 0;
}

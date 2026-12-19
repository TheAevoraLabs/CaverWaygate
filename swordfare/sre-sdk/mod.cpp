// Stock ARM64 1.4.13 proof; verifies math without touching live game state.
#include <stddef.h>
#include "sre_v1.h"
#include <caver/core/Vector2.h>

static_assert(sizeof(float) == 4 && sizeof(Caver::Vector2) == 8);
static_assert(alignof(Caver::Vector2) == 4);
static_assert(offsetof(Caver::Vector2, x) == 0 && offsetof(Caver::Vector2, y) == 4);

namespace {
bool before = false;
void pre(float dt) {
    if (before || !(dt > 0 && dt <= 0.1f)) __builtin_trap();
    before=true;
}
void post(float dt) {
    if (!before || !(dt > 0 && dt <= 0.1f)) __builtin_trap();
    before=false;
}
}

// Return value is a development diagnostic, not part of Kiwi's init contract.
extern "C" __attribute__((visibility("default"))) int mod_init() noexcept {
    const Caver::Vector2 direction(0.0f, -1.0f);
    const float angle = direction.Angle();
    return angle > 4.70f && angle < 4.72f &&
        swordfare_sre_subscribe_v1(SWORDF_SRE_BEFORE_UPDATE_V1, nullptr)==SWORDF_SRE_INVALID_V1 &&
        swordfare_sre_subscribe_v1(SWORDF_SRE_BEFORE_UPDATE_V1, pre)==SWORDF_SRE_OK_V1 &&
        swordfare_sre_subscribe_v1(SWORDF_SRE_BEFORE_UPDATE_V1, pre)==SWORDF_SRE_ALREADY_REGISTERED_V1 &&
        swordfare_sre_subscribe_v1(SWORDF_SRE_AFTER_UPDATE_V1, post)==SWORDF_SRE_OK_V1
        ? 0x535245 : 0;
}

/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef SWORDF_SRE_V1_H
#define SWORDF_SRE_V1_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define SWORDF_SRE_BEFORE_UPDATE_V1 UINT32_C(1)
#define SWORDF_SRE_AFTER_UPDATE_V1 UINT32_C(2)
typedef void (*SwordfareUpdateCallbackV1)(float elapsed_seconds);
enum SwordfareSreStatusV1 {
    SWORDF_SRE_OK_V1 = 0,
    SWORDF_SRE_INVALID_V1 = 1,
    SWORDF_SRE_ALREADY_REGISTERED_V1 = 2,
    SWORDF_SRE_WRONG_PHASE_V1 = 3,
};
/* Available only during selected module initialization, one callback per
   event/module. Guest AArch64 only. No deregistration or hot unload.
   This is a Swordfare extension, not an existing Kiwi/GlossHook export. */
uint32_t swordfare_sre_subscribe_v1(uint32_t event, SwordfareUpdateCallbackV1 fn);
#ifdef __cplusplus
}
#endif
#endif

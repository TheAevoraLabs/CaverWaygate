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

#define SWORDF_TELEMETRY_VERSION_V1 UINT32_C(1)
#define SWORDF_TELEMETRY_MAX_SAMPLES_V1 120u
#define SWORDF_TELEMETRY_FLAG_HAS_TIMINGS UINT32_C(1)
#define SWORDF_TELEMETRY_FLAG_FULLSCREEN UINT32_C(2)
#define SWORDF_TELEMETRY_FLAG_DESKTOP_GL UINT32_C(4)

enum SwordfareF3ModeV1 {
    SWORDF_F3_OFF_V1 = 0,
    SWORDF_F3_COMPACT_V1 = 1,
    SWORDF_F3_EXPANDED_V1 = 2,
};

typedef struct SwordfareTelemetrySnapshotV1 {
    uint32_t struct_size;
    uint32_t version;
    uint32_t flags;
    uint32_t f3_mode;
    uint32_t orig_debug_toggle_seq;
    float host_fps;
    float frame_time_ms;
    float input_ms;
    float update_ms;
    float draw_ms;
    float present_ms;
    float total_ms;
    float mean_ms;
    float p95_ms;
    float p99_ms;
    float worst_ms;
    float missed_budget_pct;
    uint32_t sample_count;
    float frame_samples_ms[SWORDF_TELEMETRY_MAX_SAMPLES_V1];
    uint32_t render_width;
    uint32_t render_height;
    uint32_t drawable_width;
    uint32_t drawable_height;
    uint32_t render_scale_pct;
    float view_zoom;
    uint32_t enabled_mod_count;
    uint32_t active_hook_count;
    uint32_t sre_callback_count;
    uint32_t reserved0;
    uint64_t guest_anonymous_bytes;
    uint64_t guest_mapped_bytes;
    char host_arch[16];
    char guest_arch[16];
    char backend_name[32];
    char renderer_name[32];
    char elf_sha256_prefix[16];
    char elf_build_id_prefix[16];
} SwordfareTelemetrySnapshotV1;

/* Copies a coherent host telemetry snapshot into validated guest memory.
   Returns SWORDF_SRE_OK_V1 on success, SWORDF_SRE_INVALID_V1 on invalid
   guest pointer or size. Available to guest modules loaded via Swordfare. */
uint32_t swordfare_sre_get_telemetry_v1(SwordfareTelemetrySnapshotV1* out, uint32_t out_size);

#ifdef __cplusplus
}
#endif
#endif

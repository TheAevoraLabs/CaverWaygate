#ifndef SWORDFARE_ABI_H
#define SWORDFARE_ABI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Native calls inside the isolated Swordfare runner. Not an IPC protocol. */
#define SWORDFARE_ABI_MAJOR 1u
#define SWORDFARE_PATH_LIMIT 4096u
#define SWORDFARE_ERROR_MESSAGE_LIMIT 192u
#define SWORDFARE_INPUT_LIMIT 64u
#define SWORDFARE_STEP_LIMIT_US 250000u

typedef struct SwordfareRuntime SwordfareRuntime;
typedef struct SwordfareSession SwordfareSession;
typedef int32_t SwordfareCode;

enum {
    SWORDFARE_OK = 0,
    SWORDFARE_INVALID_ARGUMENT = 1,
    SWORDFARE_INVALID_STATE = 2,
    SWORDFARE_UNSUPPORTED = 3,
    SWORDFARE_BACKEND_FAILURE = 4,
    SWORDFARE_OUT_OF_MEMORY = 5,
    SWORDFARE_WRONG_THREAD = 6
};

enum {
    SWORDFARE_PHASE_CREATED = 1,
    SWORDFARE_PHASE_RUNNING = 2,
    SWORDFARE_PHASE_STOPPED = 3,
    SWORDFARE_PHASE_FAILED = 4
};

#define SWORDFARE_CAP_STEP       (UINT64_C(1) << 0)
#define SWORDFARE_CAP_BUTTONS    (UINT64_C(1) << 1)
#define SWORDFARE_CAP_AXES       (UINT64_C(1) << 2)
#define SWORDFARE_CAP_TOUCH      (UINT64_C(1) << 3)
#define SWORDFARE_CAP_VIDEO      (UINT64_C(1) << 4)
#define SWORDFARE_CAP_AUDIO      (UINT64_C(1) << 5)

enum {
    SWORDFARE_INPUT_BUTTON = 1,
    SWORDFARE_INPUT_AXIS = 2,
    SWORDFARE_INPUT_TOUCH_DOWN = 3,
    SWORDFARE_INPUT_TOUCH_MOVE = 4,
    SWORDFARE_INPUT_TOUCH_UP = 5
};
enum {
    SWORDFARE_BUTTON_LEFT = 1, SWORDFARE_BUTTON_RIGHT = 2,
    SWORDFARE_BUTTON_UP = 3, SWORDFARE_BUTTON_DOWN = 4,
    SWORDFARE_BUTTON_JUMP = 5, SWORDFARE_BUTTON_ATTACK = 6,
    SWORDFARE_BUTTON_MAGIC = 7, SWORDFARE_BUTTON_MENU = 8,
    SWORDFARE_BUTTON_BACK = 9
};
enum { SWORDFARE_AXIS_MOVE_X = 1, SWORDFARE_AXIS_MOVE_Y = 2 };

typedef struct SwordfareTextV1 {
    const char* data; /* Borrowed UTF-8; no embedded NUL. */
    uint32_t length;  /* Bytes, excluding a terminator. */
    uint32_t reserved;
} SwordfareTextV1;

typedef struct SwordfareConfigV1 {
    uint32_t struct_size;
    uint32_t flags; /* Must be zero in ABI 1.0. */
    SwordfareTextV1 stock_package;
    SwordfareTextV1 assets_directory;
    SwordfareTextV1 state_directory;
    uint64_t required_capabilities;
} SwordfareConfigV1;

/* Fixed-stride v1 input array records: no pointer or host-native event union. */
typedef struct SwordfareInputV1 {
    uint32_t kind;
    uint32_t id;     /* Button, axis or touch ID (0..15). */
    int32_t value;   /* Button 0/1; axis signed Q16; touch x unsigned Q16. */
    int32_t value_y; /* Zero except unsigned Q16 touch y. */
} SwordfareInputV1;

typedef struct SwordfareStatusV1 {
    uint32_t struct_size;
    uint32_t phase;
    uint64_t capabilities;
    uint64_t successful_steps; /* Adapter count, not engine ticks or frames. */
    uint64_t engine_ticks;     /* Backend-reported, may remain zero. */
    uint64_t presented_frames; /* Backend-reported, may remain zero. */
} SwordfareStatusV1;

typedef struct SwordfareErrorV1 {
    uint32_t struct_size;
    SwordfareCode code;
    int32_t backend_code;
    uint32_t message_length;
    char message[SWORDFARE_ERROR_MESSAGE_LIMIT]; /* NUL-terminated. */
} SwordfareErrorV1;

typedef struct SwordfareApiV1 {
    uint32_t struct_size;
    uint32_t abi_major;
    uint32_t abi_minor;
    uint32_t reserved;

    SwordfareCode (*create)(SwordfareRuntime*, const SwordfareConfigV1*,
                           SwordfareSession**, SwordfareErrorV1*);
    SwordfareCode (*start)(SwordfareSession*, SwordfareErrorV1*);
    SwordfareCode (*step)(SwordfareSession*, uint32_t elapsed_us, SwordfareErrorV1*);
    SwordfareCode (*submit_input)(SwordfareSession*, const SwordfareInputV1*,
                                 uint32_t count, SwordfareErrorV1*);
    SwordfareCode (*get_status)(SwordfareSession*, SwordfareStatusV1*, SwordfareErrorV1*);
    SwordfareCode (*stop)(SwordfareSession*, SwordfareErrorV1*);
    SwordfareCode (*destroy)(SwordfareSession*, SwordfareErrorV1*);
} SwordfareApiV1;

/* NULL for unsupported major versions. Table storage is process-lifetime. */
const SwordfareApiV1* swordfare_get_api(uint32_t requested_major);

#ifdef __cplusplus
}
#endif
#endif

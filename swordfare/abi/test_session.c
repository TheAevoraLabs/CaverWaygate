#include "swordfare_abi.h"

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "Swordfare ABI:%d: %s\n", __LINE__, #expr); return 1; } } while (0)

static SwordfareTextV1 text(const char* value) {
    SwordfareTextV1 out = {value, (uint32_t)strlen(value), 0};
    return out;
}

int swordfare_test_c(SwordfareRuntime* runtime) {
    const SwordfareApiV1* api = swordfare_get_api(SWORDFARE_ABI_MAJOR);
    SwordfareConfigV1 config = {0};
    SwordfareErrorV1 error = {0};
    SwordfareStatusV1 status = {0};
    SwordfareSession* session = NULL;
    SwordfareInputV1 inputs[] = {
        {SWORDFARE_INPUT_BUTTON, SWORDFARE_BUTTON_JUMP, 1, 0},
        {SWORDFARE_INPUT_AXIS, SWORDFARE_AXIS_MOVE_X, 65536, 0},
    };
    config.struct_size = sizeof(config);
    config.stock_package = text("/test/stock");
    config.assets_directory = text("/test/assets");
    config.state_directory = text("/test/state");
    config.required_capabilities = SWORDFARE_CAP_STEP | SWORDFARE_CAP_BUTTONS;
    error.struct_size = sizeof(error);
    status.struct_size = sizeof(status);

    CHECK(api && api->struct_size >= sizeof(*api) && api->abi_major == 1 && !api->abi_minor);
    CHECK(!swordfare_get_api(0) && !swordfare_get_api(2));
    CHECK(api->create(runtime, &config, NULL, &error) == SWORDFARE_INVALID_ARGUMENT);
    config.struct_size = sizeof(config) - 1;
    CHECK(api->create(runtime, &config, &session, &error) == SWORDFARE_INVALID_ARGUMENT && !session);
    config.struct_size = sizeof(config);
    config.assets_directory = text("\xed\xa0\x80"); /* UTF-8 surrogate */
    CHECK(api->create(runtime, &config, &session, &error) == SWORDFARE_INVALID_ARGUMENT && !session);
    config.assets_directory = text("/test/assets");
    config.required_capabilities |= SWORDFARE_CAP_VIDEO;
    CHECK(api->create(runtime, &config, &session, &error) == SWORDFARE_UNSUPPORTED && !session);
    config.required_capabilities &= ~SWORDFARE_CAP_VIDEO;
    CHECK(api->create(runtime, &config, &session, &error) == SWORDFARE_OK && session);
    CHECK(api->get_status(session, &status, &error) == SWORDFARE_OK);
    CHECK(status.phase == SWORDFARE_PHASE_CREATED && status.successful_steps == 0 && !status.presented_frames);
    CHECK(status.capabilities == (SWORDFARE_CAP_STEP | SWORDFARE_CAP_BUTTONS));
    CHECK(api->step(session, 10000, &error) == SWORDFARE_INVALID_STATE);
    CHECK(api->start(session, &error) == SWORDFARE_OK);
    CHECK(api->start(session, &error) == SWORDFARE_INVALID_STATE);
    CHECK(api->step(session, SWORDFARE_STEP_LIMIT_US + 1, &error) == SWORDFARE_INVALID_ARGUMENT);
    CHECK(api->submit_input(session, inputs, SWORDFARE_INPUT_LIMIT + 1, &error) == SWORDFARE_INVALID_ARGUMENT);
    CHECK(api->submit_input(session, inputs, 2, &error) == SWORDFARE_UNSUPPORTED);
    CHECK(api->step(session, 10000, &error) == SWORDFARE_OK);
    CHECK(api->get_status(session, &status, &error) == SWORDFARE_OK);
    CHECK(status.struct_size == sizeof(status) && status.engine_ticks == 1 && status.successful_steps == 1 &&
          status.phase == SWORDFARE_PHASE_RUNNING);
    CHECK(api->submit_input(session, inputs, 1, &error) == SWORDFARE_OK);
    CHECK(api->step(session, 20000, &error) == SWORDFARE_OK);
    CHECK(api->get_status(session, &status, NULL) == SWORDFARE_OK);
    CHECK(status.engine_ticks == 13 && status.successful_steps == 2 && !status.presented_frames);
    CHECK(api->stop(session, &error) == SWORDFARE_OK);
    CHECK(api->stop(session, &error) == SWORDFARE_OK);
    CHECK(api->get_status(session, &status, &error) == SWORDFARE_OK);
    CHECK(status.phase == SWORDFARE_PHASE_STOPPED && error.code == SWORDFARE_OK && !error.message_length);
    CHECK(api->destroy(session, &error) == SWORDFARE_OK);

    config.stock_package = text("/test/fail");
    CHECK(api->create(runtime, &config, &session, &error) == SWORDFARE_OK);
    CHECK(api->start(session, &error) == SWORDFARE_BACKEND_FAILURE);
    CHECK(error.backend_code == 141 && error.message_length == SWORDFARE_ERROR_MESSAGE_LIMIT - 1 &&
          error.message[error.message_length] == '\0' && error.message[1] == '?');
    CHECK(api->get_status(session, &status, &error) == SWORDFARE_OK && status.phase == SWORDFARE_PHASE_FAILED);
    CHECK(api->destroy(session, &error) == SWORDFARE_OK);

    config.stock_package = text("/test/throw");
    CHECK(api->create(runtime, &config, &session, &error) == SWORDFARE_OK);
    CHECK(api->start(session, &error) == SWORDFARE_OK);
    CHECK(api->step(session, 1000, &error) == SWORDFARE_BACKEND_FAILURE);
    CHECK(!strcmp(error.message, "backend operation threw"));
    CHECK(api->destroy(session, &error) == SWORDFARE_OK);
    config.stock_package = text("/test/throw-factory");
    CHECK(api->create(runtime, &config, &session, &error) == SWORDFARE_BACKEND_FAILURE && !session);
    CHECK(!strcmp(error.message, "backend creation threw"));

    config.stock_package = text("/test/fail-stop");
    CHECK(api->create(runtime, &config, &session, &error) == SWORDFARE_OK);
    CHECK(api->start(session, &error) == SWORDFARE_OK);
    CHECK(api->destroy(session, &error) == SWORDFARE_BACKEND_FAILURE && error.backend_code == 142);
    return 0;
}

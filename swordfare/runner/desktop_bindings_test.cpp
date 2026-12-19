#include "desktop_bindings.h"

#include <array>
#include <cstdio>
#include <utility>
#include <vector>

using swordfare::desktop::Action;
using swordfare::desktop::DesktopBindings;

namespace {
int fail(const char* check) {
    std::fprintf(stderr, "Legacy desktop bindings: %s\n", check);
    return 1;
}
}

int main() {
    using Event = std::pair<Action, bool>;
    constexpr std::array<std::pair<SDL_Keycode, Action>, 14> keys{{
        {SDLK_A,Action::Left}, {SDLK_LEFT,Action::Left},
        {SDLK_D,Action::Right}, {SDLK_RIGHT,Action::Right},
        {SDLK_SPACE,Action::Jump}, {SDLK_UP,Action::Jump},
        {SDLK_J,Action::Attack}, {SDLK_L,Action::Magic},
        {SDLK_E,Action::Interact}, {SDLK_K,Action::Interact},
        {SDLK_Q,Action::SkillPicker}, {SDLK_C,Action::Potion},
        {SDLK_ESCAPE,Action::Pause}, {SDLK_P,Action::Pause},
    }};
    constexpr std::array<std::pair<SDL_GamepadButton, Action>, 9> pads{{
        {SDL_GAMEPAD_BUTTON_DPAD_LEFT,Action::Left}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT,Action::Right},
        {SDL_GAMEPAD_BUTTON_SOUTH,Action::Jump}, {SDL_GAMEPAD_BUTTON_WEST,Action::Attack},
        {SDL_GAMEPAD_BUTTON_EAST,Action::Magic}, {SDL_GAMEPAD_BUTTON_NORTH,Action::Interact},
        {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,Action::SkillPicker},
        {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,Action::Potion}, {SDL_GAMEPAD_BUTTON_START,Action::Pause},
    }};
    DesktopBindings state;
    std::vector<Event> events;
    const auto emit = [&](Action action, bool down) { events.emplace_back(action, down); };
    for (const auto& [key, action] : keys) {
        if (!state.key(key, true, emit) || !state.is_down(action) ||
            !state.key(key, false, emit) || state.is_down(action) ||
            events != std::vector<Event>{{action, true}, {action, false}})
            return fail("keyboard default table");
        events.clear();
    }
    for (const auto& [button, action] : pads) {
        if (!state.controller(10, button, true, emit) || !state.is_down(action) ||
            !state.controller(10, button, false, emit) || state.is_down(action) ||
            events != std::vector<Event>{{action, true}, {action, false}})
            return fail("controller default table");
        events.clear();
    }
    if (state.key(SDLK_F4, true, emit) ||
        state.controller(1, SDL_GAMEPAD_BUTTON_DPAD_UP, true, emit) || !events.empty())
        return fail("unsupported inputs not consumed");

    state.key(SDLK_A, true, emit);
    state.key(SDLK_A, true, emit); // duplicate down cannot own another share
    state.key(SDLK_LEFT, true, emit);
    state.controller(1, SDL_GAMEPAD_BUTTON_DPAD_LEFT, true, emit);
    state.controller(2, SDL_GAMEPAD_BUTTON_DPAD_LEFT, true, emit);
    state.key(SDLK_A, false, emit);
    state.key(SDLK_A, false, emit); // stale key-up
    state.cancel_controller(1, emit);
    state.key(SDLK_LEFT, false, emit);
    if (!state.is_down(Action::Left) || events != std::vector<Event>{{Action::Left,true}})
        return fail("aliases and independent device holders");
    state.cancel_controller(2, emit);
    if (state.is_down(Action::Left) || events != std::vector<Event>{{Action::Left,true},{Action::Left,false}})
        return fail("last owner emits release");
    events.clear();

    state.key(31, SDL_SCANCODE_J, SDLK_J, true, emit);
    state.key(32, SDL_SCANCODE_J, SDLK_J, true, emit);
    // A different layout/keycode on release still relinquishes the same physical press.
    if (!state.key(31, SDL_SCANCODE_J, SDLK_UNKNOWN, false, emit) || !state.is_down(Action::Attack))
        return fail("physical scancode release after layout change");
    state.cancel_keyboard(32, emit);
    if (events != std::vector<Event>{{Action::Attack,true},{Action::Attack,false}})
        return fail("disconnect one keyboard");
    events.clear();

    state.key(SDLK_P, true, emit);
    state.key(SDLK_ESCAPE, true, emit);
    state.controller(2, SDL_GAMEPAD_BUTTON_START, true, emit);
    state.key(SDLK_SPACE, true, emit);
    state.controller(2, SDL_GAMEPAD_BUTTON_SOUTH, true, emit);
    state.cancel_all(emit);
    state.cancel_all(emit);
    state.key(SDLK_SPACE, false, emit);
    state.controller(2, SDL_GAMEPAD_BUTTON_START, false, emit);
    if (state.is_down(Action::Pause) || state.is_down(Action::Jump) ||
        events != std::vector<Event>{{Action::Pause,true},{Action::Jump,true},
                                     {Action::Jump,false},{Action::Pause,false}})
        return fail("focus loss emits one release per action; stale releases ignored");

    std::puts("Legacy desktop bindings: defaults, alias/device ownership, physical release, and focus cancellation passed");
}

#pragma once

#include <SDL3/SDL_events.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <tuple>

namespace swordfare::desktop {

enum class Action : std::uint8_t {
    Left, Right, Jump, Attack, Magic, Interact, SkillPicker, Potion, Pause
};

// Input policy only. The runner decides which guest view may receive an action
// and how to route it. Call from the SDL event thread, dropping key repeats.
// Emit callbacks must not re-enter this object.
class DesktopBindings {
public:
    static std::optional<Action> keyboard_action(SDL_Keycode code) noexcept {
        switch (code) {
        case SDLK_A: case SDLK_LEFT: return Action::Left;
        case SDLK_D: case SDLK_RIGHT: return Action::Right;
        case SDLK_SPACE: case SDLK_UP: return Action::Jump;
        case SDLK_J: return Action::Attack;
        case SDLK_L: return Action::Magic;
        case SDLK_E: case SDLK_K: return Action::Interact;
        case SDLK_Q: return Action::SkillPicker;
        case SDLK_C: return Action::Potion;
        case SDLK_ESCAPE: case SDLK_P: return Action::Pause;
        default: return std::nullopt;
        }
    }

    static std::optional<Action> controller_action(SDL_GamepadButton code) noexcept {
        switch (code) {
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: return Action::Left;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: return Action::Right;
        case SDL_GAMEPAD_BUTTON_SOUTH: return Action::Jump;
        case SDL_GAMEPAD_BUTTON_WEST: return Action::Attack;
        case SDL_GAMEPAD_BUTTON_EAST: return Action::Magic;
        case SDL_GAMEPAD_BUTTON_NORTH: return Action::Interact;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: return Action::SkillPicker;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: return Action::Potion;
        case SDL_GAMEPAD_BUTTON_START: return Action::Pause;
        default: return std::nullopt;
        }
    }

    // true means the event belongs to this map (not necessarily a transition).
    // Prefer the physical overload so layout changes cannot strand a held key.
    template<class Emit>
    bool key(SDL_Keycode code, bool down, Emit&& emit) {
        return key(0, SDL_SCANCODE_UNKNOWN, code, down, emit);
    }

    template<class Emit>
    bool key(SDL_KeyboardID device, SDL_Scancode physical, SDL_Keycode code,
             bool down, Emit&& emit) {
        const auto source = physical == SDL_SCANCODE_UNKNOWN
            ? Source{Kind::Keycode, device, static_cast<std::uint32_t>(code)}
            : Source{Kind::Scancode, device, static_cast<std::uint32_t>(physical)};
        return update(source, keyboard_action(code), down, emit);
    }

    template<class Emit>
    bool controller(SDL_JoystickID device, SDL_GamepadButton code, bool down, Emit&& emit) {
        return update({Kind::Button, device, static_cast<std::uint32_t>(code)},
                      controller_action(code), down, emit);
    }

    template<class Emit>
    void cancel_controller(SDL_JoystickID device, Emit&& emit) {
        cancel_where([&](const Source& source) {
            return source.kind == Kind::Button && source.device == device;
        }, emit);
    }

    template<class Emit>
    void cancel_keyboard(SDL_KeyboardID device, Emit&& emit) {
        cancel_where([&](const Source& source) {
            return source.kind != Kind::Button && source.device == device;
        }, emit);
    }

    // Focus loss/modal transitions cancel every source and synthesize
    // releases. A later stale physical KEY_UP/BUTTON_UP cannot re-release.
    template<class Emit>
    void cancel_all(Emit&& emit) {
        const auto old = owners_;
        held_.clear();
        owners_.fill(0);
        for (std::size_t i = 0; i < old.size(); ++i)
            if (old[i]) emit(static_cast<Action>(i), false);
    }

    bool is_down(Action action) const noexcept {
        return index(action) < owners_.size() && owners_[index(action)] != 0;
    }

private:
    static constexpr std::size_t index(Action action) noexcept {
        return static_cast<std::size_t>(action);
    }
    static constexpr std::size_t action_count = static_cast<std::size_t>(Action::Pause) + 1;

    enum class Kind : std::uint8_t { Keycode, Scancode, Button };
    struct Source {
        Kind kind;
        std::uint32_t device;
        std::uint32_t code;
        bool operator<(const Source& other) const noexcept {
            return std::tie(kind, device, code) < std::tie(other.kind, other.device, other.code);
        }
    };

    template<class Emit>
    bool update(Source source, std::optional<Action> mapped, bool down, Emit& emit) {
        const auto found = held_.find(source);
        if (found != held_.end()) {
            if (!down) {
                const auto action = found->second;
                held_.erase(found);
                if (--owners_[index(action)] == 0) emit(action, false);
            }
            return true;
        }
        if (!mapped) return false;
        if (down) {
            held_.emplace(source, *mapped);
            if (owners_[index(*mapped)]++ == 0) emit(*mapped, true);
        }
        return true;
    }

    template<class Pred, class Emit>
    void cancel_where(Pred&& matches, Emit& emit) {
        std::array<bool, action_count> released{};
        for (auto it = held_.begin(); it != held_.end();) {
            if (!matches(it->first)) {
                ++it;
                continue;
            }
            const auto action = index(it->second);
            it = held_.erase(it);
            if (--owners_[action] == 0) released[action] = true;
        }
        for (std::size_t i = 0; i < released.size(); ++i)
            if (released[i]) emit(static_cast<Action>(i), false);
    }

    std::map<Source, Action> held_;
    std::array<std::size_t, action_count> owners_{};
};

} // namespace swordfare::desktop

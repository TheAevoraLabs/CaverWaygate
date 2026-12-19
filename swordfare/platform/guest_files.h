#pragma once

#include "swordfare/cpu/guest_machine.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string_view>

namespace swordfare::platform {

// Linux host only. Guest paths are resolved relative to pinned directory FDs,
// without following symlinks. Resources are read-only; state must be disposable.
class GuestFiles {
public:
    using Word = cpu::GuestMachine::Address;
    GuestFiles(cpu::GuestMachine&, Word errno_cell, std::filesystem::path state,
               std::filesystem::path resource_root);
    std::optional<cpu::GuestMachine::Import> dispatch(std::string_view) const;
    // Only the Android asset resolver may use approved overlays. Ordinary
    // guest file paths cannot name them, and writable state may not overlap.
    // Opt-in, once before startup: map only guest files/Documents into a separately pinned folder.
    bool use_shared_documents(const std::filesystem::path&);
    bool allow_asset_overlay(const std::filesystem::path&);
    std::optional<int> open_asset_fd(const std::filesystem::path&);

private:
    struct State;
    std::shared_ptr<State> state_;
};

} // namespace swordfare::platform

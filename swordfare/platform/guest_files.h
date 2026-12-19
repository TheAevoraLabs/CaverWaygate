#pragma once

#include "swordfare/cpu/guest_machine.h"

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>

namespace swordfare::platform {

// Linux host only. Guest paths are resolved relative to pinned directory FDs,
// without following symlinks. Resources are read-only; state must be disposable.
class GuestFiles {
public:
    using Word = cpu::GuestMachine::Address;
    using Console = std::function<bool(bool error, std::string_view)>;
    GuestFiles(cpu::GuestMachine&, Word errno_cell, std::filesystem::path state,
               std::filesystem::path resource_root, Console console = {});
    std::optional<cpu::GuestMachine::Import> dispatch(std::string_view) const;
    // The Android resolver may open a pinned overlay by approved host path.
    // Instance resources may also shadow stock logical paths, read-only.
    // Writable guest state must not overlap either kind of overlay.
    // Opt-in, once before startup: map only guest files/Documents into a separately pinned folder.
    // Exact selected Kiwi ID. Package is read-only; writable data/saves have a
    // separate, existing instance directory. Both roots must be disjoint.
    static constexpr std::size_t max_kiwi_mods=128;
    bool mount_kiwi_mod(std::string_view id, const std::filesystem::path& package,
                        const std::filesystem::path& writable);
    bool use_shared_documents(const std::filesystem::path&);
    bool allow_asset_overlay(const std::filesystem::path&, std::size_t limit = 2, bool merge_resources = false);
    std::optional<int> open_asset_fd(const std::filesystem::path&);

private:
    struct State;
    std::shared_ptr<State> state_;
};

} // namespace swordfare::platform

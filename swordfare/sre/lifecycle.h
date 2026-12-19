// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "../loader/plan.h"
#include "../sre-sdk/sre_v1.h"
#include <array>
#include <cstddef>
#include <cstdint>

namespace swordfare::sre {

class Lifecycle {
public:
    static constexpr std::size_t max_modules = 8;
    struct Callback { std::uint32_t event; std::uint64_t address; };
    void begin_module(const loader::Plan& plan) { active_=&plan; first_=count_; }
    void end_module() { active_=nullptr; }
    std::uint32_t subscribe(std::uint64_t event, std::uint64_t address) {
        if (!active_) return SWORDF_SRE_WRONG_PHASE_V1;
        if ((event!=SWORDF_SRE_BEFORE_UPDATE_V1 && event!=SWORDF_SRE_AFTER_UPDATE_V1) ||
            !address || address%4 || count_>=entries_.size()) return SWORDF_SRE_INVALID_V1;
        bool owned=false;
        for (const auto& region:active_->regions) {
            if (!(region.flags&1) || address<region.address || region.bytes.size()<4) continue;
            if (address-region.address<=region.bytes.size()-4) { owned=true; break; }
        }
        if (!owned) return SWORDF_SRE_INVALID_V1;
        for (std::size_t i=first_; i<count_; ++i)
            if (entries_[i].event==event) return SWORDF_SRE_ALREADY_REGISTERED_V1;
        entries_[count_++]={static_cast<std::uint32_t>(event),address};
        return SWORDF_SRE_OK_V1;
    }
    const Callback* begin() const { return entries_.data(); }
    const Callback* end() const { return entries_.data()+count_; }
    std::size_t size() const { return count_; }
private:
    const loader::Plan* active_=nullptr;
    std::size_t first_=0, count_=0;
    std::array<Callback,max_modules*2> entries_{};
};

} // namespace swordfare::sre

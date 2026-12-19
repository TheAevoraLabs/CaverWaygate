// SPDX-License-Identifier: GPL-3.0-only
#include "lifecycle.h"
#include <cassert>
#include <iostream>

int main() {
    using swordfare::loader::Plan;
    swordfare::sre::Lifecycle callbacks;
    constexpr auto pre=SWORDF_SRE_BEFORE_UPDATE_V1, post=SWORDF_SRE_AFTER_UPDATE_V1;
    Plan first, second;
    first.regions={{0x10000,5,{0,0,0,0,0,0,0,0}},{0x20000,6,{0,0,0,0}}};
    second.regions={{0x30000,5,{0,0,0,0}}};
    assert(callbacks.subscribe(pre,0x10000)==SWORDF_SRE_WRONG_PHASE_V1);
    callbacks.begin_module(first);
    assert(callbacks.subscribe(0,0x10000)==SWORDF_SRE_INVALID_V1);
    assert(callbacks.subscribe(pre,0)==SWORDF_SRE_INVALID_V1);
    assert(callbacks.subscribe(pre,0x10002)==SWORDF_SRE_INVALID_V1);
    assert(callbacks.subscribe(pre,0x10008)==SWORDF_SRE_INVALID_V1);
    assert(callbacks.subscribe(pre,0x20000)==SWORDF_SRE_INVALID_V1);
    assert(callbacks.subscribe(pre,0x30000)==SWORDF_SRE_INVALID_V1);
    assert(callbacks.subscribe(pre,0x10000)==SWORDF_SRE_OK_V1);
    assert(callbacks.subscribe(pre,0x10004)==SWORDF_SRE_ALREADY_REGISTERED_V1);
    assert(callbacks.subscribe(post,0x10004)==SWORDF_SRE_OK_V1);
    callbacks.end_module();
    callbacks.begin_module(second);
    assert(callbacks.subscribe(pre,0x10000)==SWORDF_SRE_INVALID_V1);
    assert(callbacks.subscribe(pre,0x30000)==SWORDF_SRE_OK_V1);
    callbacks.end_module();
    assert(callbacks.subscribe(post,0x30000)==SWORDF_SRE_WRONG_PHASE_V1);
    assert(callbacks.size()==3 && callbacks.begin()[2].address==0x30000);
    std::cout<<"SRE lifecycle checks passed\n";
}

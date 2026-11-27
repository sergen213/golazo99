// SPDX-License-Identifier: GPL-3.0-or-later
#include "f99/physics/jolt.hpp"

#include <Jolt/Jolt.h>

#include <Jolt/Core/Factory.h>
#include <Jolt/RegisterTypes.h>

#include <mutex>

namespace f99::physics {

void ensureJolt() {
    static std::once_flag once;
    std::call_once(once, [] {
        JPH::RegisterDefaultAllocator();
        JPH::Factory::sInstance = new JPH::Factory(); // process lifetime: physics systems may outlive any owner
        JPH::RegisterTypes();
    });
}

} // namespace f99::physics

// SPDX-License-Identifier: GPL-3.0-or-later
// One-time Jolt Physics registration shared by every physics user (simulation ball, presentation world).
// Include <Jolt/Jolt.h> before any other Jolt header in the translation units that use Jolt.
#pragma once

namespace f99::physics {

// Registers the default allocator, creates the Factory and registers all shape/constraint types once per
// process (thread-safe, idempotent). Call before creating a JPH::PhysicsSystem or any shape.
void ensureJolt();

} // namespace f99::physics

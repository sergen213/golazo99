# SPDX-License-Identifier: GPL-3.0-or-later
# scene_physics area: enhanced match scene Jolt physics (ball spin, nets, flags; presentation/src/physics_world.cpp, docs/PHYSICS.md).
f99_test(test_scene_physics test_scene_physics.cpp)
target_link_libraries(test_scene_physics PRIVATE f99_presentation f99_physics)
target_include_directories(test_scene_physics PRIVATE ${PROJECT_SOURCE_DIR}/presentation/src)

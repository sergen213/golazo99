# SPDX-License-Identifier: GPL-3.0-or-later
# weather_physics area: enhanced 3D rain / snow through Jolt (presentation/src/weather_physics.cpp, docs/PHYSICS.md).
f99_test(test_weather_physics test_weather_physics.cpp)
target_link_libraries(test_weather_physics PRIVATE f99_presentation f99_physics)
target_include_directories(test_weather_physics PRIVATE ${PROJECT_SOURCE_DIR}/presentation/src)

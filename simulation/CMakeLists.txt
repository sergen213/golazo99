# SPDX-License-Identifier: GPL-3.0-or-later
# Match simulation reconstructed from FIFA99.EXE v1.1 (no rendering/platform dependencies).
# Add to the root with add_subdirectory(simulation). See docs/SIMULATION_STATUS.md.
file(GLOB F99_SIM_SOURCES CONFIGURE_DEPENDS src/*.cpp)
add_library(f99_sim STATIC ${F99_SIM_SOURCES})
target_include_directories(f99_sim PUBLIC include)
target_link_libraries(f99_sim PUBLIC f99_formats f99_core)
# Opt-in Jolt ball contacts (ball_jolt.cpp). No FP contraction there: Jolt's inline math must round like the
# CROSS_PLATFORM_DETERMINISTIC library on every machine of a lockstep game.
target_link_libraries(f99_sim PRIVATE f99_physics)
set_source_files_properties(src/ball_jolt.cpp PROPERTIES COMPILE_OPTIONS -ffp-contract=off)

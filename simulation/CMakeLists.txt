# SPDX-License-Identifier: GPL-3.0-or-later
# Match simulation reconstructed from FIFA99.EXE v1.1 (no rendering/platform dependencies).
# Add to the root with add_subdirectory(simulation). See docs/SIMULATION_STATUS.md.
file(GLOB F99_SIM_SOURCES CONFIGURE_DEPENDS src/*.cpp)
add_library(f99_sim STATIC ${F99_SIM_SOURCES})
target_include_directories(f99_sim PUBLIC include)
target_link_libraries(f99_sim PUBLIC f99_formats f99_core)

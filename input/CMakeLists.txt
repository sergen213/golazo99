# SPDX-License-Identifier: GPL-3.0-or-later
# SDL3 keyboard/mouse/gamepad input -> exe pad words for the simulation (docs/INPUT.md).
# Uses only the header-only sim types (ControllerState), not the f99_sim library.
add_library(f99_input STATIC src/input.cpp)
target_include_directories(f99_input PUBLIC include ${PROJECT_SOURCE_DIR}/simulation/include)
target_link_libraries(f99_input PUBLIC f99_config f99_platform)

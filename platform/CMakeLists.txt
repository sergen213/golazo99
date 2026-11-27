# SPDX-License-Identifier: GPL-3.0-or-later
# OS integration: SDL3 window/event pump and Linux XDG base directories.
find_package(SDL3 REQUIRED CONFIG)
add_library(f99_platform STATIC src/window.cpp src/paths.cpp)
target_include_directories(f99_platform PUBLIC include)
target_link_libraries(f99_platform PUBLIC SDL3::SDL3 f99_core)

# SPDX-License-Identifier: GPL-3.0-or-later
# OS integration: SDL3 window/event pump; per-user directories, the executable's path and process start-up
# (f99_paths, no SDL).
find_package(SDL3 REQUIRED CONFIG)
add_library(f99_paths STATIC src/paths.cpp src/process.cpp)
target_include_directories(f99_paths PUBLIC include)
add_library(f99_platform STATIC src/window.cpp)
target_include_directories(f99_platform PUBLIC include)
target_link_libraries(f99_platform PUBLIC SDL3::SDL3 f99_core f99_paths)

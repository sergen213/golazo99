# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.28)
project(fifa99native VERSION 0.10.0 LANGUAGES CXX)

# C++26 (ISO DIS approved March 2026; GCC 16 / Clang 23 support it). Only C++23-era
# library features are relied on; see docs/TOOLCHAIN.md.
set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

add_compile_options(-Wall -Wextra -Wpedantic)
option(F99_SANITIZE "Build with ASan/UBSan" OFF)
if(F99_SANITIZE)
  add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
  add_link_options(-fsanitize=address,undefined)
endif()

# Path to user-supplied original game files used by asset tests (never committed).
set(F99_GAME_DIR "" CACHE PATH "Directory containing an original FIFA 99 install/CD (tests that need it are skipped when empty)")

include(packaging/windows/windows.cmake)

enable_testing()
add_subdirectory(core)
add_subdirectory(formats)
add_subdirectory(assets)
add_subdirectory(audio)
add_subdirectory(platform)
add_subdirectory(physics)
add_subdirectory(simulation)
add_subdirectory(gameplay)
add_subdirectory(ui)
add_subdirectory(config)
add_subdirectory(input)
add_subdirectory(renderer)
add_subdirectory(presentation)
add_subdirectory(net)
add_subdirectory(app)
add_subdirectory(launcher)
add_subdirectory(packaging)
add_subdirectory(tools)
add_subdirectory(tests)

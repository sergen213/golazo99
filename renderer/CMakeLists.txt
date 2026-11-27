# SPDX-License-Identifier: GPL-3.0-or-later
# Backend-neutral renderer types (camera, sprite batch, presentation layout) + Vulkan backend.
find_package(glm REQUIRED CONFIG)
add_library(f99_renderer STATIC src/renderer.cpp)
target_include_directories(f99_renderer PUBLIC include)
target_link_libraries(f99_renderer PUBLIC glm::glm-header-only)
target_compile_definitions(f99_renderer PUBLIC GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS)
add_subdirectory(vulkan)

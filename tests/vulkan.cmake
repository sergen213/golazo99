# SPDX-License-Identifier: GPL-3.0-or-later
# vulkan area: platform (XDG paths), renderer layout, headless Vulkan backend.
# Vulkan tests force the validation layer on and fail on any validation message;
# they exit 77 (skip) when no Vulkan device exists.
f99_test(test_platform_paths test_platform_paths.cpp)
target_link_libraries(test_platform_paths PRIVATE f99_platform)
f99_test(test_renderer_layout test_renderer_layout.cpp)
target_link_libraries(test_renderer_layout PRIVATE f99_renderer)
foreach(t test_vulkan_offscreen test_vulkan_resources test_vulkan_assets)
  f99_test(${t} ${t}.cpp)
  target_link_libraries(${t} PRIVATE f99_renderer_vk)
endforeach()
target_link_libraries(test_vulkan_assets PRIVATE f99_scenes)
# Window path through SDL's offscreen video driver (VK_EXT_headless_surface): no window
# appears; resizes and toggles fullscreen to force swapchain recreation, fails on any
# validation message (exit 3).
if(F99_GAME_DIR)
  set(validation 1)
  if(CMAKE_CROSSCOMPILING) # under Wine: no layers (tests/CMakeLists.txt)
    set(validation 0)
  endif()
  add_test(NAME fifa99_window_smoke COMMAND fifa99 --scene pitch --frames 150 --smoke --mode enhanced --aspect wide)
  set_tests_properties(fifa99_window_smoke PROPERTIES
    ENVIRONMENT "SDL_VIDEODRIVER=offscreen;F99_VK_VALIDATION=${validation};F99_GAME_DIR=${F99_GAME_DIR}"
    SKIP_REGULAR_EXPRESSION "no Vulkan (driver|physical device)")
endif()

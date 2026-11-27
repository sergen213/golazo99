# SPDX-License-Identifier: GPL-3.0-or-later
# Vulkan 1.3 backend. GLSL in shaders/ is compiled by glslc at build time into SPIR-V
# word lists (-mfmt=num) that src/*.cpp #include into uint32_t arrays (`#include "name.ext.inc"`),
# so the binary carries its shaders and needs no runtime shader files.
# Every shader stage file in shaders/ and every src/*.cpp is picked up automatically (pass files add
# themselves without touching this file); *.glsl are shared includes.
find_package(Vulkan REQUIRED COMPONENTS glslc)

file(GLOB F99_SHADERS CONFIGURE_DEPENDS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}/shaders
  shaders/*.vert shaders/*.frag shaders/*.comp shaders/*.rgen shaders/*.rmiss shaders/*.rchit shaders/*.rahit)
file(GLOB F99_SHADER_INCLUDES CONFIGURE_DEPENDS shaders/*.glsl)
set(F99_SHADER_INCS)
foreach(s IN LISTS F99_SHADERS)
  set(out ${CMAKE_CURRENT_BINARY_DIR}/shaders/${s}.inc)
  add_custom_command(OUTPUT ${out}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/shaders
    COMMAND Vulkan::glslc --target-env=vulkan1.3 -O -Werror -mfmt=num -o ${out} ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${s}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shaders/${s} ${F99_SHADER_INCLUDES}
    COMMENT "glslc ${s}" VERBATIM)
  list(APPEND F99_SHADER_INCS ${out})
endforeach()

file(GLOB F99_VK_SOURCES CONFIGURE_DEPENDS src/*.cpp)
add_library(f99_renderer_vk STATIC ${F99_VK_SOURCES} ${F99_SHADER_INCS})
target_include_directories(f99_renderer_vk PUBLIC include PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/shaders)
target_link_libraries(f99_renderer_vk PUBLIC f99_renderer Vulkan::Vulkan PRIVATE f99_core)
# Vulkan structs are initialised as `VkFoo x{VK_STRUCTURE_TYPE_FOO}` (rest zeroed) on purpose.
target_compile_options(f99_renderer_vk PRIVATE -Wno-missing-field-initializers)

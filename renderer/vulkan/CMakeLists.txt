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

# AMD FidelityFX SDK v1.1.4 / FSR 3.1.4 upscaler, frame interpolation, optical flow + Vulkan backend (MIT; ported from
# IKV, third_party/FidelityFX-SDK/F99-PROVENANCE.txt). tools/ffx_fsr3_blobs.py replaces the SDK's Windows-only
# FidelityFX_SC: glslc SPIR-V + descriptor reflection. Frame-generation pacing/presentation is the renderer's (present()).
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
set(F99_FFX ${PROJECT_SOURCE_DIR}/third_party/FidelityFX-SDK)
set(F99_FFX_BLOBS ${CMAKE_CURRENT_BINARY_DIR}/generated/f99_fsr3_blobs.h)
file(GLOB_RECURSE F99_FFX_GPU CONFIGURE_DEPENDS ${F99_FFX}/sdk/include/FidelityFX/gpu/*.h ${F99_FFX}/sdk/src/backends/vk/shaders/*.glsl)
add_custom_command(OUTPUT ${F99_FFX_BLOBS}
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/generated
  COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/tools/ffx_fsr3_blobs.py --glslc $<TARGET_FILE:Vulkan::glslc>
    --sdk ${F99_FFX} --output ${F99_FFX_BLOBS}
  DEPENDS ${PROJECT_SOURCE_DIR}/tools/ffx_fsr3_blobs.py ${F99_FFX_GPU}
  COMMENT "FSR 3.1.4 shader blobs" VERBATIM)
set(F99_FFX_SOURCES ${F99_FFX}/sdk/src/components/fsr3upscaler/ffx_fsr3upscaler.cpp
  ${F99_FFX}/sdk/src/components/frameinterpolation/ffx_frameinterpolation.cpp
  ${F99_FFX}/sdk/src/components/opticalflow/ffx_opticalflow.cpp
  ${F99_FFX}/sdk/src/backends/vk/ffx_vk.cpp ${F99_FFX}/sdk/src/shared/ffx_assert.cpp
  ${F99_FFX}/sdk/src/shared/ffx_message.cpp ${F99_FFX}/sdk/src/shared/ffx_object_management.cpp
  ${F99_FFX}/sdk/src/shared/ffx_breadcrumbs_list.cpp)
add_library(f99_fsr3 STATIC ${F99_FFX_SOURCES} fsr/fsr3.cpp ${F99_FFX_BLOBS})
set_source_files_properties(${F99_FFX_SOURCES} PROPERTIES COMPILE_OPTIONS "-w") # upstream sources (local patches: provenance)
target_include_directories(f99_fsr3 SYSTEM PRIVATE ${F99_FFX}/sdk/include ${F99_FFX}/sdk/src/shared
  ${F99_FFX}/sdk/src/backends/shared ${F99_FFX}/sdk/src/components ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_include_directories(f99_fsr3 PUBLIC fsr)
target_compile_options(f99_fsr3 PRIVATE -include ${PROJECT_SOURCE_DIR}/third_party/ikv-ffx-posix/ikv_ffx_posix.h -Wno-missing-field-initializers)
target_compile_features(f99_fsr3 PUBLIC cxx_std_20)
target_link_libraries(f99_fsr3 PUBLIC Vulkan::Vulkan)

file(GLOB F99_VK_SOURCES CONFIGURE_DEPENDS src/*.cpp)
add_library(f99_renderer_vk STATIC ${F99_VK_SOURCES} ${F99_SHADER_INCS})
target_include_directories(f99_renderer_vk PUBLIC include PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/shaders)
target_link_libraries(f99_renderer_vk PUBLIC f99_renderer Vulkan::Vulkan PRIVATE f99_core f99_fsr3)
# Vulkan structs are initialised as `VkFoo x{VK_STRUCTURE_TYPE_FOO}` (rest zeroed) on purpose.
target_compile_options(f99_renderer_vk PRIVATE -Wno-missing-field-initializers)

# SPDX-License-Identifier: GPL-3.0-or-later
# Jolt Physics 5.6.0 (MIT, third_party/JoltPhysics, F99-PROVENANCE.txt): gameplay ball contacts (simulation, opt-in)
# and the enhanced match scene's physics world (presentation: ball spin, goal nets, corner flags, weather).
# Cross-platform deterministic float math (netplay lockstep and replays need bit-equal results on every CPU), no
# AVX (the AppImage runs on any x86-64-v2 CPU), no samples/tests/GPU compute, no Jolt profiler/debug renderer.
foreach(v USE_AVX USE_AVX2 USE_AVX512 USE_LZCNT USE_TZCNT USE_F16C USE_FMADD ENABLE_ALL_WARNINGS OVERRIDE_CXX_FLAGS
          GENERATE_DEBUG_SYMBOLS DEBUG_RENDERER_IN_DEBUG_AND_RELEASE PROFILER_IN_DEBUG_AND_RELEASE INTERPROCEDURAL_OPTIMIZATION
          ENABLE_OBJECT_STREAM ENABLE_INSTALL JPH_USE_DX12 JPH_USE_VK JPH_USE_MTL JPH_USE_CPU_COMPUTE
          FLOATING_POINT_EXCEPTIONS_ENABLED TARGET_UNIT_TESTS TARGET_HELLO_WORLD TARGET_PERFORMANCE_TEST TARGET_SAMPLES
          TARGET_VIEWER)
  set(${v} OFF)
endforeach()
set(CROSS_PLATFORM_DETERMINISTIC ON)
set(CPP_RTTI_ENABLED ON) # our code subclasses Jolt listeners/filters
add_subdirectory(${PROJECT_SOURCE_DIR}/third_party/JoltPhysics/Build ${CMAKE_CURRENT_BINARY_DIR}/jolt EXCLUDE_FROM_ALL)
target_compile_options(Jolt PRIVATE -w) # upstream code, not ours to lint
set_target_properties(Jolt PROPERTIES POSITION_INDEPENDENT_CODE ON)

add_library(f99_physics STATIC src/jolt.cpp)
target_include_directories(f99_physics PUBLIC include)
target_link_libraries(f99_physics PUBLIC Jolt)

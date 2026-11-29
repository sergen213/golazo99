# SPDX-License-Identifier: GPL-3.0-or-later
# Assert-based test executables, registered with CTest. Tests needing original game
# files read F99_GAME_DIR from the environment and return 77 (skip) when it is unset.
if(NOT F99_GAME_DIR AND DEFINED ENV{F99_GAME_DIR})
  set(F99_GAME_DIR "$ENV{F99_GAME_DIR}")
endif()
function(f99_test name)
  add_executable(${name} ${ARGN})
  target_link_libraries(${name} PRIVATE f99_formats f99_core)
  target_include_directories(${name} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
  if(WIN32)
    target_compile_options(${name} PRIVATE -include ${CMAKE_CURRENT_SOURCE_DIR}/win_compat.hpp)
  endif()
  if(CMAKE_CROSSCOMPILING) # run under Wine, whose Vulkan exposes no layers: the native test runs cover validation
    target_compile_definitions(${name} PRIVATE F99_TEST_NO_VK_VALIDATION)
  endif()
  add_test(NAME ${name} COMMAND ${name})
  set_tests_properties(${name} PROPERTIES SKIP_RETURN_CODE 77)
  # An empty cache value must not mask F99_GAME_DIR exported in the ctest environment.
  if(F99_GAME_DIR)
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "F99_GAME_DIR=${F99_GAME_DIR}")
  endif()
endfunction()
f99_test(test_core test_core.cpp)
f99_test(test_big_refpack test_big_refpack.cpp)
# Before the areas: aiscript/matchplay/net.cmake test it and are included before sim.cmake, so a fresh
# configure (CI, release.sh) would otherwise drop their tests.
option(F99_SIM_LINKS "Build sim targets that need the fully linked simulation" ON)
# Each work area registers its tests in tests/<area>.cmake to avoid edit conflicts.
file(GLOB F99_TEST_AREAS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.cmake)
foreach(a IN LISTS F99_TEST_AREAS)
  include(${a})
endforeach()

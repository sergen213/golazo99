# SPDX-License-Identifier: GPL-3.0-or-later
# The script runs a host executable; the Windows package exercises its own binary under Wine.
if(NOT CMAKE_CROSSCOMPILING)
  add_test(NAME game_self_test
    COMMAND ${CMAKE_COMMAND} -DGAME=$<TARGET_FILE:fifa99> -DDATA=${F99_GAME_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/scripts/self_test.cmake)
  set_tests_properties(game_self_test PROPERTIES TIMEOUT 180 SKIP_REGULAR_EXPRESSION "No original game directory")
endif()

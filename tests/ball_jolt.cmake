# SPDX-License-Identifier: GPL-3.0-or-later
# Jolt gameplay ball physics (area: ball_jolt): determinism, posts/bar, goals, spin, rest, full matches. Needs game data.
if(TARGET f99_sim AND F99_SIM_LINKS)
  f99_test(test_ball_jolt test_ball_jolt.cpp)
  target_link_libraries(test_ball_jolt PRIVATE f99_sim)
  set_tests_properties(test_ball_jolt PROPERTIES TIMEOUT 900)
endif()

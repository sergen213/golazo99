# SPDX-License-Identifier: GPL-3.0-or-later
# Cut-scene script engine + replay/highlight tests (area: aiscript).
if(TARGET f99_sim AND F99_SIM_LINKS)
  f99_test(test_aiscript test_aiscript.cpp)
  target_link_libraries(test_aiscript PRIVATE f99_sim)
  set_tests_properties(test_aiscript PROPERTIES TIMEOUT 600)
endif()
f99_test(test_highlight test_highlight.cpp)
target_link_libraries(test_highlight PRIVATE f99_presentation)

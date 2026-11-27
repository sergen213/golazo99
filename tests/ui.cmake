# SPDX-License-Identifier: GPL-3.0-or-later
# ui area: LAY/VIS/INC layouts, FEMSG symbols, screen loading/draw commands/interaction.
f99_test(test_layout test_layout.cpp)
if(TARGET f99_ui)
  f99_test(test_ui test_ui.cpp)
  target_link_libraries(test_ui PRIVATE f99_ui)
endif()

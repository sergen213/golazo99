# SPDX-License-Identifier: GPL-3.0-or-later
# Needs the f99_ui library (root CMakeLists: add_subdirectory(ui) before tools).
if(TARGET f99_ui)
  add_executable(f99-ui-render main.cpp)
  target_link_libraries(f99-ui-render PRIVATE f99_ui f99_formats f99_core)
  target_include_directories(f99-ui-render PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
endif()

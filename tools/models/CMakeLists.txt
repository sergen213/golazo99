# SPDX-License-Identifier: GPL-3.0-or-later
# PCMD model / player animation tools (models area).
foreach(t model-export anim-inspect)
  string(REPLACE "-" "_" src ${t})
  add_executable(f99-${t} ${src}.cpp)
  target_link_libraries(f99-${t} PRIVATE f99_formats f99_assets f99_core)
  target_include_directories(f99-${t} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
endforeach()

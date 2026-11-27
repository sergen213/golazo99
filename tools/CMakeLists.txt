# SPDX-License-Identifier: GPL-3.0-or-later
# Standalone research/extraction tools: one subdirectory per tool, each with its own CMakeLists.txt.
file(GLOB F99_TOOL_DIRS LIST_DIRECTORIES true CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*)
foreach(d IN LISTS F99_TOOL_DIRS)
  if(IS_DIRECTORY ${d} AND EXISTS ${d}/CMakeLists.txt)
    add_subdirectory(${d})
  endif()
endforeach()

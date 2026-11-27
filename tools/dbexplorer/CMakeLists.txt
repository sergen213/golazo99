# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(f99-dbexplorer main.cpp)
target_link_libraries(f99-dbexplorer PRIVATE f99_formats f99_core)
target_include_directories(f99-dbexplorer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

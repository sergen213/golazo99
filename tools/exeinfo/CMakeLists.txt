# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(f99-exeinfo main.cpp)
target_link_libraries(f99-exeinfo PRIVATE f99_formats f99_core)

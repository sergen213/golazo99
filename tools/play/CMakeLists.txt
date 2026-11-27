# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(f99-play main.cpp)
target_link_libraries(f99-play PRIVATE f99_audio f99_formats f99_core)

# SPDX-License-Identifier: GPL-3.0-or-later
add_executable(f99-commentary-sim main.cpp)
target_link_libraries(f99-commentary-sim PRIVATE f99_match_audio f99_formats f99_core)

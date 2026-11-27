# SPDX-License-Identifier: GPL-3.0-or-later
# User settings (settings.ini) shared by the game and the launcher. See config/include/f99/config/settings.hpp.
add_library(f99_config STATIC src/settings.cpp)
target_include_directories(f99_config PUBLIC include)
target_link_libraries(f99_config PUBLIC f99_platform)

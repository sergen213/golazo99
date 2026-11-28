# SPDX-License-Identifier: GPL-3.0-or-later
# Front-end / pause-menu / pop-up screens: resolution, draw commands, interaction, screen graph,
# and the interactive front end (FrontEnd runtime + per-screen controllers in src/screens).
file(GLOB F99_UI_SOURCES CONFIGURE_DEPENDS src/*.cpp src/screens/*.cpp)
add_library(f99_ui STATIC ${F99_UI_SOURCES})
target_include_directories(f99_ui PUBLIC include PRIVATE src)
target_link_libraries(f99_ui PUBLIC f99_gameplay f99_formats f99_core f99_net)
target_link_libraries(f99_ui PRIVATE f99_config) # MLTIPLYR: settings.ini [network]

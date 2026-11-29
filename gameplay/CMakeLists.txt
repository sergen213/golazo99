# SPDX-License-Identifier: GPL-3.0-or-later
# Game modes, competitions, team management, options and saves (no rendering/platform code).
# Front-end screen controllers that drive this live in ui/src/screens. Docs: docs/GAME_MODES.md,
# docs/FRONTEND.md, docs/formats/SAVEGAME.md, docs/formats/OPTIONS_SAV.md.
file(GLOB F99_GAMEPLAY_SOURCES CONFIGURE_DEPENDS src/*.cpp)
add_library(f99_gameplay STATIC ${F99_GAMEPLAY_SOURCES})
target_include_directories(f99_gameplay PUBLIC include)
target_link_libraries(f99_gameplay PUBLIC f99_sim f99_formats f99_core PRIVATE f99_paths)

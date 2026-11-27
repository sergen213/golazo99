# SPDX-License-Identifier: GPL-3.0-or-later
# Native playback (OpenAL-soft): f99_audio. Add with add_subdirectory(audio) before tools/.
find_package(OpenAL CONFIG REQUIRED)
add_library(f99_audio STATIC src/mixer.cpp)
target_include_directories(f99_audio PUBLIC include)
target_link_libraries(f99_audio PUBLIC f99_formats OpenAL::OpenAL)
# In-match commentary/crowd/SFX director (docs/MATCH_AUDIO.md). Uses only the header-only sim event
# types (simulation/include/f99/sim/events.hpp), not the f99_sim library.
add_library(f99_match_audio STATIC src/match/director.cpp src/match/player.cpp)
target_include_directories(f99_match_audio PUBLIC include ${PROJECT_SOURCE_DIR}/simulation/include)
target_link_libraries(f99_match_audio PUBLIC f99_audio)

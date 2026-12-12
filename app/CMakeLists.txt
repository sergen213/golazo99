# SPDX-License-Identifier: GPL-3.0-or-later
# The game executable. Scenes live in a small library so tests can render them too.
add_library(f99_scenes STATIC scenes.cpp match_demo.cpp)
target_include_directories(f99_scenes PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(f99_scenes PUBLIC f99_presentation f99_renderer f99_formats f99_core)

add_executable(fifa99 main.cpp self_test.cpp self_test_frontend.cpp self_test_match.cpp self_test_render.cpp self_test_net.cpp)
target_include_directories(fifa99 PRIVATE ${PROJECT_SOURCE_DIR}/tools)
target_link_libraries(fifa99 PRIVATE f99_scenes f99_renderer_vk f99_config f99_platform f99_formats f99_core)
f99_windows_app(fifa99 "Golazo99 (FIFA 99 Native)")

# Interactive front end (FrontEndModes): f99_ui screens + gameplay, `fifa99 --scene frontend`.
add_library(f99_frontend_app STATIC frontend.cpp frontend_audio.cpp frontend_preview.cpp)
target_include_directories(f99_frontend_app PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(f99_frontend_app PUBLIC f99_ui f99_gameplay f99_renderer_vk f99_platform f99_formats f99_core)
target_link_libraries(fifa99 PRIVATE f99_frontend_app)

# Playable match (docs/MATCH_PLAY.md): sim + presentation + input + match audio + pause screen.
add_library(f99_match_play STATIC match_play.cpp replay_record.cpp input_map.cpp menu_cursor.cpp graphics.cpp frontend_art.cpp)
target_include_directories(f99_match_play PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(f99_match_play PUBLIC f99_presentation f99_gameplay f99_sim f99_input f99_match_audio f99_ui f99_renderer_vk f99_config f99_platform f99_formats f99_core f99_net f99_perf)
target_link_libraries(f99_frontend_app PUBLIC f99_match_play f99_input f99_config)
target_link_libraries(fifa99 PRIVATE f99_match_play)

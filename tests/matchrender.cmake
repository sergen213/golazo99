# SPDX-License-Identifier: GPL-3.0-or-later
# matchrender area: GPU skinning, snapshot interpolation, camera math, match-demo offscreen render.
# Vulkan tests force validation on and fail on any message; game-data tests skip without F99_GAME_DIR.
f99_test(test_matchrender_skin test_matchrender_skin.cpp)
target_link_libraries(test_matchrender_skin PRIVATE f99_presentation f99_renderer_vk)
f99_test(test_upscale test_upscale.cpp)
target_link_libraries(test_upscale PRIVATE f99_presentation)
f99_test(test_matchrender_math test_matchrender_math.cpp)
target_link_libraries(test_matchrender_math PRIVATE f99_presentation)
f99_test(test_matchrender_demo test_matchrender_demo.cpp)
target_link_libraries(test_matchrender_demo PRIVATE f99_scenes f99_frontend_app)
f99_test(test_replay test_replay.cpp)
target_link_libraries(test_replay PRIVATE f99_presentation)
f99_test(test_weather test_weather.cpp)
target_link_libraries(test_weather PRIVATE f99_presentation)
set_source_files_properties(test_weather.cpp PROPERTIES COMPILE_OPTIONS -ffp-contract=off)

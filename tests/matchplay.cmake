# SPDX-License-Identifier: GPL-3.0-or-later
# matchplay area: playable match glue (app/match_play). The mapping part runs without game data; the
# ingestion and render-rate determinism parts need F99_GAME_DIR and the fully linked simulation.
if(TARGET f99_match_play AND F99_SIM_LINKS)
  f99_test(test_matchplay test_matchplay.cpp)
  target_link_libraries(test_matchplay PRIVATE f99_match_play)
  set_tests_properties(test_matchplay PROPERTIES TIMEOUT 600 ENVIRONMENT "F99_GAME_DIR=${F99_GAME_DIR};SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy")
  f99_test(test_replay_match test_replay_match.cpp)
  target_link_libraries(test_replay_match PRIVATE f99_match_play)
  set_tests_properties(test_replay_match PROPERTIES TIMEOUT 600 ENVIRONMENT "F99_GAME_DIR=${F99_GAME_DIR};SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy")
  f99_test(test_matchrender_pose test_matchrender_pose.cpp)
  target_link_libraries(test_matchrender_pose PRIVATE f99_match_play)
  set_tests_properties(test_matchrender_pose PROPERTIES TIMEOUT 600 ENVIRONMENT "F99_GAME_DIR=${F99_GAME_DIR};SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy")
endif()

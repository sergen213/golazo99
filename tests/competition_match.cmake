# SPDX-License-Identifier: GPL-3.0-or-later
if(TARGET f99_frontend_app AND F99_SIM_LINKS)
  f99_test(test_competition_match test_competition_match.cpp)
  target_link_libraries(test_competition_match PRIVATE f99_frontend_app)
  set_property(TEST test_competition_match APPEND PROPERTY ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy")
endif()

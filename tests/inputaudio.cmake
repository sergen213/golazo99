# SPDX-License-Identifier: GPL-3.0-or-later
# Input (f99_input) and match audio director (f99_match_audio).
if(TARGET f99_input)
  f99_test(test_input test_input.cpp)
  target_link_libraries(test_input PRIVATE f99_input)
  set_tests_properties(test_input PROPERTIES ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy")
endif()
if(TARGET f99_match_audio)
  f99_test(test_match_audio test_match_audio.cpp)
  target_link_libraries(test_match_audio PRIVATE f99_match_audio)
  f99_test(test_match_audio_original test_match_audio_original.cpp)
  target_link_libraries(test_match_audio_original PRIVATE f99_match_audio)
  set_tests_properties(test_match_audio_original PROPERTIES TIMEOUT 600)
endif()

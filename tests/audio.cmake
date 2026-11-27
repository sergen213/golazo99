# SPDX-License-Identifier: GPL-3.0-or-later
# Audio/video formats (SCHl, BNKl, MicroTalk, speech indexes, MIDx, CRDl, MAD) and the f99_audio mixer.
f99_test(test_audio_synthetic test_audio_synthetic.cpp)
f99_test(test_audio_original test_audio_original.cpp)
set_tests_properties(test_audio_original PROPERTIES TIMEOUT 600)
if(TARGET f99_audio)
  f99_test(test_audio_mixer test_audio_mixer.cpp)
  target_link_libraries(test_audio_mixer PRIVATE f99_audio)
endif()

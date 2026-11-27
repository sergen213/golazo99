# SPDX-License-Identifier: GPL-3.0-or-later
# Front end area: gameplay (competitions, transfers, options, saves) and scripted screen flows.
if(TARGET f99_gameplay AND TARGET f99_ui)
  foreach(t test_frontend_gameplay test_frontend_flow test_frontend_season test_frontend_teamsave test_frontend_tactics test_pause_screens)
    f99_test(${t} ${t}.cpp)
    target_link_libraries(${t} PRIVATE f99_ui f99_gameplay)
  endforeach()
endif()
if(TARGET f99_frontend_app)
  f99_test(test_frontend_audio test_frontend_audio.cpp)
  target_link_libraries(test_frontend_audio PRIVATE f99_frontend_app)
endif()

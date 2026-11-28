# SPDX-License-Identifier: GPL-3.0-or-later
# Front end area: gameplay (competitions, transfers, options, saves) and scripted screen flows.
if(TARGET f99_gameplay AND TARGET f99_ui)
  foreach(t test_frontend_gameplay test_frontend_flow test_frontend_season test_frontend_teamsave test_frontend_tactics test_pause_screens
            test_frontend_multiplayer test_options_graphics)
    f99_test(${t} ${t}.cpp)
    target_link_libraries(${t} PRIVATE f99_ui f99_gameplay)
  endforeach()
  target_link_libraries(test_frontend_multiplayer PRIVATE f99_config)
endif()
if(TARGET f99_gameplay AND TARGET f99_ui AND TARGET f99_input)
  f99_test(test_frontend_gamepad test_frontend_gamepad.cpp)
  target_link_libraries(test_frontend_gamepad PRIVATE f99_ui f99_gameplay f99_input)
  set_property(TEST test_frontend_gamepad APPEND PROPERTY ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy")
endif()
if(TARGET f99_frontend_app)
  f99_test(test_frontend_audio test_frontend_audio.cpp)
  target_link_libraries(test_frontend_audio PRIVATE f99_frontend_app)
endif()

# SPDX-License-Identifier: GPL-3.0-or-later
# net area: lockstep protocol (f99_net, docs/NETWORK_PROTOCOL.md) and multiplayer matches.
if(TARGET f99_net)
  f99_test(test_net test_net.cpp)
  target_link_libraries(test_net PRIVATE f99_net)
  target_include_directories(test_net PRIVATE ${PROJECT_SOURCE_DIR}/net/src) # sock.hpp for the fake routers
  set_tests_properties(test_net PROPERTIES TIMEOUT 120)
endif()
# Real matches: local multi-controller play with virtual SDL gamepads, two in-process lockstep peers
# vs a local run, and two fifa99 processes on loopback. Need F99_GAME_DIR and the linked simulation.
if(TARGET f99_match_play AND F99_SIM_LINKS)
  f99_test(test_net_match test_net_match.cpp)
  target_link_libraries(test_net_match PRIVATE f99_match_play)
  set_tests_properties(test_net_match PROPERTIES TIMEOUT 600 ENVIRONMENT "F99_GAME_DIR=${F99_GAME_DIR};SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy")
  add_test(NAME net_two_process COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/net_two_process.sh $<TARGET_FILE:fifa99> "${F99_GAME_DIR}" jolt original)
  add_test(NAME net_two_process_original COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/net_two_process.sh $<TARGET_FILE:fifa99> "${F99_GAME_DIR}" original jolt)
  set_tests_properties(net_two_process net_two_process_original PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600)

  # The MLTIPLYR lobby end to end: two scripted front ends (host INIT / client JOIN, start, Friendly), the client
  # finding the host by unicast (--net-join), by LAN broadcast discovery alone, and on the Internet type by the
  # address or the join code typed into the address box.
  foreach(mode direct lan internet code)
    add_test(NAME net_frontend_two_process_${mode} COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/net_frontend_two_process.sh $<TARGET_FILE:fifa99> "${F99_GAME_DIR}" ${mode})
    set_tests_properties(net_frontend_two_process_${mode} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 600 RUN_SERIAL TRUE)
  endforeach()
endif()
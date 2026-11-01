# Match simulation tests (area: sim). Needs the f99_sim target (root add_subdirectory(simulation)).
# F99_SIM_LINKS: f99_sim does not fully link yet (Anim_evalSkeleton 0x460ACC is unported, see
# docs/SIMULATION_STATUS.md). Tests/tools that pull the whole player pipeline are gated until it does.
option(F99_SIM_LINKS "Build sim targets that need the fully linked simulation" OFF)
if(TARGET f99_sim)
  set(_sim_tests test_sim_core test_gen4tbls)
  if(F99_SIM_LINKS)
    list(APPEND _sim_tests test_sim_players test_sim_team)
  endif()
  foreach(t IN LISTS _sim_tests)
    f99_test(${t} ${t}.cpp)
    target_link_libraries(${t} PRIVATE f99_sim)
  endforeach()
endif()

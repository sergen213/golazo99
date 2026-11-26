# Match simulation tests (area: sim). Needs the f99_sim target (root add_subdirectory(simulation)).
# F99_SIM_LINKS: build the targets that need the fully linked simulation (default ON; f99_sim links).
option(F99_SIM_LINKS "Build sim targets that need the fully linked simulation" ON)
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

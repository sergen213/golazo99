# Headless match runner; unfinished and needs the fully linked simulation (see tests/sim.cmake).
if(F99_SIM_LINKS)
  add_executable(f99-simrun main.cpp)
  target_link_libraries(f99-simrun PRIVATE f99_sim)
endif()

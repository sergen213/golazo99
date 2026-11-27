# SPDX-License-Identifier: GPL-3.0-or-later
# Match simulation tests (area: sim). Needs the f99_sim target (root add_subdirectory(simulation)).
# F99_SIM_LINKS: build the targets that need the fully linked simulation (default ON; f99_sim links).
option(F99_SIM_LINKS "Build sim targets that need the fully linked simulation" ON)
if(TARGET f99_sim)
  set(_sim_tests test_sim_core test_gen4tbls)
  if(F99_SIM_LINKS)
    list(APPEND _sim_tests test_sim_players test_sim_team test_sim_skeleton)
  endif()
  foreach(t IN LISTS _sim_tests)
    f99_test(${t} ${t}.cpp)
    target_link_libraries(${t} PRIVATE f99_sim)
  endforeach()

  # Headless full matches through f99-simrun (tests/scripts/sim_match.cmake): determinism, full match, scripted
  # human input, training drills. Skips (output "skip:") without game data.
  if(F99_SIM_LINKS AND TARGET f99-simrun)
    foreach(mode determinism full_match scripted training)
      add_test(NAME test_sim_${mode}
               COMMAND ${CMAKE_COMMAND} -DSIMRUN=$<TARGET_FILE:f99-simrun> -DMODE=${mode}
                       -DOUT=${CMAKE_CURRENT_BINARY_DIR}/sim_${mode} -DGAME=${F99_GAME_DIR}
                       -P ${CMAKE_CURRENT_SOURCE_DIR}/scripts/sim_match.cmake)
      set_tests_properties(test_sim_${mode} PROPERTIES SKIP_REGULAR_EXPRESSION "skip:" TIMEOUT 1200)
    endforeach()
  endif()

  # Byte-for-byte differential test against the original executable under unicorn
  # (reverse/simulation/oracle/simoracle.py). Exit 77 (skip) without the exe, unicorn or pefile.
  if(F99_SIM_LINKS AND TARGET f99-sim-port)
    find_package(Python3 COMPONENTS Interpreter QUIET)
    set(F99_ORACLE_PYTHON "${Python3_EXECUTABLE}" CACHE FILEPATH "Python with unicorn + pefile for the sim oracle")
    if(F99_ORACLE_PYTHON)
      add_test(NAME test_sim_oracle
               COMMAND ${F99_ORACLE_PYTHON} ${PROJECT_SOURCE_DIR}/reverse/simulation/oracle/simoracle.py
                       --port $<TARGET_FILE:f99-sim-port>)
      set_tests_properties(test_sim_oracle PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1800)
      if(F99_GAME_DIR)
        set_tests_properties(test_sim_oracle PROPERTIES ENVIRONMENT "F99_GAME_DIR=${F99_GAME_DIR}")
      endif()
      # Training drills 0..3 (0x46D420 / 0x46D570 / seqs 10-11), 3000 ticks each, against the exe.
      foreach(d "0,4,4,0,1" "1,4,4,0,1" "2,5,5,1,1" "3,0,0,1,1")
        string(SUBSTRING "${d}" 0 1 n)
        add_test(NAME test_sim_oracle_drill${n}
                 COMMAND ${F99_ORACLE_PYTHON} ${PROJECT_SOURCE_DIR}/reverse/simulation/oracle/simoracle.py
                         --port $<TARGET_FILE:f99-sim-port> --only match)
        set_tests_properties(test_sim_oracle_drill${n} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 900
                             ENVIRONMENT "F99_ORACLE_DRILL=${d};F99_ORACLE_TICKS=3000;F99_GAME_DIR=${F99_GAME_DIR}")
      endforeach()
      # Human pads (random words from gen_pads.py) through 0x4664F8 / the controller records: one controller,
      # one per team, two on one team; and drill 1 with a human (seq 10 aiming path 0x473F3F).
      foreach(spec "1|gen:1:16000|" "2|gen:2:16000:0,0,0:1,1,0|" "3|gen:3:16000:0,0,0:1,0,1|"
                   "drill|gen:1:6000|1,4,4,0,1")
        string(REPLACE "|" ";" spec "${spec}")
        list(GET spec 0 n)
        list(GET spec 1 in)
        list(LENGTH spec len)
        set(env "F99_ORACLE_INPUT=${in};F99_ORACLE_TICKS=20000;F99_GAME_DIR=${F99_GAME_DIR}")
        if(len GREATER 2)
          list(GET spec 2 d)
          if(d)
            list(APPEND env "F99_ORACLE_DRILL=${d}")
          endif()
        endif()
        add_test(NAME test_sim_oracle_input${n}
                 COMMAND ${F99_ORACLE_PYTHON} ${PROJECT_SOURCE_DIR}/reverse/simulation/oracle/simoracle.py
                         --port $<TARGET_FILE:f99-sim-port> --only match)
        set_tests_properties(test_sim_oracle_input${n} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1200
                             ENVIRONMENT "${env}")
      endforeach()
    endif()
  endif()
endif()

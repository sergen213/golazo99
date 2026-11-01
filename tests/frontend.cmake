# Front end area: gameplay (competitions, transfers, options, saves) and scripted screen flows.
if(TARGET f99_gameplay AND TARGET f99_ui)
  foreach(t test_frontend_gameplay test_frontend_flow)
    f99_test(${t} ${t}.cpp)
    target_link_libraries(${t} PRIVATE f99_ui f99_gameplay)
  endforeach()
endif()

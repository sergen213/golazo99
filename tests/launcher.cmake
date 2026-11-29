# SPDX-License-Identifier: GPL-3.0-or-later
# launcher area: settings model (f99_config) and the launcher's headless self-test.
f99_test(test_config test_config.cpp)
target_link_libraries(test_config PRIVATE f99_config)
if(TARGET fifa99-launcher)
  find_package(PkgConfig REQUIRED)
  pkg_check_modules(F99_LAUNCHER_LIBARCHIVE REQUIRED IMPORTED_TARGET libarchive)
  f99_test(test_launcher_ui test_launcher_ui.cpp)
  target_link_libraries(test_launcher_ui PRIVATE f99_launcher_ui PkgConfig::F99_LAUNCHER_LIBARCHIVE)
  add_executable(f99_test_marker marker_exe.cpp) # the "new launcher" an update restarts into
  add_dependencies(test_launcher_ui f99_test_marker)
  target_compile_definitions(test_launcher_ui PRIVATE F99_TEST_MARKER_EXE="$<TARGET_FILE:f99_test_marker>")
  set_tests_properties(test_launcher_ui PROPERTIES TIMEOUT 600 ENVIRONMENT "QT_QPA_PLATFORM=offscreen;ASAN_OPTIONS=detect_leaks=0;F99_GAME_DIR=${F99_GAME_DIR}")
  # Isolated XDG dirs so the self-test never touches the developer's real settings.
  add_test(NAME test_launcher_selftest COMMAND fifa99-launcher --self-test)
  set_tests_properties(test_launcher_selftest PROPERTIES ENVIRONMENT
    "QT_QPA_PLATFORM=offscreen;ASAN_OPTIONS=detect_leaks=0;XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/selftest/config;XDG_DATA_HOME=${CMAKE_CURRENT_BINARY_DIR}/selftest/data;XDG_STATE_HOME=${CMAKE_CURRENT_BINARY_DIR}/selftest/state;F99_GAME_DIR=${F99_GAME_DIR}")
  if(F99_GAME_DIR)
    # Headless Validate of the original game files: exit 0 = playable.
    add_test(NAME test_launcher_validate COMMAND fifa99-launcher --validate ${F99_GAME_DIR})
    set_tests_properties(test_launcher_validate PROPERTIES ENVIRONMENT
      "XDG_CONFIG_HOME=${CMAKE_CURRENT_BINARY_DIR}/selftest/config;ASAN_OPTIONS=detect_leaks=0")
  endif()
endif()

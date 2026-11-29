# SPDX-License-Identifier: GPL-3.0-or-later
# f99_windows_app(<target> <description>): on Windows a GUI-subsystem executable (no console window; it attaches to
# the parent console itself, platform/process.hpp) with the icon, manifest and version resource. No-op elsewhere.
if(WIN32)
  enable_language(RC)
  # <windows.h> without min/max macros and the rarely used headers, for every source including it.
  add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
  if(MINGW) # std::print's console output (std::__open_terminal, __write_to_terminal) lives in libstdc++exp
    link_libraries(stdc++exp)
  endif()
endif()
function(f99_windows_app target description)
  if(NOT WIN32)
    return()
  endif()
  set(F99_WIN_DIR ${PROJECT_SOURCE_DIR}/packaging/windows)
  set(F99_WIN_NAME ${target})
  set(F99_WIN_DESCRIPTION "${description}")
  set(rc ${CMAKE_CURRENT_BINARY_DIR}/${target}.rc)
  configure_file(${F99_WIN_DIR}/app.rc.in ${rc} @ONLY)
  target_sources(${target} PRIVATE ${rc})
  set_target_properties(${target} PROPERTIES WIN32_EXECUTABLE ON)
endfunction()

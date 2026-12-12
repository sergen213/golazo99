# SPDX-License-Identifier: GPL-3.0-or-later
# visual area: native golden test. Renders the `golden` scenes of tools/visual-regress/manifest.json with
# fifa99 and compares decoded-pixel SHA-256 (or, on another driver, an 8x6 block-luma grid within 2.0) with
# tools/visual-regress/golden.json. Exit 77 (skip) without F99_GAME_DIR, Vulkan, or numpy/Pillow.
# The first python3 on PATH (the one that has numpy/Pillow), not CMake's "newest version" pick.
find_program(F99_PYTHON3 python3)
set(Python3_EXECUTABLE ${F99_PYTHON3})
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
  add_test(NAME visual_golden
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/visual-regress/visual_regress.py golden
            --fifa99 $<TARGET_FILE:fifa99> --out ${CMAKE_BINARY_DIR}/visual)
  set_tests_properties(visual_golden PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "F99_GAME_DIR=${F99_GAME_DIR}")
  option(F99_ENHANCED_GOLDEN "Compare 4K ray-query and Enhanced match reference frames" OFF)
  if(F99_ENHANCED_GOLDEN)
    add_test(NAME visual_enhanced COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tools/visual-regress/visual_regress.py
             enhanced --fifa99 $<TARGET_FILE:fifa99> --out ${CMAKE_BINARY_DIR}/visual)
    set_tests_properties(visual_enhanced PROPERTIES SKIP_RETURN_CODE 77 ENVIRONMENT "F99_GAME_DIR=${F99_GAME_DIR}")
  endif()
endif()

# SPDX-License-Identifier: GPL-3.0-or-later
# gamedata area: installation discovery, manifest validation, ISO extraction, layered VFS (f99_assets).
set(F99_ORIGINALS_DIR "" CACHE PATH "Workspace root with original/iso/extracted, original/rip/FIFA_99, generated/patch_official and the ISO zip (test_gamedata_original is skipped when empty)")
f99_test(test_gamedata test_gamedata.cpp)
f99_test(test_gamedata_iso test_gamedata_iso.cpp)
f99_test(test_gamedata_original test_gamedata_original.cpp)
foreach(t test_gamedata test_gamedata_iso test_gamedata_original)
  target_link_libraries(${t} PRIVATE f99_assets)
endforeach()
set_tests_properties(test_gamedata_original PROPERTIES TIMEOUT 900 ENVIRONMENT "F99_ORIGINALS_DIR=${F99_ORIGINALS_DIR}")

# SPDX-License-Identifier: GPL-3.0-or-later
# Distribution checks run on the packaging host, including for a Windows cross build.
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Linux")
  add_test(NAME test_packaging COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/test_packaging.sh
    "${CMAKE_BINARY_DIR}/packaging/menus-4k.zip")
endif()

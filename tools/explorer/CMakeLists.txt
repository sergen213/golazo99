# SPDX-License-Identifier: GPL-3.0-or-later
# f99-asset-explorer: list / preview (PNG, terminal) / version-compare original data (docs/TOOLS.md).
add_executable(f99-asset-explorer main.cpp)
target_link_libraries(f99-asset-explorer PRIVATE f99_formats f99_assets f99_core)
target_include_directories(f99-asset-explorer PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

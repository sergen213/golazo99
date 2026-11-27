# SPDX-License-Identifier: GPL-3.0-or-later
# textures area: PNG export (formats/src/png.cpp).
find_package(PNG REQUIRED)
target_link_libraries(f99_formats PUBLIC PNG::PNG)

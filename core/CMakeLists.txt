# SPDX-License-Identifier: GPL-3.0-or-later
add_library(f99_core STATIC src/bytes.cpp src/log.cpp src/file.cpp)
target_include_directories(f99_core PUBLIC include)

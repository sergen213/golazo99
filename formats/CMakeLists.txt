# SPDX-License-Identifier: GPL-3.0-or-later
# Parsers for original FIFA 99 file formats. Each parser lives in src/<name>.cpp with a
# header in include/f99/formats/<name>.hpp and a spec in docs/formats/<NAME>.md.
file(GLOB F99_FORMAT_SOURCES CONFIGURE_DEPENDS src/*.cpp)
add_library(f99_formats STATIC ${F99_FORMAT_SOURCES})
target_include_directories(f99_formats PUBLIC include)
target_link_libraries(f99_formats PUBLIC f99_core)
# Optional per-area link dependencies (e.g. libpng) are declared in formats/deps/*.cmake.
file(GLOB F99_FORMAT_DEPS CONFIGURE_DEPENDS deps/*.cmake)
foreach(d IN LISTS F99_FORMAT_DEPS)
  include(${d})
endforeach()

# SPDX-License-Identifier: GPL-3.0-or-later
# Frame profiler + allocation counter for `fifa99 --scene match --perf-report` (docs/PERFORMANCE.md).
add_library(f99_perf STATIC src/perf.cpp)
target_include_directories(f99_perf PUBLIC include)
if(WIN32)
  target_link_libraries(f99_perf PUBLIC psapi)
endif()

# SPDX-License-Identifier: GPL-3.0-or-later
f99_test(test_perf test_perf.cpp)
target_link_libraries(test_perf PRIVATE f99_perf)

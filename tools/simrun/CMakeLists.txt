# SPDX-License-Identifier: GPL-3.0-or-later
# Headless match runner (docs/SIMULATION_STATUS.md).
add_executable(f99-simrun main.cpp)
target_link_libraries(f99-simrun PRIVATE f99_sim)

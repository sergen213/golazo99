# SPDX-License-Identifier: GPL-3.0-or-later
# Port side of the exe-vs-port differential oracle (reverse/simulation/oracle/simoracle.py).
add_executable(f99-sim-port port.cpp)
target_link_libraries(f99-sim-port PRIVATE f99_sim)

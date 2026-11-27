# SPDX-License-Identifier: GPL-3.0-or-later
# Network play (docs/NETWORK_PROTOCOL.md): UDP lockstep with the original game layer's semantics.
add_library(f99_net STATIC src/protocol.cpp src/udp.cpp src/session.cpp)
target_include_directories(f99_net PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

# SPDX-License-Identifier: GPL-3.0-or-later
find_package(OpenSSL REQUIRED)
add_executable(f99-inventory main.cpp)
target_link_libraries(f99-inventory PRIVATE f99_formats f99_core OpenSSL::Crypto)
target_include_directories(f99-inventory PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)

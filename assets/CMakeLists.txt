# SPDX-License-Identifier: GPL-3.0-or-later
# Game data access: installation discovery, validation manifest, safe ISO extraction, layered VFS.
# Add with add_subdirectory(assets) after formats/ (tools/gamedata also includes it as a fallback).
find_package(OpenSSL REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(F99_LIBARCHIVE REQUIRED IMPORTED_TARGET libarchive)
add_library(f99_assets STATIC src/install.cpp src/manifest.cpp src/iso.cpp src/vfs.cpp)
target_include_directories(f99_assets PUBLIC include PRIVATE src)
target_link_libraries(f99_assets PUBLIC f99_formats f99_core PRIVATE f99_paths OpenSSL::Crypto PkgConfig::F99_LIBARCHIVE)

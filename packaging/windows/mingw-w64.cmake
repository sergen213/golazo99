# SPDX-License-Identifier: GPL-3.0-or-later
# Windows x86_64 cross build with MinGW-w64 GCC against the MSYS2 ucrt64 prefix from packaging/windows/sysroot.sh.
#   F99_W64_ROOT (env or -D; default <repo>/build-win-deps/ucrt64)
# Host tools come from the build machine: glslc, python3, Qt's moc/rcc/uic (QT_HOST_PATH, same Qt version).
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER x86_64-w64-mingw32-gcc)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++)
set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)
if(NOT F99_W64_ROOT)
  if(DEFINED ENV{F99_W64_ROOT})
    set(F99_W64_ROOT "$ENV{F99_W64_ROOT}")
  else()
    get_filename_component(F99_W64_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../build-win-deps/ucrt64" ABSOLUTE)
  endif()
endif()
set(ENV{F99_W64_ROOT} "${F99_W64_ROOT}") # try_compile re-reads this file without the cache
set(CMAKE_FIND_ROOT_PATH ${F99_W64_ROOT} /usr/x86_64-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
set(ENV{PKG_CONFIG_LIBDIR} ${F99_W64_ROOT}/lib/pkgconfig:${F99_W64_ROOT}/share/pkgconfig)
set(ENV{PKG_CONFIG_SYSROOT_DIR} ${F99_W64_ROOT}/..)
set(ENV{PKG_CONFIG_PATH} "")
set(QT_HOST_PATH /usr CACHE PATH "Host Qt 6 (moc, rcc, uic)")
# Tests run under Wine (ctest); WINEPATH finds the prefix's DLLs.
set(CMAKE_CROSSCOMPILING_EMULATOR wine CACHE STRING "")
# Our libstdc++/libgcc go into each executable; libwinpthread-1.dll is bundled (the MSYS2 DLLs need it too). A
# --whole-archive static winpthread would also link its VERSIONINFO resource over ours.
set(CMAKE_EXE_LINKER_FLAGS_INIT "-static-libgcc -static-libstdc++")

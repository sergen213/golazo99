# SPDX-License-Identifier: GPL-3.0-or-later
# Optional FFmpeg (libavcodec "eamad" decoder + libswscale) for EA MAD video frames.
# MAD container parsing and its SCHl audio are native and do not need it.
option(F99_WITH_FFMPEG "Decode EA MAD video frames through FFmpeg when available" ON)
if(F99_WITH_FFMPEG)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(F99_FFMPEG QUIET IMPORTED_TARGET libavcodec libavutil libswscale)
  endif()
  if(F99_FFMPEG_FOUND)
    target_link_libraries(f99_formats PUBLIC PkgConfig::F99_FFMPEG)
    target_compile_definitions(f99_formats PUBLIC F99_HAVE_FFMPEG=1)
  else()
    message(STATUS "FFmpeg not found: MAD video frame decoding disabled")
  endif()
endif()

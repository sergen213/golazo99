# SPDX-License-Identifier: GPL-3.0-or-later
# fifa99-launcher (Qt 6 Widgets): game files, settings, controls, saves, logs, diagnostics, updates, Play.
# golazo99-setup: per-user installer (launcher/src/install.hpp) that the launcher then updates.
# Skipped with a message when Qt 6 Widgets is not installed; the game itself does not need Qt.
find_package(Qt6 6.4 COMPONENTS Widgets Concurrent Network)
if(NOT Qt6_FOUND)
  message(STATUS "Qt 6 Widgets not found: fifa99-launcher is not built")
  return()
endif()
find_package(OpenAL CONFIG REQUIRED)
find_package(Vulkan REQUIRED) # headers only: the loader is dlopen()ed at run time

# Pages live in a library so tests/test_launcher_ui.cpp can drive them offscreen.
add_library(f99_launcher_ui STATIC src/common.cpp src/mainwindow.cpp src/pages.cpp src/controls.cpp src/updates.cpp
  src/install.cpp src/models.cpp)
target_include_directories(f99_launcher_ui PUBLIC src)
add_executable(fifa99-launcher src/main.cpp)
add_executable(golazo99-setup src/setup.cpp)
# The resource alias keeps the source name; expose it as :/icon.png.
set_source_files_properties(${PROJECT_SOURCE_DIR}/packaging/icons/hicolor/256x256/apps/io.github.fifa99native.Launcher.png
  PROPERTIES QT_RESOURCE_ALIAS icon.png)
foreach(t fifa99-launcher golazo99-setup)
  qt_add_resources(${t} icon PREFIX / BASE ${PROJECT_SOURCE_DIR}/packaging/icons/hicolor/256x256/apps
    FILES ${PROJECT_SOURCE_DIR}/packaging/icons/hicolor/256x256/apps/io.github.fifa99native.Launcher.png)
  target_link_libraries(${t} PRIVATE f99_launcher_ui)
endforeach()
target_compile_options(f99_launcher_ui PRIVATE -Wno-missing-field-initializers) # Vk*Info{sType} idiom
f99_windows_app(fifa99-launcher "Golazo99 launcher")
f99_windows_app(golazo99-setup "Golazo99 Setup")
if(WIN32)
  target_link_libraries(f99_launcher_ui PUBLIC ole32 uuid shell32)
endif()
target_compile_definitions(f99_launcher_ui PUBLIC F99_VERSION="${PROJECT_VERSION}" QT_NO_KEYWORDS)
find_package(PkgConfig REQUIRED)
pkg_check_modules(F99_SETUP_LIBARCHIVE REQUIRED IMPORTED_TARGET libarchive) # release archives (install.cpp)
target_link_libraries(f99_launcher_ui PRIVATE PkgConfig::F99_SETUP_LIBARCHIVE)
target_link_libraries(f99_launcher_ui PUBLIC f99_config f99_assets f99_platform f99_gameplay f99_presentation Qt6::Widgets Qt6::Concurrent
  Qt6::Network
  OpenAL::OpenAL Vulkan::Headers ${CMAKE_DL_LIBS})

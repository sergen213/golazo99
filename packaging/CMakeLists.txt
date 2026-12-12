# SPDX-License-Identifier: GPL-3.0-or-later
# Install layout (FHS): bin/, share/applications, share/icons/hicolor, share/metainfo,
# share/licenses/fifa99-native. Relative RPATH so a relocated tree (portable archive) finds lib/.
include(GNUInstallDirs)
foreach(t fifa99 fifa99-launcher golazo99-setup)
  if(TARGET ${t})
    set_target_properties(${t} PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
    install(TARGETS ${t} RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
  endif()
endforeach()
if(NOT WIN32) # freedesktop integration; Windows shortcuts come from golazo99-setup
  install(FILES linux/io.github.fifa99native.Launcher.desktop linux/io.github.fifa99native.Game.desktop
    DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
  install(FILES linux/io.github.fifa99native.Launcher.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
endif()
# Use the same verified layers in the build tree and every install. Never package the user's UI folder.
set(F99_MENU_ARCHIVE "" CACHE FILEPATH "Offline copy of golazo99-0.12.3-menus-4k.zip")
set(menu_zip "${CMAKE_CURRENT_BINARY_DIR}/menus-4k.zip")
set(menu_hash 436ae8ec8b5ea63e60dfbb929e16557744e81c70201401bee34e335b8de74820)
if(F99_MENU_ARCHIVE)
  file(COPY_FILE "${F99_MENU_ARCHIVE}" "${menu_zip}" ONLY_IF_DIFFERENT)
  file(SHA256 "${menu_zip}" actual)
  if(NOT actual STREQUAL menu_hash)
    message(FATAL_ERROR "Unexpected SHA-256 for ${F99_MENU_ARCHIVE}")
  endif()
else()
  file(DOWNLOAD "https://github.com/sergen213/golazo99/releases/download/v0.12.3/golazo99-0.12.3-menus-4k.zip"
    "${menu_zip}" EXPECTED_HASH SHA256=${menu_hash} TLS_VERIFY ON)
endif()
set(menu_root "${CMAKE_BINARY_DIR}/share/fifa99-native")
file(ARCHIVE_EXTRACT INPUT "${menu_zip}" DESTINATION "${menu_root}")

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  ${CMAKE_CURRENT_SOURCE_DIR}/assets.sha256 ${CMAKE_CURRENT_SOURCE_DIR}/menus.sha256)
file(STRINGS assets.sha256 release_assets)
file(STRINGS menus.sha256 menu_assets)
list(APPEND release_assets ${menu_assets})
foreach(entry IN LISTS release_assets)
  if(NOT entry MATCHES "^([a-f0-9]+)  (.+)$")
    message(FATAL_ERROR "Invalid release asset: ${entry}")
  endif()
  set(digest "${CMAKE_MATCH_1}")
  set(path "${CMAKE_MATCH_2}")
  set(asset "${PROJECT_SOURCE_DIR}/${path}")
  if(path MATCHES "^ui/(LEGALSCR|TITLE|MATCHSEL|SCENES|SPRITES|STADIUM|HUD)/[A-Z0-9-]+\\.png$")
    set(destination "fifa99-native/ui/${CMAKE_MATCH_1}")
    set(asset "${menu_root}/${path}")
  elseif(path MATCHES "^assets/lighting/[^/]+\\.ini$")
    set(destination fifa99-native/lighting)
  elseif(path MATCHES "^packaging/(icons/hicolor/[^/]+/apps)/[^/]+\\.(png|svg)$")
    if(WIN32)
      continue()
    endif()
    set(destination "${CMAKE_MATCH_1}")
  elseif(path STREQUAL "packaging/windows/golazo99.ico")
    if(NOT WIN32)
      continue()
    endif()
  else()
    message(FATAL_ERROR "Unexpected release asset: ${path}")
  endif()
  install(CODE "
    file(SHA256 \"${asset}\" actual)
    if(IS_SYMLINK \"${asset}\" OR NOT actual STREQUAL \"${digest}\")
      message(FATAL_ERROR \"Unreviewed release asset: ${path}\")
    endif()")
  if(NOT path STREQUAL "packaging/windows/golazo99.ico") # embedded by the Windows resource compiler
    install(FILES "${asset}" DESTINATION "${CMAKE_INSTALL_DATADIR}/${destination}")
  endif()
endforeach()
install(FILES ${PROJECT_SOURCE_DIR}/docs/LEGAL.md ${PROJECT_SOURCE_DIR}/docs/INSTALL.md
  ${PROJECT_SOURCE_DIR}/docs/MODELS.md ${PROJECT_SOURCE_DIR}/LICENSE assets.sha256 menus.sha256
  DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/fifa99-native)
install(FILES notices/GLM.txt DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/fifa99-native/GLM)
# AMD FidelityFX SDK (FSR 3.1.4 upscaling / frame generation), statically linked: MIT.
install(FILES ${PROJECT_SOURCE_DIR}/third_party/FidelityFX-SDK/LICENSE.txt
  DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/fifa99-native/FidelityFX-SDK)
# Jolt Physics 5.6.0 (gameplay ball contacts, scene physics), statically linked: MIT.
install(FILES ${PROJECT_SOURCE_DIR}/third_party/JoltPhysics/LICENSE
  DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/fifa99-native/JoltPhysics)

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
# Only reviewed project assets, never local models, custom rigs or extra artwork.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/assets.sha256)
file(STRINGS assets.sha256 release_assets)
foreach(entry IN LISTS release_assets)
  if(NOT entry MATCHES "^([a-f0-9]+)  (.+)$")
    message(FATAL_ERROR "Invalid release asset: ${entry}")
  endif()
  set(digest "${CMAKE_MATCH_1}")
  set(path "${CMAKE_MATCH_2}")
  if(path MATCHES "^assets/lighting/[^/]+\\.ini$")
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
  set(asset "${PROJECT_SOURCE_DIR}/${path}")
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
  ${PROJECT_SOURCE_DIR}/docs/MODELS.md ${PROJECT_SOURCE_DIR}/LICENSE assets.sha256
  DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/fifa99-native)
install(FILES notices/GLM.txt DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/fifa99-native/GLM)
# AMD FidelityFX SDK (FSR 3.1.4 upscaling / frame generation), statically linked: MIT.
install(FILES ${PROJECT_SOURCE_DIR}/third_party/FidelityFX-SDK/LICENSE.txt
  DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/fifa99-native/FidelityFX-SDK)
# Jolt Physics 5.6.0 (gameplay ball contacts, scene physics), statically linked: MIT.
install(FILES ${PROJECT_SOURCE_DIR}/third_party/JoltPhysics/LICENSE
  DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/fifa99-native/JoltPhysics)

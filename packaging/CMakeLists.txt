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
  install(DIRECTORY icons/hicolor DESTINATION ${CMAKE_INSTALL_DATADIR}/icons)
endif()
# Default lighting rigs (docs/LIGHTING.md), found next to bin/ as ../share/fifa99-native/lighting.
install(DIRECTORY ${PROJECT_SOURCE_DIR}/assets/lighting/ DESTINATION ${CMAKE_INSTALL_DATADIR}/fifa99-native/lighting FILES_MATCHING PATTERN "*.ini")
# Model packs (docs/MODELS.md), e.g. the FIFA 2001 referee built locally by tools/models/fifa2001-referee.py; never committed.
if(EXISTS ${PROJECT_SOURCE_DIR}/assets/models)
  install(DIRECTORY ${PROJECT_SOURCE_DIR}/assets/models/ DESTINATION ${CMAKE_INSTALL_DATADIR}/fifa99-native/models)
endif()
install(FILES ${PROJECT_SOURCE_DIR}/docs/LEGAL.md ${PROJECT_SOURCE_DIR}/docs/INSTALL.md
  DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/fifa99-native)
if(EXISTS ${PROJECT_SOURCE_DIR}/LICENSE)
  install(FILES ${PROJECT_SOURCE_DIR}/LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/fifa99-native)
endif()
# AMD FidelityFX SDK (FSR 3.1.4 upscaling / frame generation), statically linked: MIT.
install(FILES ${PROJECT_SOURCE_DIR}/third_party/FidelityFX-SDK/LICENSE.txt
  DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/fifa99-native/FidelityFX-SDK)
# Jolt Physics 5.6.0 (gameplay ball contacts, scene physics), statically linked: MIT.
install(FILES ${PROJECT_SOURCE_DIR}/third_party/JoltPhysics/LICENSE
  DESTINATION ${CMAKE_INSTALL_DATADIR}/licenses/fifa99-native/JoltPhysics)

; SPDX-License-Identifier: GPL-3.0-or-later
; golazo99-<version>-windows-x64-setup.exe: a self-extracting wrapper around the Qt golazo99-setup wizard
; (launcher/src/setup.cpp), which does the actual per-user install, Start menu entry and uninstall registration.
; It unpacks the program files to a temporary folder, runs golazo99-setup.exe from there (passing its own command line
; on, e.g. --install SOURCE for unattended installs) and deletes the folder once the wizard has closed.
;   makensis -DVERSION=x.y.z -DSTAGE=<dir holding usr\> -DOUTFILE=<setup.exe> golazo99-setup.nsi
Unicode true
SetCompressor /SOLID lzma
RequestExecutionLevel user
ManifestDPIAware true
Name "Golazo99 ${VERSION}"
Caption "Golazo99 ${VERSION} Setup"
OutFile "${OUTFILE}"
Icon "golazo99.ico"
BrandingText "Golazo99 ${VERSION}"
AutoCloseWindow true
ShowInstDetails nevershow
Page instfiles

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "Golazo99"
VIAddVersionKey "FileDescription" "Golazo99 Setup"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "GPL-3.0-or-later"
VIAddVersionKey "CompanyName" "Golazo99 contributors"

!include "FileFunc.nsh"

Section
  DetailPrint "Unpacking Golazo99 ${VERSION}..."
  InitPluginsDir
  SetOutPath "$PLUGINSDIR\payload"
  File /r "${STAGE}\usr"
  SetOutPath "$TEMP"
  ${GetParameters} $R0
  HideWindow
  ExecWait '"$PLUGINSDIR\payload\usr\bin\golazo99-setup.exe" $R0' $0
  SetErrorLevel $0
SectionEnd

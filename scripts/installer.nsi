!include "MUI2.nsh"

Name "AutoPhase"
!define PRODUCT_VERSION "0.1.0"
!ifdef OUTFILE
  OutFile "${OUTFILE}"
!else
  OutFile "AutoPhase-windows-setup.exe"
!endif
InstallDir "$COMMONFILES64\VST3"
RequestExecutionLevel admin

!define MUI_ABORTWARNING
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Section "AutoPhase VST3" SecMain
  SetOutPath "$COMMONFILES64\VST3"
  File /r "AutoPhase.vst3"
  WriteUninstaller "$INSTDIR\AutoPhase-uninstall.exe"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\AutoPhase" "DisplayName" "AutoPhase VST3 Plugin"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\AutoPhase" "UninstallString" '"$INSTDIR\AutoPhase-uninstall.exe"'
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\AutoPhase" "Publisher" "99Hertz"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\AutoPhase" "DisplayVersion" "${PRODUCT_VERSION}"
SectionEnd

Section "Uninstall"
  RMDir /r "$COMMONFILES64\VST3\AutoPhase.vst3"
  Delete "$INSTDIR\AutoPhase-uninstall.exe"
  DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\AutoPhase"
SectionEnd

; dk PLUG-IN-RACK for Windows installer (NSIS 3, Unicode). Built by windows/release.sh.
Unicode true
!include "MUI2.nsh"
!include "x64.nsh"

!ifndef VERSION
  !error "Pass -DVERSION=x.y.z (windows/release.sh does this from ../VERSION)"
!endif
!ifndef BUILD
  !define BUILD 0
!endif
!define APP "dk PLUG-IN-RACK"
!define INSTALL_ID "PluginRack"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${INSTALL_ID}"

Name "${APP}"
OutFile "..\build\release\dk-plug-in-rack-${VERSION}-windows-setup.exe"
InstallDir "$PROGRAMFILES64\${INSTALL_ID}"
InstallDirRegKey HKLM "Software\${INSTALL_ID}" "InstallDir"
RequestExecutionLevel admin
SetCompressor /SOLID lzma
BrandingText "${APP} ${VERSION}"
VIProductVersion "${VERSION}.${BUILD}"
VIAddVersionKey /LANG=1033 "ProductName" "${APP}"
VIAddVersionKey /LANG=1033 "CompanyName" "Producer dk"
VIAddVersionKey /LANG=1033 "FileDescription" "${APP} Setup"
VIAddVersionKey /LANG=1033 "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=1033 "ProductVersion" "${VERSION}"
VIAddVersionKey /LANG=1033 "LegalCopyright" "(c) Producer dk"

!define MUI_ICON "..\res\app.ico"
!define MUI_UNICON "..\res\app.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TEXT "${APP} runs everything Windows plays through a chain of VST3 plug-ins and sends it to the output you choose. Made by Producer dk$\r$\n$\r$\n[Changes to your system]$\r$\n· When you pick an output device in the app, ${APP} (APO) is registered in that device's Windows audio effects settings, after you confirm. It applies to everything played on that device.$\r$\n· Installing an update briefly stops and restarts the Windows audio service.$\r$\n· Uninstalling restores the device's original audio effects settings.$\r$\n$\r$\nClick Next to continue."
!define MUI_FINISHPAGE_RUN "$INSTDIR\PluginRack.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Run ${APP}"
!define MUI_FINISHPAGE_SHOWREADME
!define MUI_FINISHPAGE_SHOWREADME_TEXT "Open Producer dk on YouTube"
!define MUI_FINISHPAGE_SHOWREADME_FUNCTION OpenProducerYouTube
!define MUI_FINISHPAGE_SHOWREADME_NOTCHECKED
!define MUI_FINISHPAGE_LINK "Get VB-CABLE (virtual audio device, free)"
!define MUI_FINISHPAGE_LINK_LOCATION "https://vb-audio.com/Cable/"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Function OpenProducerYouTube
  ExecShell "open" "https://www.youtube.com/@Producerdk"
FunctionEnd

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "${APP} needs 64-bit Windows 10 or 11." /SD IDOK
    Abort
  ${EndIf}
!ifndef HAVE_ARM64
  ; the Windows audio engine on ARM cannot load the x64 APO: the output device would go silent
  ${If} ${IsNativeARM64}
    MessageBox MB_ICONSTOP "This installer has no ARM64 build of ${APP}. Download the ARM64 version (windows-arm64.zip)." /SD IDOK
    Abort
  ${EndIf}
!endif
  SetRegView 64
FunctionEnd

Function un.onInit
  SetRegView 64
FunctionEnd

!macro CloseRunning
  ; Ask a running PluginRack to quit (it restores the Windows default output on the way out).
  FindWindow $0 "PluginRackMain" ""
  StrCmp $0 0 +3
    SendMessage $0 ${WM_CLOSE} 0 0
    Sleep 1500
!macroend

Section "${APP}" SecMain
  SectionIn RO
  !insertmacro CloseRunning
  SetOutPath "$INSTDIR"
  ; An update replaces PluginRackAPO.dll, which the Windows audio engine keeps loaded: stop the audio
  ; service for the copy (sound pauses for a moment).
  StrCpy $1 0
  IfFileExists "$INSTDIR\PluginRackAPO.dll" 0 +3
    nsExec::Exec 'net stop audiosrv /y'
    StrCpy $1 1
  ; Windows on ARM gets the native ARM64 build: its audio engine (audiodg.exe) can only load an ARM64 APO.
!ifdef HAVE_ARM64
  ${If} ${IsNativeARM64}
    File "..\build\stage-arm64\PluginRack.exe"
    File "..\build\stage-arm64\vst3scan.exe"
    File "..\build\stage-arm64\PluginRackAPO.dll"
    File "..\build\stage-arm64\PluginRackAPOSetup.exe"
  ${Else}
!endif
    File "..\build\stage\PluginRack.exe"
    File "..\build\stage\vst3scan.exe"
    File "..\build\stage\PluginRackAPO.dll"
    File "..\build\stage\PluginRackAPOSetup.exe"
!ifdef HAVE_ARM64
  ${EndIf}
!endif
  File "..\build\stage\README.txt"
  StrCmp $1 1 0 +2
    nsExec::Exec 'net start audiosrv'
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  Delete "$SMPROGRAMS\${INSTALL_ID}.lnk"
  Delete "$DESKTOP\${INSTALL_ID}.lnk"
  CreateShortcut "$SMPROGRAMS\${APP}.lnk" "$INSTDIR\PluginRack.exe"
  CreateShortcut "$DESKTOP\${APP}.lnk" "$INSTDIR\PluginRack.exe"
  WriteRegStr HKLM "Software\${INSTALL_ID}" "InstallDir" "$INSTDIR"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayName" "${APP}"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINST_KEY}" "Publisher" "Producer dk"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayIcon" "$INSTDIR\PluginRack.exe"
  WriteRegStr HKLM "${UNINST_KEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "${UNINST_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoModify" 1
  WriteRegDWORD HKLM "${UNINST_KEY}" "NoRepair" 1
SectionEnd

Section "Uninstall"
  !insertmacro CloseRunning
  ; give the output device its original effects back and unregister the APO
  IfFileExists "$INSTDIR\PluginRackAPOSetup.exe" 0 +2
    ExecWait '"$INSTDIR\PluginRackAPOSetup.exe" --uninstall --quiet'
  Delete /REBOOTOK "$INSTDIR\PluginRackAPO.dll"
  Delete "$INSTDIR\PluginRackAPOSetup.exe"
  Delete "$INSTDIR\PluginRackAPOSetup.log"
  Delete "$INSTDIR\PluginRack.exe"
  Delete "$INSTDIR\vst3scan.exe"
  Delete "$INSTDIR\README.txt"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
  Delete "$SMPROGRAMS\${APP}.lnk"
  Delete "$DESKTOP\${APP}.lnk"
  DeleteRegKey HKLM "${UNINST_KEY}"
  DeleteRegKey HKLM "Software\${INSTALL_ID}"
  ; Settings and the saved chain in %APPDATA%\PluginRack are kept for a later reinstall.
SectionEnd

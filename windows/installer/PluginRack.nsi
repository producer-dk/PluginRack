; PluginRack for Windows installer (NSIS 3, Unicode). Built by win/release.sh.
Unicode true
!include "MUI2.nsh"
!include "x64.nsh"

!ifndef VERSION
  !error "Pass -DVERSION=x.y.z (windows/release.sh does this from ../VERSION)"
!endif
!ifndef BUILD
  !define BUILD 0
!endif
!define APP "PluginRack"
!define UNINST_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\${APP}"

Name "${APP}"
OutFile "..\build\release\PluginRack-${VERSION}-windows-setup.exe"
InstallDir "$PROGRAMFILES64\${APP}"
InstallDirRegKey HKLM "Software\${APP}" "InstallDir"
RequestExecutionLevel admin
SetCompressor /SOLID lzma
BrandingText "${APP} ${VERSION}"
VIProductVersion "${VERSION}.${BUILD}"
VIAddVersionKey /LANG=1042 "ProductName" "${APP}"
VIAddVersionKey /LANG=1042 "CompanyName" "dk"
VIAddVersionKey /LANG=1042 "FileDescription" "${APP} 설치 프로그램"
VIAddVersionKey /LANG=1042 "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=1042 "LegalCopyright" "(c) dk"

!define MUI_ICON "..\res\app.ico"
!define MUI_UNICON "..\res\app.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TEXT "PluginRack은 Windows에서 재생되는 모든 소리를 VST3 플러그인 체인으로 처리해 원하는 출력 장치로 내보내요.$\r$\n$\r$\n시스템 소리를 받으려면 VB-CABLE 같은 가상 오디오 장치가 필요해요. 없다면 설치 후 vb-audio.com/Cable 에서 무료로 받을 수 있어요.$\r$\n$\r$\n[다음]을 눌러 계속하세요."
!define MUI_FINISHPAGE_RUN "$INSTDIR\PluginRack.exe"
!define MUI_FINISHPAGE_RUN_TEXT "PluginRack 실행"
!define MUI_FINISHPAGE_LINK "VB-CABLE 받기 (가상 오디오 장치, 무료)"
!define MUI_FINISHPAGE_LINK_LOCATION "https://vb-audio.com/Cable/"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Korean"

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "PluginRack은 64비트 Windows 10/11에서만 실행돼요."
    Abort
  ${EndIf}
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

Section "PluginRack" SecMain
  SectionIn RO
  !insertmacro CloseRunning
  SetOutPath "$INSTDIR"
  ; An update replaces PluginRackAPO.dll, which the Windows audio engine keeps loaded: stop the audio
  ; service for the copy (sound pauses for a moment).
  StrCpy $1 0
  IfFileExists "$INSTDIR\PluginRackAPO.dll" 0 +3
    nsExec::Exec 'net stop audiosrv /y'
    StrCpy $1 1
  File "..\build\stage\PluginRack.exe"
  File "..\build\stage\vst3scan.exe"
  File "..\build\stage\PluginRackAPO.dll"
  File "..\build\stage\PluginRackAPOSetup.exe"
  File "..\build\stage\README.txt"
  StrCmp $1 1 0 +2
    nsExec::Exec 'net start audiosrv'
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateShortcut "$SMPROGRAMS\${APP}.lnk" "$INSTDIR\PluginRack.exe"
  CreateShortcut "$DESKTOP\${APP}.lnk" "$INSTDIR\PluginRack.exe"
  WriteRegStr HKLM "Software\${APP}" "InstallDir" "$INSTDIR"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayName" "${APP}"
  WriteRegStr HKLM "${UNINST_KEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKLM "${UNINST_KEY}" "Publisher" "dk"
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
  DeleteRegKey HKLM "Software\${APP}"
  ; Settings and the saved chain in %APPDATA%\PluginRack are kept for a later reinstall.
SectionEnd

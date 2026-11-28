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
VIAddVersionKey /LANG=1042 "ProductName" "${APP}"
VIAddVersionKey /LANG=1042 "CompanyName" "Producer dk"
VIAddVersionKey /LANG=1042 "FileDescription" "${APP} 설치 프로그램"
VIAddVersionKey /LANG=1042 "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=1042 "ProductVersion" "${VERSION}"
VIAddVersionKey /LANG=1042 "LegalCopyright" "(c) Producer dk"

!define MUI_ICON "..\res\app.ico"
!define MUI_UNICON "..\res\app.ico"
!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TEXT "${APP}은 Windows에서 재생되는 모든 소리를 VST3 플러그인 체인으로 처리해 원하는 출력 장치로 내보내요. 제작 · Producer dk$\r$\n$\r$\n[시스템 변경 안내]$\r$\n· 앱에서 출력 장치를 고르면, 확인을 받은 뒤 그 장치의 Windows 오디오 효과 설정에 ${APP}(APO)을 등록해요. 그 장치로 나가는 모든 소리에 적용돼요.$\r$\n· 업데이트를 설치할 때는 Windows 오디오 서비스가 잠깐 멈췄다가 다시 시작돼요.$\r$\n· 제거하면 장치의 오디오 효과 설정을 원래대로 되돌려요.$\r$\n$\r$\n[다음]을 눌러 계속하세요."
!define MUI_FINISHPAGE_RUN "$INSTDIR\PluginRack.exe"
!define MUI_FINISHPAGE_RUN_TEXT "${APP} 실행"
!define MUI_FINISHPAGE_SHOWREADME
!define MUI_FINISHPAGE_SHOWREADME_TEXT "Producer dk YouTube 열기"
!define MUI_FINISHPAGE_SHOWREADME_FUNCTION OpenProducerYouTube
!define MUI_FINISHPAGE_SHOWREADME_NOTCHECKED
!define MUI_FINISHPAGE_LINK "VB-CABLE 받기 (가상 오디오 장치, 무료)"
!define MUI_FINISHPAGE_LINK_LOCATION "https://vb-audio.com/Cable/"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Korean"

Function OpenProducerYouTube
  ExecShell "open" "https://www.youtube.com/@Producerdk"
FunctionEnd

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "${APP}은 64비트 Windows 10/11에서만 실행돼요."
    Abort
  ${EndIf}
!ifndef HAVE_ARM64
  ; the Windows audio engine on ARM cannot load the x64 APO: the output device would go silent
  ${If} ${IsNativeARM64}
    MessageBox MB_ICONSTOP "이 설치 프로그램에는 ARM64용 ${APP}이 들어 있지 않아요. ARM64용(windows-arm64.zip)을 받아 주세요."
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

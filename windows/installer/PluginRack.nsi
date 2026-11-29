; dk PLUG-IN-RACK for Windows installer (NSIS 3, Unicode). Built by windows/release.sh.
Unicode true
!include "MUI2.nsh"
!include "x64.nsh"
!include "FileFunc.nsh"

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
!define MUI_WELCOMEPAGE_TEXT "$(TxtWelcome)"
!define MUI_FINISHPAGE_RUN "$INSTDIR\PluginRack.exe"
!define MUI_FINISHPAGE_RUN_TEXT "$(TxtRun)"
; The installer runs elevated; start the app through Explorer so it (and the plug-ins it loads) runs as the
; signed-in user, not as administrator.
!define MUI_FINISHPAGE_RUN_FUNCTION RunAppAsUser
!define MUI_FINISHPAGE_SHOWREADME
!define MUI_FINISHPAGE_SHOWREADME_TEXT "$(TxtYouTube)"
!define MUI_FINISHPAGE_SHOWREADME_FUNCTION OpenProducerYouTube
!define MUI_FINISHPAGE_SHOWREADME_NOTCHECKED
!define MUI_FINISHPAGE_LINK "$(TxtCable)"
!define MUI_FINISHPAGE_LINK_LOCATION "https://vb-audio.com/Cable/"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"
!insertmacro MUI_LANGUAGE "Korean"  ; picked automatically on Korean Windows

LangString TxtWelcome ${LANG_ENGLISH} "${APP} runs everything Windows plays through a chain of VST3 plug-ins and sends it to the output you choose. Made by Producer dk$\r$\n$\r$\n[Changes to your system]$\r$\n· When you pick an output device in the app, ${APP} (APO) is registered in that device's Windows audio effects settings, after you confirm. It applies to everything played on that device.$\r$\n· Installing an update briefly stops and restarts the Windows audio service.$\r$\n· Uninstalling restores the device's original audio effects settings.$\r$\n$\r$\nClick Next to continue."
LangString TxtWelcome ${LANG_KOREAN} "${APP}은(는) Windows에서 재생되는 모든 소리를 VST3 플러그인 체인에 통과시켜 원하는 출력 장치로 보내요. 만든 사람: Producer dk$\r$\n$\r$\n[시스템 변경 사항]$\r$\n· 앱에서 출력 장치를 고르고 확인하면, 그 장치의 Windows 오디오 효과 설정에 ${APP}(APO)이 등록돼요. 그 장치로 재생되는 모든 소리에 적용돼요.$\r$\n· 업데이트를 설치할 때 Windows 오디오 서비스가 잠깐 멈췄다가 다시 시작돼요.$\r$\n· 제거하면 장치의 원래 오디오 효과 설정으로 돌아가요.$\r$\n$\r$\n계속하려면 [다음]을 누르세요."
LangString TxtRun ${LANG_ENGLISH} "Run ${APP}"
LangString TxtRun ${LANG_KOREAN} "${APP} 실행"
LangString TxtYouTube ${LANG_ENGLISH} "Open Producer dk on YouTube"
LangString TxtYouTube ${LANG_KOREAN} "Producer dk YouTube 열기"
LangString TxtCable ${LANG_ENGLISH} "Get VB-CABLE (virtual audio device, free)"
LangString TxtCable ${LANG_KOREAN} "VB-CABLE 받기 (가상 오디오 장치, 무료)"
LangString TxtNeed64 ${LANG_ENGLISH} "${APP} needs 64-bit Windows 10 or 11."
LangString TxtNeed64 ${LANG_KOREAN} "${APP}은(는) 64비트 Windows 10 또는 11이 필요해요."
LangString TxtNoArm ${LANG_ENGLISH} "This installer has no ARM64 build of ${APP}. Download the ARM64 version (windows-arm64.zip)."
LangString TxtNoArm ${LANG_KOREAN} "이 설치 프로그램에는 ARM64용 ${APP}이 없어요. ARM64 버전(windows-arm64.zip)을 받아 주세요."

Function RunAppAsUser
  Exec '"$WINDIR\explorer.exe" "$INSTDIR\PluginRack.exe"'
FunctionEnd

Function OpenProducerYouTube
  ExecShell "open" "https://www.youtube.com/@Producerdk"
FunctionEnd

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "$(TxtNeed64)" /SD IDOK
    Abort
  ${EndIf}
!ifndef HAVE_ARM64
  ; the Windows audio engine on ARM cannot load the x64 APO: the output device would go silent
  ${If} ${IsNativeARM64}
    MessageBox MB_ICONSTOP "$(TxtNoArm)" /SD IDOK
    Abort
  ${EndIf}
!endif
  SetRegView 64
FunctionEnd

Function un.onInit
  SetRegView 64
FunctionEnd

!macro CloseRunning
  ; Ask a running PluginRack to quit (it restores the Windows default output on the way out), then wait up to
  ; 10 s for its window to go and give the process a moment to unload before files are replaced.
  FindWindow $0 "PluginRackMain" ""
  StrCmp $0 0 +3
    SendMessage $0 ${WM_CLOSE} 0 0
    Sleep 500
  StrCpy $2 0
  ${Do}
    FindWindow $0 "PluginRackMain" ""
    ${If} $0 == 0
    ${OrIf} $2 >= 20
      ${ExitDo}
    ${EndIf}
    Sleep 500
    IntOp $2 $2 + 1
  ${Loop}
  Sleep 1000
!macroend

; In-app updates run "setup.exe /S /RELAUNCH": start the app again afterwards, through Explorer so it runs as
; the signed-in user and not elevated like the installer.
Function .onInstSuccess
  ${If} ${Silent}
    ${GetParameters} $0
    ClearErrors
    ${GetOptions} $0 "/RELAUNCH" $1
    ${IfNot} ${Errors}
      Exec '"$WINDIR\explorer.exe" "$INSTDIR\PluginRack.exe"'
    ${EndIf}
  ${EndIf}
FunctionEnd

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

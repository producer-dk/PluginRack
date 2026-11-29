dk PLUG-IN-RACK for Windows
Produced by Producer dk
YouTube · https://www.youtube.com/@Producerdk
Download · https://producer-dk.github.io/PluginRack/
======================

English (한국어 안내는 아래에 있어요)
======================

Runs every sound Windows plays through a chain of VST3 plug-ins and sends it to an output device
(speakers, headphones, ...). There are two ways to do it; pick one under MODE at the top of the app.

1. Apply to output (APO, recommended)
-------------------------------------
Nothing else to install. It processes the sound of the chosen output device inside the Windows audio engine.
- Pick a device under APPLY TO. After the administrator prompt it's applied to that device (one device at a time).
  Windows audio cuts out briefly while it's applied. Picking another device restores the previous one.
- Processing continues with the last chain even after you close dk PLUG-IN-RACK. To stop it, turn on BYPASS
  or remove the plug-ins.
- Plug-ins run under the Windows audio service account, so only plug-ins installed in
  C:\Program Files\Common Files\VST3 can be used, and some commercial plug-ins that keep their license in your
  user folder may not find it.
- Uninstalling dk PLUG-IN-RACK restores the device settings.

2. Via virtual cable (VB-CABLE)
-------------------------------
For devices where the APO doesn't work. Needs VB-CABLE (free): https://vb-audio.com/Cable/
- The app uses the virtual device as SOURCE and switches the Windows default output to it.
  The sound goes to the device chosen under OUTPUT. If it doesn't switch by itself, follow the on-screen steps.
- Closing dk PLUG-IN-RACK switches the Windows default output back.

How to use
----------
- Add a plug-in: [+ Add Plug-in] (finds VST3 plug-ins in C:\Program Files\Common Files\VST3)
- Plug-in window: double-click it in the list, or [EDIT]
- Reorder: drag, the up/down arrows, or Alt+Up/Down
- Turn one off: [IN]
- Bypass everything: BYPASS button or Space

Settings and plug-in states are saved in %APPDATA%\PluginRack (APO states in C:\ProgramData\PluginRack).
Requirements: 64-bit Windows 10/11, VST3 plug-ins (64-bit)
Windows on ARM (Snapdragon and other ARM PCs): the installer installs the ARM64 version by itself. For the
  portable version use windows-arm64.zip. The x64 build (windows.zip) can't use the APO on ARM PCs, and plug-ins
  must support ARM64 to load.


한국어
======================

Windows에서 재생되는 모든 소리를 VST3 플러그인 체인으로 처리해서 출력 장치(스피커, 헤드폰 등)로 내보내요.
처리 방식은 두 가지예요. 앱 위쪽 MODE에서 고를 수 있어요.

1. 출력 장치에 바로 적용 (Apply to output, APO, 권장)
-------------------------------------
추가 설치가 필요 없어요. Windows 오디오 엔진 안에서 고른 출력 장치의 소리를 바로 처리해요.
- APPLY TO에서 장치를 고르면 관리자 권한 확인 후 그 장치에 적용돼요(한 번에 한 장치).
  적용하는 동안 Windows 소리가 잠깐 끊겨요. 다른 장치를 고르면 이전 장치는 원래 설정으로 돌아가요.
- dk PLUG-IN-RACK을 꺼도 마지막 체인으로 계속 처리해요. 처리를 멈추려면 BYPASS를 켜거나 플러그인을 빼세요.
- 플러그인은 Windows 오디오 서비스 계정으로 실행돼요. 그래서 C:\Program Files\Common Files\VST3 에
  설치된 플러그인만 쓸 수 있고, 사용자 폴더에 라이선스를 저장하는 일부 상용 플러그인은 인증을 찾지 못할 수 있어요.
- dk PLUG-IN-RACK을 제거하면 장치 설정이 원래대로 돌아가요.

2. 가상 오디오 장치 경유 (Via virtual cable, VB-CABLE)
------------------------------------
APO가 동작하지 않는 장치용이에요. VB-CABLE(무료)이 필요해요: https://vb-audio.com/Cable/
- 실행하면 가상 장치를 SOURCE로 쓰고 Windows 기본 출력을 그 장치로 바꿔요.
  소리는 OUTPUT에서 고른 곳으로 나가요. 자동 전환이 안 되면 화면 안내대로 직접 고르세요.
- dk PLUG-IN-RACK을 끄면 Windows 기본 출력이 원래 장치로 돌아가요.

사용법
------
- 플러그인 추가: [+ Add Plug-in] (C:\Program Files\Common Files\VST3 의 VST3 플러그인을 찾아요)
- 플러그인 창: 목록에서 더블클릭 또는 [EDIT]
- 순서 바꾸기: 드래그, 위/아래 화살표, 또는 Alt+↑/↓
- 하나만 끄기: [IN]
- 전체 바이패스: BYPASS 버튼 또는 Space

설정과 플러그인 상태는 %APPDATA%\PluginRack 에 저장돼요(APO용 상태는 C:\ProgramData\PluginRack).
요구 사항: 64비트 Windows 10/11, VST3 플러그인(64비트)
Windows on ARM(Snapdragon 등 ARM PC): 설치 프로그램이 ARM64용을 알아서 설치해요. 포터블은 windows-arm64.zip을 쓰세요.
  x64용(windows.zip)은 ARM PC에서 APO를 쓸 수 없어요. 플러그인도 ARM64를 지원해야 불러올 수 있어요.

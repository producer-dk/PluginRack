dk PLUG-IN-RACK for Windows
제작 · Producer dk
YouTube · https://www.youtube.com/@Producerdk
======================

Windows에서 재생되는 모든 소리를 VST3 플러그인 체인으로 처리해서 출력 장치(스피커, 헤드폰 등)로 내보내요.
처리 방식은 두 가지예요. 앱 위쪽 "처리 방식"에서 고를 수 있어요.

1. 출력 장치에 바로 적용 (APO, 권장)
-------------------------------------
추가 설치가 필요 없어요. Windows 오디오 엔진 안에서 고른 출력 장치의 소리를 바로 처리해요.
- "적용 장치"에서 장치를 고르면 관리자 권한 확인 후 그 장치에 적용돼요(한 번에 한 장치).
  적용하는 동안 Windows 소리가 잠깐 끊겨요. 다른 장치를 고르면 이전 장치는 원래 설정으로 돌아가요.
- dk PLUG-IN-RACK을 꺼도 마지막 체인으로 계속 처리해요. 처리를 멈추려면 BYPASS를 켜거나 플러그인을 빼세요.
- 플러그인은 Windows 오디오 서비스 계정으로 실행돼요. 그래서 C:\Program Files\Common Files\VST3 에
  설치된 플러그인만 쓸 수 있고, 사용자 폴더에 라이선스를 저장하는 일부 상용 플러그인은 인증을 찾지 못할 수 있어요.
- dk PLUG-IN-RACK을 제거하면 장치 설정이 원래대로 돌아가요.

2. 가상 오디오 장치 경유 (VB-CABLE)
------------------------------------
APO가 동작하지 않는 장치용이에요. VB-CABLE(무료)이 필요해요: https://vb-audio.com/Cable/
- 실행하면 가상 장치를 "시스템 소리 장치"로 쓰고 Windows 기본 출력을 그 장치로 바꿔요.
  소리는 "출력 장치"에서 고른 곳으로 나가요. 자동 전환이 안 되면 화면 안내대로 직접 고르세요.
- dk PLUG-IN-RACK을 끄면 Windows 기본 출력이 원래 장치로 돌아가요.

사용법
------
- 플러그인 추가: [+ 플러그인 추가] (C:\Program Files\Common Files\VST3 의 VST3 플러그인을 찾아요)
- 플러그인 창: 목록에서 더블클릭 또는 [편집]
- 순서 바꾸기: 드래그, 또는 [위로]/[아래로], Alt+↑/↓
- 하나만 끄기: 오른쪽 스위치
- 전체 바이패스: BYPASS 버튼 또는 Space

설정과 플러그인 상태는 %APPDATA%\PluginRack 에 저장돼요(APO용 상태는 C:\ProgramData\PluginRack).
요구 사항: 64비트 Windows 10/11, VST3 플러그인(64비트)
Windows on ARM(Snapdragon 등 ARM PC): 설치 프로그램이 ARM64용을 알아서 설치해요. 포터블은 windows-arm64.zip을 쓰세요.
  x64용(windows.zip)은 ARM PC에서 APO를 쓸 수 없어요. 플러그인도 ARM64를 지원해야 불러올 수 있어요.

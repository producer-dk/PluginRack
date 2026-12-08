# 변경 기록

이 프로젝트의 주요 변경 사항을 버전별로 적어요. 버전 규칙은 [Semantic Versioning](https://semver.org/lang/ko/)을 따라요.
새 버전은 `./scripts/bump-version.sh <x.y.z|major|minor|patch>`로 시작해요.

## [Unreleased]

## [1.1.9] - 2026-12-08

### 수정
- macOS: 입력 단자도 있는 오디오 인터페이스(예: Black Lion Revolution 2x2)를 OUTPUT으로 고르면 소리가 안 나고 미터도 움직이지
  않던 문제. 시스템 소리 대신 인터페이스 자체의 입력을 읽고 있었어요. 출력만 있는 장치(내장 스피커, DAC 등)는 원래 정상이었어요.

## [1.1.8] - 2026-12-08

### 수정
- Windows APO 모드: 에디터를 닫아 두어도 앱이 플러그인 파일을 계속 붙잡고 있어서, 체인에 있는 플러그인을 업데이트하면
  설치 프로그램이 "파일을 열 수 없습니다"에서 멈추던 문제. 이제 에디터를 닫으면 앱 쪽 사본을 내려 두고(설정은 그대로 보관)
  에디터를 열 때 다시 불러와요. 소리는 원래대로 Windows 오디오 엔진 안에서 계속 처리돼요.

## [1.1.7] - 2026-11-30

### 변경
- Windows: 업데이트 중 Windows 권한 요청(UAC)을 취소하면, 말없이 돌아가는 대신 "업데이트를 설치하지 않았어요" 안내를 보여줘요.

## [1.1.6] - 2026-11-30

### 수정
- Windows: 설치 마지막 화면의 "실행"이 앱을 관리자 권한으로 띄우던 문제. 이제 Explorer를 거쳐 일반 사용자 권한으로 실행돼요
  (앱이 불러오는 플러그인도 관리자 권한으로 돌지 않아요).

## [1.1.5] - 2026-11-30

### 추가
- Windows: APPLY TO 맨 위에 "All outputs (follows the Windows output)". UAC 한 번으로 지금 보이는 모든 출력 장치에 APO를 걸어서,
  Windows 출력을 바꿔도(소리 아이콘, 설정, 장치 전환) 체인이 따라가요. 나중에 새로 연결한 장치에는 한 번 더 적용해야 해요.
- Windows: Windows가 APO가 없는 출력으로 재생 중이면 상태 줄에 그 장치 이름을 보여줘요.

### 수정
- Windows: 적용하는 동안(UAC 대기 포함) 창을 잠가서, 그 사이 들어온 선택이 다른 장치에 두 번째 설치를 시작하지 못하게 했어요.
  한 테스트 PC에서 Odyssey를 골랐는데 Realtek에 적용된 적이 있어요. 적용 뒤에는 실제로 고른 장치에만 걸렸는지 확인하고, 다르면 알려줘요.
- Windows: 설정 도구가 백업에서 PluginRack APO를 다시 써넣지 않고, 다른 장치에 남은 PluginRack APO를 지워요(제거할 때도).
- Windows: PluginRackAPOSetup.log에 첫 글자만 남던 문제(와이드 문자열 `%s` → `%ls`), 장치 ID도 함께 기록해요.

## [1.1.4] - 2026-11-29

### 추가
- 아래쪽 줄에 작은 버전 표시(예: v1.1.4)
- 자동 업데이트: 앱을 켤 때와 그 뒤 하루에 한 번 GitHub 최신 릴리스를 확인하고, 새 버전이 있으면 황동색 "Update x.y.z" 버튼을 보여줘요.
  누르면 받기 → 검증 → 교체 → 재실행까지 자동이고, 체인과 설정은 그대로예요.
  - macOS(직접 배포판): Producer dk Developer ID 서명과 공증, 번들 ID, 버전이 맞는 앱만 설치해요.
    Mac App Store 빌드에는 들어가지 않아요(App Store가 업데이트해요).
  - Windows(설치판): 설치 파일의 ECDSA 서명(.sig)을 앱에 들어 있는 공개키로 확인한 뒤, UAC 한 번으로 조용히 설치하고 다시 실행해요.
    zip 판은 릴리스 페이지를 열어줘요. 릴리스 서명에는 저장소 Secret `UPDATE_SIGNING_KEY`가 필요해요(`scripts/sign-update.sh`).

### 변경
- 안내창, 오류·안내 문구, 툴팁, Windows 설치 프로그램, macOS 권한 요청 문구가 시스템 언어를 따라가요(한국어 시스템에서는 한국어).
  BYPASS, MODE, EDIT 같은 패널 라벨은 계속 영문이에요.

## [1.1.3] - 2026-11-29

### 변경
- Windows: 상단 영역 정리 — MODE / APPLY TO(OUTPUT) / SOURCE 라벨을 한 열에 오른쪽 정렬해 칸 바로 옆에 붙이고,
  BYPASS와 같은 줄 높이로 맞췄어요. 간격을 줄이고 장치 칸을 넓혀 긴 장치 이름도 잘리지 않아요.

## [1.1.2] - 2026-11-29

### 변경
- 새 디자인 (macOS·Windows 공통): dk MASTER와 같은 하드웨어 패널 — 파란 아노다이즈드 금속, 모듈·이름판, 황동 포인트
  - Gain은 황동 노브(드래그, Shift 미세 조절, 더블클릭 0 dB), IN/OUT은 세로 미터
  - 플러그인 행마다 IN / EDIT / ▲ / ▼ / ✕ 버튼 (Windows: 아래쪽 버튼 줄 대신)
  - Windows: 메뉴 막대 대신 아래쪽 로고를 누르면 정보 창, 어두운 제목 표시줄
- 앱 화면, APO 설정 도구, Windows 설치 프로그램, Mac DMG 배경의 문구를 영문으로 변경
- 아래쪽 줄에 Producer dk Instagram 링크 추가

### 추가
- Windows 코드 서명 준비 (SignPath Foundation): 태그를 올리면 GitHub Actions가 Windows 파일을 빌드해 릴리스에 올려요

## [1.1.1] - 2026-11-29

### 추가
- macOS: Mac App Store용 샌드박스 빌드 — AU를 별도 프로세스에서 불러와 iLok 보호 플러그인도 동작, VST3는 제외
  (`mac/app-store/build-app-store.sh`, 로컬 시험판 `prepare-sandbox-preview.sh`)

### 수정
- Windows on ARM: 1.1.0 설치 프로그램(x64 전용)으로 설치하면 APO를 적용한 출력 장치에서 소리가 나지 않던 문제
  (ARM64 Windows 오디오 엔진은 x64 APO를 불러오지 못해요)
  - 설치 프로그램이 x64와 ARM64를 모두 담고, ARM PC에는 ARM64용을 설치해요.
  - x64용 앱과 설정 도구는 ARM PC에서 APO를 적용하지 않고 ARM64용을 받으라고 안내해요.
  - 이미 맞지 않는 APO가 적용돼 있으면 앱이 경고하고, 배너를 눌러 다시 적용할 수 있어요.
- macOS: 출력 장치나 샘플레이트가 바뀌어 플러그인을 다시 준비할 때 AU를 새 엔진으로 옮기지 않고 기존 엔진을 재사용

## [1.1.0] - 2026-11-28

### 변경
- 제품 이름을 dk PLUG-IN-RACK으로 변경하고 macOS 및 Windows 아이콘을 교체했어요.
- 설치 화면, 앱 정보 창, 배포 파일 이름에 새 제품명과 Producer dk 크레딧을 적용했어요.

### 추가
- Windows: APO 모드 — 가상 오디오 장치 없이 출력 장치에 바로 VST3 체인을 적용 (Windows 오디오 엔진 안에서 처리)
  - 앱에서 적용 장치 선택(관리자 권한), 편집 창 조작 실시간 반영, 플러그인 미터·입출력 미터·상태 표시
  - 앱을 꺼도 마지막 체인으로 계속 처리, 제거 시 장치 원래 설정 복원
- Windows: ARM64 빌드 (`ARCH=arm64 ./windows/build.sh`, llvm-mingw 필요)

## [1.0.0] - 2026-11-28

### 추가
- macOS: 시스템 오디오(Core Audio process tap) → AU/VST3 플러그인 체인 → 출력 장치
- macOS: 출력 장치와 macOS 시스템 출력 양방향 동기화, BYPASS(Space), 드래그로 순서 변경, 체인 자동 저장
- macOS: 플러그인 화면 갱신 최적화(장치 실제 버퍼 크기로 준비), Pro-Q 4 분석기 등 VST3 메시지/Data Exchange 지원
- macOS: dk 아이콘, 설치 안내 화면이 있는 DMG
- Windows: 가상 오디오 장치(VB-CABLE 등) → VST3 체인 → 출력 장치 (WASAPI, 드리프트 보정 리샘플러)
- Windows: Mac과 같은 기능(BYPASS, 드래그 순서 변경, 켜기/끄기, 편집 창, 상태 저장, 출력 장치 동기화)
- Windows: 설치 프로그램(NSIS)과 포터블 ZIP

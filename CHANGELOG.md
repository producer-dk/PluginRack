# 변경 기록

이 프로젝트의 주요 변경 사항을 버전별로 적어요. 버전 규칙은 [Semantic Versioning](https://semver.org/lang/ko/)을 따라요.
새 버전은 `./scripts/bump-version.sh <x.y.z|major|minor|patch>`로 시작해요.

## [1.0.0] - 2026-11-28

### 추가
- macOS: 시스템 오디오(Core Audio process tap) → AU/VST3 플러그인 체인 → 출력 장치
- macOS: 출력 장치와 macOS 시스템 출력 양방향 동기화, BYPASS(Space), 드래그로 순서 변경, 체인 자동 저장
- macOS: 플러그인 화면 갱신 최적화(장치 실제 버퍼 크기로 준비), Pro-Q 4 분석기 등 VST3 메시지/Data Exchange 지원
- macOS: dk 아이콘, 설치 안내 화면이 있는 DMG
- Windows: 가상 오디오 장치(VB-CABLE 등) → VST3 체인 → 출력 장치 (WASAPI, 드리프트 보정 리샘플러)
- Windows: Mac과 같은 기능(BYPASS, 드래그 순서 변경, 켜기/끄기, 편집 창, 상태 저장, 출력 장치 동기화)
- Windows: 설치 프로그램(NSIS)과 포터블 ZIP

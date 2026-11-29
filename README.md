# dk PLUG-IN-RACK

컴퓨터에서 재생되는 **모든 소리**를 실제 **AU / VST3 플러그인** 체인으로 처리해서 원하는 출력 장치로 내보내는 앱이에요.
macOS와 Windows를 지원해요.

**[다운로드 페이지 / Download page](https://producer-dk.github.io/PluginRack/) · [모든 파일 / All files](https://github.com/producer-dk/PluginRack/releases/latest) · [사용 안내](docs/guide-ko.md) · [Code signing policy](#code-signing-policy)** — 설치, 처음 설정, 문제 해결

```
시스템 오디오 ──▶ 플러그인 1 ──▶ 플러그인 2 ──▶ … ──▶ 출력 장치
```

| | macOS | Windows |
|---|---|---|
| 시스템 소리 받기 | Core Audio process tap (추가 설치 없음) | APO: 출력 장치에 바로 적용 (추가 설치 없음) 또는 가상 오디오 장치 (VB-CABLE 등) |
| 플러그인 | AU, VST3 | VST3 |
| 요구 사항 | macOS 14.4+, Apple Silicon | Windows 10/11 64비트 |
| 배포 파일 | `.dmg`, `.zip` | 설치 파일 `.exe`, 포터블 `.zip` |

공통 기능: BYPASS(Space), 플러그인별 켜기/끄기, 드래그로 순서 변경, 플러그인 편집 창, 체인과 플러그인 상태 자동 저장,
시스템 출력 장치와 앱 출력 장치 양방향 동기화.

## 설치

- **macOS:** [**dk-plug-in-rack-mac.dmg**](https://github.com/producer-dk/PluginRack/releases/latest/download/dk-plug-in-rack-mac.dmg)를 받아요.
  누르면 바로 최신 버전이 받아져요(macOS 14.4 이상, Apple Silicon).
- **Windows:** [**dk-plug-in-rack-windows-setup.exe**](https://github.com/producer-dk/PluginRack/releases/latest/download/dk-plug-in-rack-windows-setup.exe)를 받아 실행해요.
  누르면 바로 최신 설치 파일이 받아져요(x64·ARM64 자동 선택).

  > **"Windows protected your PC"?** Click **More info → Run anyway**. The installer isn't code-signed yet.
  > **"Windows의 PC 보호" 창이 뜨나요?** **추가 정보 → 실행**을 누르세요. 아직 코드 서명이 없어서 나오는 안내예요.

  winget으로도 설치할 수 있어요(명령 프롬프트나 PowerShell).

  ```
  winget install ProducerDK.PluginRack
  ```

  > winget 등록을 준비하고 있어요. 등록이 끝나기 전에는 위 명령으로 찾을 수 없어요.

  업데이트는 `winget upgrade ProducerDK.PluginRack`, 제거는 `winget uninstall ProducerDK.PluginRack`이에요.
  winget으로 설치하면 브라우저 다운로드 때 뜨는 SmartScreen 경고가 나오지 않아요.

## 폴더 구조

```
VERSION                  버전 (두 플랫폼 공통, 유일한 기준)
CHANGELOG.md             버전별 변경 기록
build.sh                 빌드: ./build.sh [mac|windows|all]
release.sh               배포 파일: ./release.sh [mac|windows|all] → dist/<버전>/
scripts/
  version.sh             VERSION 읽기 (각 빌드 스크립트가 사용)
  bump-version.sh        버전 올리기
  make-icons.sh          아이콘 다시 만들기 (icns, ico)
shared/
  vst3host/              VST3 호스팅 C API (macOS·Windows 공용, Steinberg SDK 사용)
  resources/             원본 아이콘 (icon-1024.png)
  tools/MakeIcon/        dk 아이콘 생성기
mac/                     macOS 앱 (SwiftUI, Core Audio, AVAudioEngine)
  Sources/  Tests/  Tools/  Resources/  Info.plist
  build.sh  build_vst3.sh  release.sh
windows/                 Windows 앱 (Win32, WASAPI) — macOS에서 크로스 컴파일
  src/                   앱 (apolink.*: APO 모드, audio.*: VB-CABLE 모드)
  apo/                   APO: Windows 오디오 엔진(audiodg.exe) 안에서 체인을 돌리는 DLL + 설치 도구
  res/  installer/  testplugin/
  build.sh  release.sh  toolchain.sh (ARCH=x64 | arm64)
third_party/vst3sdk/     Steinberg VST3 SDK 3.8.1 (git 서브모듈: base, pluginterfaces, public.sdk)
```

## 개발 환경 (macOS)

```bash
xcode-select --install          # 또는 Xcode
brew install mingw-w64 makensis # Windows x64 빌드용
# Windows ARM64 빌드: llvm-mingw(github.com/mstorsjo/llvm-mingw)를 받아 LLVM_MINGW 환경 변수로 지정
git clone --recursive <이 저장소 주소>
```

이미 클론했다면 서브모듈을 받아요.

```bash
git submodule update --init --recursive
```

## 빌드

```bash
./build.sh            # 둘 다
./build.sh mac        # "mac/build/dk PLUG-IN-RACK.app"
./build.sh windows    # windows/build/dist/PluginRack.exe (+ PluginRackAPO.dll, PluginRackAPOSetup.exe)
ARCH=arm64 windows/build.sh   # windows/build/dist-arm64/ (Windows on ARM)
```

Mac 오프라인 플러그인 테스트:

```bash
mac/build/chaintest                       # Apple AU 처리 테스트
mac/build/chaintest vst3 <번들.vst3> <cid>  # VST3 처리·상태 저장 테스트
```

Windows 테스트용 플러그인(PR Test Gain)은 `windows/testplugin/build.sh`(ARM64는 `ARCH=arm64`)로 만들어요.
APO 모드 테스트: `PluginRackAPOSetup.exe` 옆 `TestVST3` 폴더의 번들은 설치할 때 `C:\Program Files\Common Files\VST3`로 복사돼요.
APO 로그는 `C:\ProgramData\PluginRack\apo-log.txt`, 설치 로그는 `PluginRackAPOSetup.log`예요.
`PluginRack.exe` 옆의 `VST3` 폴더에 넣으면 스캔돼요. 같은 폴더에 `debug.flag` 파일을 두면 상세 로그(`PluginRack.log`)가 남아요.

## 배포 (버전업 절차)

1. 버전 올리기 → `CHANGELOG.md` 채우기

   ```bash
   ./scripts/bump-version.sh minor     # 1.0.0 → 1.1.0  (patch / major / 1.2.3 도 가능)
   ```

2. 배포 파일 만들기 (`dist/<버전>/`에 모이고 `SHA256SUMS.txt`도 생겨요)

   ```bash
   ./release.sh
   ```

   - macOS 정식 서명·공증(Apple Developer 계정 필요):
     `DEVELOPER_ID="Developer ID Application: 이름 (TEAMID)" NOTARY_PROFILE=프로필 ./release.sh mac`
   - 서명이 없으면 macOS는 처음 열 때 우클릭 → 열기, Windows는 SmartScreen에서 "추가 정보 → 실행"이 필요해요.

3. 커밋하고 태그 붙이기

   ```bash
   git commit -am "Release 1.1.0"
   git tag v1.1.0
   git push --follow-tags
   ```

4. 태그를 올리면 GitHub Actions(`.github/workflows/release-windows.yml`)가 Windows 파일을 빌드해서 그 버전의
   GitHub Release에 올려요. 코드 서명이 설정되어 있으면 서명 승인을 기다렸다가 서명된 파일을 올려요([코드 서명](docs/code-signing.md)).
   Mac 파일은 직접 올려요(`gh release upload v1.1.0 dist/1.1.0/*-mac.*`, 릴리스가 아직 없으면 `gh release create`).
   `release.sh`가 만든 버전 없는 `dk-plug-in-rack-mac.dmg`(고정 다운로드 링크용)도 이 명령에 같이 들어가요.

앱 버전은 빌드할 때 `VERSION`에서 자동으로 들어가요(macOS `Info.plist`, Windows 파일 속성·설치 프로그램).
빌드 번호는 git 커밋 수예요.

GitHub Actions(`.github/workflows/build.yml`)가 push와 PR마다 두 플랫폼 빌드를 확인해요.

### Mac App Store 빌드

앱스토어판은 App Sandbox 안에서 실행돼요. 같은 코드가 샌드박스를 감지하면 이렇게 동작해요.

- AU는 별도 프로세스(Apple AU 호스팅 서비스)에서 불러와요. iLok(PACE) 보호 플러그인도 GarageBand처럼 그대로 동작해요.
- VST3는 샌드박스 안에서 PACE 보호 플러그인이 로드되지 않아서 앱스토어판에서는 제공하지 않아요. 스캐너도 번들에서 빠져요.

```bash
# 로컬 시험판 (애드혹 서명, 번들 ID local.pluginrack.app.sandboxpreview)
mac/app-store/prepare-sandbox-preview.sh "mac/build/dk PLUG-IN-RACK.app" "/tmp/Sandbox Preview.app"

# 제출용 .pkg (Apple Distribution · Mac Installer Distribution 인증서와 프로비저닝 프로필 필요)
TEAM_ID=… BUNDLE_ID=… PROFILE=….provisionprofile mac/app-store/build-app-store.sh
```

## Code signing policy

Free code signing provided by [SignPath.io](https://about.signpath.io), certificate by [SignPath Foundation](https://signpath.org).

> 신청 준비 중이에요. 승인되기 전에 배포된 Windows 파일은 서명되어 있지 않아요.

- Windows 배포 파일(설치 파일, `PluginRack.exe`, `vst3scan.exe`, `PluginRackAPO.dll`, `PluginRackAPOSetup.exe`)은 이 저장소의
  소스로 GitHub Actions에서 빌드한 것만 서명해요(`.github/workflows/release-windows.yml`).
- 역할 / Team roles
  - Committers and reviewers: [producer-dk](https://github.com/producer-dk)
  - Approvers: [producer-dk](https://github.com/producer-dk)
- 다른 사람의 변경(Pull request)은 Committer가 검토한 뒤에 합쳐요. 모든 서명 요청은 Approver가 직접 승인해요.
- 개인정보 / Privacy: 이 프로그램은 사용자가 요청하지 않는 한 어떤 정보도 다른 네트워크 시스템으로 보내지 않아요.
  This program will not transfer any information to other networked systems unless specifically requested by the user
  or the person installing or operating it. 자세한 내용: [개인정보 처리방침](PRIVACY.md)
- 시스템 변경: 앱에서 출력 장치를 고르면 확인을 받은 뒤 그 장치의 Windows 오디오 효과 설정에 APO를 등록해요.
  제거하면 원래 설정으로 되돌려요.

## 라이선스

- dk PLUG-IN-RACK — MIT 라이선스 (`LICENSE`)
- VST3 SDK: Steinberg, MIT 라이선스 (`third_party/vst3sdk`)
- VST는 Steinberg Media Technologies GmbH의 상표예요.

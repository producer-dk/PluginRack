# Windows 코드 서명 (SignPath Foundation)

오픈소스 프로젝트는 [SignPath Foundation](https://signpath.org)에서 Windows 코드 서명을 무료로 받을 수 있어요.
이 저장소에는 서명에 필요한 설정이 모두 들어 있고, SignPath 값만 넣으면 서명이 켜져요.

| 파일 | 역할 |
|---|---|
| `.github/workflows/release-windows.yml` | 태그(`v*`)를 올리면 Windows 파일을 빌드하고, 서명한 뒤 GitHub Release에 올려요 |
| `.signpath/binaries.xml` | 1차 서명: exe, dll 8개 (x64, ARM64) |
| `.signpath/installer.xml` | 2차 서명: 설치 파일 |
| `windows/res/version.rc` | 모든 파일의 제품명과 버전 (SignPath가 서명 전에 검사해요) |
| `README.md`의 "Code signing policy" | SignPath가 요구하는 공개 정책 |

서명 값을 넣기 전에도 워크플로는 동작해요. 그때는 서명되지 않은 파일을 올려요.

## 1. 신청 전에 해둘 것

- **2단계 인증(MFA):** GitHub 계정에 켜요. SignPath 계정을 만든 뒤에는 SignPath에도 켜요. 약관에서 모든 팀원에게 요구하는 조건이에요.
- **평판 쌓기:** 실행 프로그램은 "확인 가능한 평판"이 필요해요. 기준 숫자는 공개되지 않았어요.
  다운로드 수, GitHub 스타, 소개 글, 영상 같은 사용 흔적이 어느 정도 생긴 뒤에 신청하세요.
- **릴리스 한 번 해보기:** 태그를 올려서 `release-windows` 워크플로가 Release에 파일을 올리는지 확인해요.

## 2. 신청

1. https://signpath.org/apply 에서 신청해요. 저장소 주소는 https://github.com/producer-dk/PluginRack 예요.
2. 이 앱은 시스템 설정을 바꾸는 프로그램이라 신청서에 다음 내용을 적어두면 좋아요.
   - APO(오디오 효과)는 사용자가 앱에서 장치를 고르고 확인을 누를 때만 등록돼요.
   - 설치 화면과 앱의 확인 창에서 이 변경을 미리 안내해요.
   - 제거하면 원래 설정으로 되돌려요.
3. 승인되면 SignPath에서 조직과 프로젝트가 만들어져요.

## 3. 승인 후 SignPath 설정

1. 프로젝트에 **Trusted build system**으로 `GitHub.com`을 연결해요.
2. **Artifact configuration**을 두 개 만들어요. 슬러그는 워크플로에 적힌 이름과 같아야 해요.
   - `binaries`: `.signpath/binaries.xml` 내용을 붙여 넣어요.
   - `installer`: `.signpath/installer.xml` 내용을 붙여 넣어요.
3. 서명 정책(Signing policy) 슬러그가 `release-signing`인지 확인해요. 다르면 워크플로의 `signing-policy-slug`를 바꿔요.
4. API 토큰을 만들어요. 서명 요청 제출 권한만 있는 사용자(CI용)로 만들어요.

## 4. GitHub 저장소 설정

Settings → Secrets and variables → Actions에서 다음 값을 넣어요.

| 종류 | 이름 | 값 |
|---|---|---|
| Variable | `SIGNPATH_ORGANIZATION_ID` | SignPath 조직 ID |
| Variable | `SIGNPATH_PROJECT_SLUG` | SignPath 프로젝트 슬러그 |
| Secret | `SIGNPATH_API_TOKEN` | 3-4에서 만든 토큰 |

## 5. 릴리스할 때

1. 평소처럼 버전을 올리고 태그를 올려요(README의 "배포" 참고).
2. 워크플로가 1차 서명 요청을 보내면 SignPath에서 **승인**해요.
3. 설치 파일이 만들어지면 2차 서명 요청이 와요. 다시 **승인**해요.
4. 서명된 설치 파일, zip, `SHA256SUMS-windows.txt`가 Release에 올라가요.

승인은 24시간 안에 해야 해요. 그 뒤에는 워크플로가 실패해서 다시 실행해야 해요.

## 참고

- 서명 인증서는 SignPath Foundation 이름으로 발급돼요. 게시자는 "SignPath Foundation"으로 표시돼요.
- 설치 프로그램이 만드는 `Uninstall.exe`는 서명되지 않아요(NSIS가 설치할 때 직접 만들어요).
- 서명해도 처음에는 SmartScreen 경고가 뜰 수 있어요. 다운로드가 쌓이면서 사라져요.

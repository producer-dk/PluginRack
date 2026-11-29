# winget 등록

Windows 사용자가 이렇게 설치할 수 있게 하려는 거예요.

```
winget install ProducerDK.PluginRack
```

winget으로 설치하면 브라우저에서 받은 파일이 아니라서, 서명이 없어도 SmartScreen 경고가 뜨지 않아요.

| 파일 | 역할 |
|---|---|
| `packaging/winget/manifests/p/ProducerDK/PluginRack/<버전>/` | 매니페스트 4개 (버전, 설치 파일, 영어 설명, 한국어 설명) |
| `.github/workflows/release-windows.yml`의 `winget` 작업 | 두 번째 버전부터 새 버전을 자동으로 제출해요 (처음에는 꺼져 있어요) |

- 패키지 ID: `ProducerDK.PluginRack`
- 설치 파일: GitHub Release의 `dk-plug-in-rack-<버전>-windows-setup.exe` 하나예요. x64와 ARM64가 모두 들어 있어서, 매니페스트에는 두 아키텍처에 같은 파일을 적어요.
  Release에는 버전 없는 복사본 `dk-plug-in-rack-windows-setup.exe`(고정 다운로드 링크용)도 있지만, 자동 제출은 버전이 붙은 파일만 골라요.
- 무인 설치: NSIS 기본 옵션 `/S`를 써요. 설치 범위는 컴퓨터 전체(관리자 권한)예요.

## 1. 처음 등록 (직접)

첫 버전은 Microsoft 검토를 거쳐 사람이 직접 제출해야 해요. Windows(Parallels 같은 VM도 괜찮아요)에서 해요.

1. 매니페스트를 검사해요.
   ```
   winget validate packaging\winget\manifests\p\ProducerDK\PluginRack\1.1.7
   ```
2. 실제로 설치되는지 확인해요. 로컬 매니페스트 설치를 한 번 켜야 해요(관리자 PowerShell).
   ```
   winget settings --enable LocalManifestFiles
   winget install --manifest packaging\winget\manifests\p\ProducerDK\PluginRack\1.1.7
   ```
   설치된 뒤 앱이 열리는지, "설정 > 앱"에서 제거되는지도 확인해요.
3. 제출해요. 둘 중 편한 방법으로 하면 돼요.
   - **wingetcreate**(권장): `winget install Microsoft.WingetCreate` 후
     ```
     wingetcreate submit --token <GitHub 토큰> packaging\winget\manifests\p\ProducerDK\PluginRack\1.1.7
     ```
   - **직접 PR**: https://github.com/microsoft/winget-pkgs 를 fork하고, 위 폴더를 같은 경로(`manifests/p/ProducerDK/PluginRack/1.1.7/`)에 넣어 Pull Request를 열어요.
4. PR에서 자동 검사(설치 테스트, 백신 검사)가 돌고, 그 뒤 Microsoft 담당자가 검토해요. 보통 며칠 걸려요.
   첫 PR에서는 Microsoft 기여 동의(CLA)에 서명하라는 댓글이 달릴 수 있어요.

## 2. 이후 버전 자동 제출

첫 버전이 winget에 들어간 뒤에 켜요.

1. GitHub에서 https://github.com/microsoft/winget-pkgs 를 본인 계정으로 fork해요.
2. classic 토큰을 `public_repo` 권한으로 만들어요(GitHub → Settings → Developer settings → Personal access tokens).
3. 이 저장소의 Settings → Secrets and variables → Actions에 넣어요.

   | 종류 | 이름 | 값 |
   |---|---|---|
   | Secret | `WINGET_TOKEN` | 위 토큰 |
   | Variable | `WINGET_SUBMIT` | `true` |

4. 이제 태그(`v*`)를 올리면 Windows 파일이 Release에 올라간 뒤 winget-pkgs에 새 버전 PR이 자동으로 열려요.
   첫 자동 PR은 아키텍처가 x64, arm64 두 개로 그대로 들어갔는지 한 번 확인해 주세요.

## 참고

- 등록이 끝나면 README "설치" 섹션의 "winget 등록을 준비하고 있어요" 안내 줄을 지워요.

- SignPath 서명을 켜면 설치 파일 해시가 바뀌지만, 버전마다 새로 계산하니 따로 할 일은 없어요.
- 매니페스트 형식: https://github.com/microsoft/winget-pkgs/tree/master/doc/manifest

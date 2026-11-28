#!/bin/zsh
# Sets a new version: ./scripts/bump-version.sh 1.1.0   or   ./scripts/bump-version.sh patch|minor|major
# Updates VERSION and opens a new section at the top of CHANGELOG.md. Commit, then tag: git tag v<version>
set -euo pipefail
cd "$(dirname "$0")/.."
source scripts/version.sh
p=($PR_VERSION_PARTS)
case ${1:-} in
  major) new="$((p[1] + 1)).0.0" ;;
  minor) new="${p[1]}.$((p[2] + 1)).0" ;;
  patch) new="${p[1]}.${p[2]}.$((p[3] + 1))" ;;
  [0-9]*.[0-9]*.[0-9]*) new=$1 ;;
  *) echo "usage: $0 <x.y.z | major | minor | patch>   (current: $PR_VERSION)" >&2; exit 2 ;;
esac
printf '%s\n' "$new" > VERSION
today=$(date +%Y-%m-%d)
python3 - "$new" "$today" <<'PY'
import sys
new, today = sys.argv[1], sys.argv[2]
p = "CHANGELOG.md"
s = open(p, encoding="utf-8").read()
marker = "## ["
i = s.find(marker)
entry = f"## [{new}] - {today}\n\n### 추가\n- \n\n### 변경\n- \n\n### 수정\n- \n\n"
s = s[:i] + entry + s[i:] if i >= 0 else s + "\n" + entry
open(p, "w", encoding="utf-8").write(s)
PY
echo "VERSION: $PR_VERSION -> $new  (fill in CHANGELOG.md, commit, then: git tag v$new)"

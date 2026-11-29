#!/bin/zsh
# Builds release packages for the version in ./VERSION and collects them in dist/<version>/.
#   ./release.sh [mac|windows|all]   (default: all)
#   Mac signing/notarization: DEVELOPER_ID=... NOTARY_PROFILE=... ./release.sh mac   (see mac/release.sh)
set -euo pipefail
cd "$(dirname "$0")"
source scripts/version.sh
target=${1:-all}
[[ -f third_party/vst3sdk/base/source/fobject.cpp ]] || git submodule update --init --recursive
mkdir -p "dist/$PR_VERSION"
if [[ $target == mac || $target == all ]]; then
  mac/release.sh
  cp "mac/build/release/$PR_PACKAGE_NAME-$PR_VERSION-mac.dmg" "mac/build/release/$PR_PACKAGE_NAME-$PR_VERSION-mac.zip" "dist/$PR_VERSION/"
  # Same dmg without the version: releases/latest/download/dk-plug-in-rack-mac.dmg always gets the newest one.
  cp "mac/build/release/$PR_PACKAGE_NAME-$PR_VERSION-mac.dmg" "dist/$PR_VERSION/$PR_PACKAGE_NAME-mac.dmg"
fi
if [[ $target == windows || $target == win || $target == all ]]; then
  windows/release.sh
  cp windows/build/release/$PR_PACKAGE_NAME-$PR_VERSION-windows* "dist/$PR_VERSION/"
fi
( cd "dist/$PR_VERSION" && shasum -a 256 "$PR_PACKAGE_NAME-$PR_VERSION"-* > SHA256SUMS.txt && cat SHA256SUMS.txt )
echo "Release $PR_VERSION (build $PR_BUILD): dist/$PR_VERSION/"

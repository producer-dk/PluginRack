#!/bin/zsh
# Shared version helpers. Source this file: `source scripts/version.sh` (from any folder in the repo).
#   PR_VERSION  e.g. 1.2.0   (from the VERSION file at the repo root — the single source of truth)
#   PR_BUILD    e.g. 57      (number of git commits; 0 outside a git checkout)
PR_ROOT=${0:A:h:h}
PR_PRODUCT_NAME="dk PLUG-IN-RACK"
PR_PACKAGE_NAME=dk-plug-in-rack
PR_VERSION=$(tr -d ' \n\r' < "$PR_ROOT/VERSION")
PR_BUILD=$(git -C "$PR_ROOT" rev-list --count HEAD 2>/dev/null || echo 0)
if [[ ! $PR_VERSION =~ '^[0-9]+\.[0-9]+\.[0-9]+$' ]]; then
  echo "VERSION must look like MAJOR.MINOR.PATCH (got '$PR_VERSION')" >&2
  exit 1
fi
PR_VERSION_PARTS=(${(s:.:)PR_VERSION})

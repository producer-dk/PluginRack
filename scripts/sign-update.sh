#!/bin/zsh
# Signs a Windows installer for the in-app updater: writes <file>.sig, a raw 64-byte ECDSA P-256 signature (r||s)
# over the file's SHA-256. The app checks it against the public key in windows/src/updater.cpp before running it.
#
#   scripts/sign-update.sh <file> [key.pem]
#
# Key: argument, else $UPDATE_SIGNING_KEY (PEM text, as the CI secret), else ~/.config/dk-plug-in-rack/update-signing-key.pem
set -euo pipefail
FILE=${1:?usage: sign-update.sh <file> [key.pem]}
TMP=$(mktemp -d)
trap 'rm -rf "${TMP:?}"' EXIT
if [[ -n "${2:-}" ]]; then KEY=$2
elif [[ -n "${UPDATE_SIGNING_KEY:-}" ]]; then KEY=$TMP/key.pem; print -r -- "$UPDATE_SIGNING_KEY" > "$KEY"
else KEY=$HOME/.config/dk-plug-in-rack/update-signing-key.pem
fi
[[ -f $KEY ]] || { echo "no signing key ($KEY)" >&2; exit 1; }

openssl dgst -sha256 -sign "$KEY" -out "$TMP/sig.der" "$FILE"
# DER SEQUENCE { INTEGER r, INTEGER s } -> 32-byte big-endian r || s
ints=($(openssl asn1parse -inform DER -in "$TMP/sig.der" | awk -F: '/INTEGER/ {print $NF}'))
(( ${#ints} == 2 )) || { echo "unexpected signature encoding" >&2; exit 1; }
raw=""
for h in $ints; do
  while (( ${#h} > 64 )); do h=${h#0}; done
  while (( ${#h} < 64 )); do h="0$h"; done
  raw+=$h
done
print -n -- "$raw" | xxd -r -p > "$FILE.sig"
# self-check with the public key
openssl ec -in "$KEY" -pubout -out "$TMP/pub.pem" 2>/dev/null
openssl dgst -sha256 -verify "$TMP/pub.pem" -signature "$TMP/sig.der" "$FILE" >/dev/null
echo "Signed: $FILE.sig"

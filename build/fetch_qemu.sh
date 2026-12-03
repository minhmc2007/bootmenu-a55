#!/bin/sh
# Fetch the pinned static aarch64 QEMU used by the emulator entry.
# The binary is stored under module/qemu/ and tracked with Git LFS.
set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)
DEST=$ROOT/module/qemu
VER=11.0.0.1
NAME=qemu-system-bin-linux-arm64-aarch64-softmmu-$VER.tar.gz
URL=https://github.com/hermeticbuild/qemu-prebuilt/releases/download/$VER/$NAME
SHA=ca1a93bc07a7186c715c051213ec08560c0be7d90ad284e44fd07dd78bcf0e59

mkdir -p "$DEST"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT

echo "fetching $URL"
curl -fL --retry 3 -o "$TMP/$NAME" "$URL"
echo "$SHA  $TMP/$NAME" | sha256sum -c -

tar -xzf "$TMP/$NAME" -C "$TMP"
BIN=$(find "$TMP" -type f -name qemu-system-aarch64 | head -n 1)
[ -n "$BIN" ] || { echo "qemu-system-aarch64 not found in archive" >&2; exit 1; }
cp "$BIN" "$DEST/qemu-system-aarch64"
chmod 755 "$DEST/qemu-system-aarch64"
echo "installed $DEST/qemu-system-aarch64"

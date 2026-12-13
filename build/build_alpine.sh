#!/bin/sh
# Fetch the Alpine arm64 console rootfs (LXC container image) and repack it
# as gzip: Android's tar cannot decompress xz without an xz binary.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=$ROOT/module/alpine
BASE=https://images.linuxcontainers.org/images/alpine/3.22/arm64/default
NAME=alpine-3.22-arm64-rootfs.tar.gz

mkdir -p "$OUT"
ver=$(curl -fsSL --retry 3 "$BASE/" |
      grep -oE '[0-9]{8}_[0-9]{2}:[0-9]{2}/' | sort -u | tail -1)
ver=${ver%/}
[ -n "$ver" ] || { echo "alpine: cannot list $BASE" >&2; exit 1; }
sha=$(curl -fsSL --retry 3 "$BASE/$ver/SHA256SUMS" |
      awk '$2 == "rootfs.tar.xz" { print $1 }')
[ -n "$sha" ] || { echo "alpine: no checksum for $ver" >&2; exit 1; }

tmp=$OUT/.rootfs.tar.xz
trap 'rm -f "$tmp" "$OUT/.$NAME"' EXIT
echo "alpine: $ver"
curl -fsSL --retry 3 -o "$tmp" "$BASE/$ver/rootfs.tar.xz"
echo "$sha  $tmp" | sha256sum -c - >/dev/null
xz -dc "$tmp" | gzip -9 > "$OUT/.$NAME"
mv "$OUT/.$NAME" "$OUT/$NAME"
echo "alpine: $OUT/$NAME"

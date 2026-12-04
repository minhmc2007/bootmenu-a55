#!/bin/sh
# Build the native ARM64 guest engine from module/src/aemu with the same
# toolchain as bootmenu. No prebuilt libraries, no AEmulator install needed.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
SRC=$ROOT/module/src/aemu
OUT=$ROOT/module/engine
CC=${CC:-aarch64-linux-gnu-gcc}
CFLAGS=${CFLAGS:--Wall -Wextra -Werror -Wno-format-truncation}

mkdir -p "$OUT"
for dir in "$SRC"/[0-9]*; do
    [ -d "$dir" ] || continue
    tag=${dir##*/}
    mkdir -p "$OUT/$tag"
    "$CC" -O2 -static -nostdlib -ffreestanding -fno-builtin \
        -fno-stack-protector -mno-outline-atomics -fno-pic -no-pie \
        -Wno-sequence-point $CFLAGS -Wl,-Ttext-segment=0x2000000000 \
        -Wl,--build-id=none -Wl,-z,norelro \
        -o "$OUT/$tag/libaemu64_$tag.so" "$dir/start.S" "$dir/run64.c"
    aarch64-linux-gnu-strip -s "$OUT/$tag/libaemu64_$tag.so" 2>/dev/null || true
    rm -rf "$OUT/$tag/hal"
    if [ -d "$SRC/hal/$tag" ]; then
        cp -a "$SRC/hal/$tag" "$OUT/$tag/hal"
        find "$OUT/$tag/hal" -type f -path '*/bin/*' -exec chmod 755 {} +
    fi
    echo "engine: $OUT/$tag/libaemu64_$tag.so"
done

"$CC" -O2 -static $CFLAGS -o "$OUT/libbinderd64.so" "$SRC/binderd.c"
aarch64-linux-gnu-strip -s "$OUT/libbinderd64.so" 2>/dev/null || true
echo "engine: $OUT/libbinderd64.so"

rm -rf "$OUT/gl"
if [ -d "$SRC/gl" ]; then
    cp -a "$SRC/gl" "$OUT/gl"
    echo "engine: $OUT/gl"
fi

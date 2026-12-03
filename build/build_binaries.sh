#!/bin/sh
# Build every aarch64 binary that ships in the module.
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
CC=${CC:-aarch64-linux-gnu-gcc}

"$CC" -static -Os -s "$ROOT/module/src/bootmenu.c" -o "$ROOT/module/bin/bootmenu"
"$CC" -static -Os -s -I "$ROOT/module/src" \
    "$ROOT/module/src/aemu_guest.c" "$ROOT/module/src/propc.c" \
    -o "$ROOT/module/bin/aemu_guest"
echo "binary: module/bin/bootmenu"
echo "binary: module/bin/aemu_guest"

sh "$ROOT/build/build_engine.sh"

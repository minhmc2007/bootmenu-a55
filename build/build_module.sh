#!/bin/bash
# Build the OneUI 9 Boot Menu KernelSU module zip
set -e
ROOT=$(cd "$(dirname "$0")/.." && pwd)
MODULE=$ROOT/module
OUT=$ROOT/download
ZIP="$OUT/OneUI9-BootMenu-v1.0.0-KernelSU.zip"
mkdir -p "$OUT"

sh "$ROOT/build/build_binaries.sh"

cd "$MODULE"
# KernelSU/Magisk expect these modes inside the zip.
chmod 755 post-fs-data.sh emulated-soft-reboot.sh service.sh boot-completed.sh action.sh uninstall.sh customize.sh emulator.sh
chmod 755 bin/bootmenu bin/aemu_guest bin qemu/qemu-system-aarch64 qemu
chmod 755 engine engine/* 2>/dev/null || true
chmod 755 engine/*/*.so engine/*.so
chmod 644 module.prop config README.md LICENSE system/etc/bootmenu/README.txt src/bootmenu.c src/font.h alpine/*.tar.gz
chmod 755 alpine
chmod 755 .

rm -f "$ZIP"
zip -r -X "$ZIP" . -x '*.DS_Store' > /dev/null
echo "zip created: $ZIP ($(du -h "$ZIP" | cut -f1))"

# ---- verification ----
echo "=== zip listing ==="
unzip -l "$ZIP"

echo "=== extraction check ==="
rm -rf /tmp/zipcheck && mkdir -p /tmp/zipcheck
cd /tmp/zipcheck && unzip -q "$ZIP"
test -f module.prop && echo "OK: module.prop at zip root"
file bin/bootmenu | grep -Eq "ELF 64-bit LSB executable, ARM aarch64, version 1 \(SYSV\), statically linked" && echo "OK: aarch64 static binary"
for f in post-fs-data.sh emulated-soft-reboot.sh service.sh boot-completed.sh action.sh uninstall.sh customize.sh; do
    sh -n "$f" && echo "OK: syntax $f"
done
test -x bin/bootmenu && echo "OK: binary executable bit"
test -f system/etc/bootmenu/README.txt && echo "OK: magic mount overlay present (systemless)"
test -f src/bootmenu.c && test -f src/font.h && echo "OK: source included"
file bin/aemu_guest | grep -q "ARM aarch64" && echo "OK: aemu_guest built"
test -f engine/libbinderd64.so && ls engine/*/libaemu64_*.so >/dev/null && echo "OK: native engine built"
test -f LICENSE && echo "OK: GPL-3.0 license included"
test -f alpine/*.tar.gz && tar -tzf alpine/*.tar.gz | grep -qx './bin/sh' && echo "OK: alpine minirootfs payload"
file qemu/qemu-system-aarch64 | grep -q "ARM aarch64" && echo "OK: bundled aarch64 qemu"
grep -q "id=oneui9_bootmenu" module.prop && echo "OK: module id"
grep -rEq "TODO|FIXME|XXX" module.prop config *.sh src 2>/dev/null && echo "FAIL: leftovers found" || echo "OK: no leftover placeholders"

echo "=== zip entry permissions (scripts must be 755) ==="
unzip -Z -l "$ZIP" | grep -E "\.sh|bin/bootmenu"

#!/system/bin/sh
# OneUI 9 Boot Menu - installer (KernelSU / Magisk customize.sh)

SKIPUNZIP=0

VER=$(sed -n 's/^version=//p' "$MODPATH/module.prop" 2>/dev/null)
[ -n "$VER" ] || VER="unknown"

ui_print "- OneUI 9 Boot Menu $VER"

ARCH=$(uname -m)
if [ "$ARCH" != "aarch64" ]; then
    abort "! This module ships an aarch64 binary, but this device is $ARCH."
fi

# Alpine rootfs lives on /data, not in the module dir: it survives module
# updates and is writable. The tarball is only an installer payload.
ALPINE_TARBALL="$MODPATH/alpine/alpine-3.22-arm64-rootfs.tar.gz"
ALPINE_DIR=/data/local/alpine
ALPINE_STAMP="$ALPINE_DIR/.bootmenu-payload"
if [ -f "$ALPINE_DIR/bin/busybox" ] && [ "$(cat "$ALPINE_STAMP" 2>/dev/null)" = "${ALPINE_TARBALL##*/}" ]; then
    ui_print "- alpine: kept $ALPINE_DIR"
elif [ -f "$ALPINE_TARBALL" ]; then
    ui_print "- alpine: extracting"
    mkdir -p "$ALPINE_DIR"
    if tar -xzf "$ALPINE_TARBALL" -C "$ALPINE_DIR" && [ -f "$ALPINE_DIR/bin/busybox" ]; then
        echo "${ALPINE_TARBALL##*/}" > "$ALPINE_STAMP"
        ui_print "- alpine: ready"
    else
        ui_print "! alpine: extraction failed, menu shows Alpine as not installed"
    fi
else
    ui_print "! alpine: tarball missing, Alpine not installed"
fi

# Use chmod: not every manager provides set_perm.
chmod 755 "$MODPATH" 2>/dev/null
chmod 755 "$MODPATH/bin" "$MODPATH/bin/bootmenu" "$MODPATH/bin/aemu_guest" "$MODPATH/src" "$MODPATH/alpine" \
    "$MODPATH/engine" 2>/dev/null
for F in post-fs-data.sh emulated-soft-reboot.sh service.sh boot-completed.sh action.sh uninstall.sh; do
    chmod 755 "$MODPATH/$F" 2>/dev/null
done
chmod 644 "$MODPATH/module.prop" "$MODPATH/config" "$MODPATH/README.md" 2>/dev/null
chmod 644 "$MODPATH/alpine/"*.tar.gz 2>/dev/null
mkdir -p "$MODPATH/logs"
chmod 755 "$MODPATH/logs" 2>/dev/null
chmod 644 "$MODPATH/system/etc/bootmenu/README.txt" 2>/dev/null

TIMEOUT=300
[ -f "$MODPATH/config" ] && . "$MODPATH/config"
case "$TIMEOUT" in ''|*[!0-9]*) TIMEOUT=300 ;; esac

ui_print "- installed. VOL +/- select, POWER confirm."
ui_print "- Android boots after ${TIMEOUT} s if untouched."
ui_print "- log: /sdcard/boot.log"

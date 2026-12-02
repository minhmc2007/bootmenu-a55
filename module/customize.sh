#!/system/bin/sh
# OneUI 9 Boot Menu - installer (KernelSU / Magisk customize.sh)

SKIPUNZIP=0

VER=$(sed -n 's/^version=//p' "$MODPATH/module.prop" 2>/dev/null)
[ -n "$VER" ] || VER="unknown"

ui_print " "
ui_print "======================================"
ui_print "  OneUI 9 Boot Menu  $VER"
ui_print "  pre-zygote boot hijack (KernelSU)"
ui_print "======================================"
ui_print " "

ARCH=$(uname -m)
if [ "$ARCH" != "aarch64" ]; then
    abort "! This module ships an aarch64 binary, but this device is $ARCH."
fi
ui_print "- arch: aarch64 OK"

# Alpine rootfs lives on /data, not in the module dir: it survives module
# updates and is writable. The tarball is only an installer payload.
ALPINE_TARBALL="$MODPATH/alpine/alpine-minirootfs-3.22.8-aarch64.tar.gz"
ALPINE_DIR=/data/local/alpine
if [ -f "$ALPINE_DIR/bin/busybox" ]; then
    ui_print "- alpine: existing rootfs kept at $ALPINE_DIR"
elif [ -f "$ALPINE_TARBALL" ]; then
    ui_print "- alpine: extracting minirootfs to $ALPINE_DIR"
    mkdir -p "$ALPINE_DIR"
    if tar -xzf "$ALPINE_TARBALL" -C "$ALPINE_DIR"; then
        if [ -f "$ALPINE_DIR/bin/busybox" ]; then
            ui_print "- alpine: rootfs ready"
        else
            ui_print "  ! alpine: extraction incomplete"
        fi
    else
        ui_print "  ! alpine: extraction failed - the menu shows Alpine as not installed"
    fi
else
    ui_print "  ! alpine: tarball missing from the module - Alpine not installed"
fi

if [ -n "$KSU" ] || [ -n "$KSU_VER" ]; then
    ui_print "- root: KernelSU ${KSU_VER} (magic mount active)"
elif [ -n "$MAGISK_VER" ] || [ -n "$MAGISK_VER_CODE" ]; then
    ui_print "- root: Magisk ${MAGISK_VER} (systemless overlay active)"
else
    ui_print "- root: unknown manager - assuming KernelSU-compatible"
fi

# Device checks below only warn; installation continues.
MFR=$(getprop ro.product.manufacturer)
MODEL=$(getprop ro.product.model)
DEVICE=$(getprop ro.product.device)
REL=$(getprop ro.build.version.release)
SDK=$(getprop ro.build.version.sdk)
ONEUI=$(getprop ro.build.version.oneui)
BUILD_ID=$(getprop ro.build.id)
[ -n "$MODEL" ] || MODEL="unknown model"
[ -n "$DEVICE" ] || DEVICE="unknown device"
ui_print "- device: $MODEL ($DEVICE, Android $REL, SDK $SDK, OneUI $ONEUI)"
ui_print "- build: $BUILD_ID, kernel $(uname -r)"

if [ "$MFR" != "samsung" ]; then
    ui_print "  ! not a Samsung device - untested but will still try"
fi
case "$SDK" in
    ''|*[!0-9]*) ;;
    *) if [ "$SDK" -lt 36 ]; then
           ui_print "  ! SDK < 36: built for OneUI 9 / Android 17, older may work"
       fi ;;
esac

[ -e /dev/graphics/fb0 ] && ui_print "- framebuffer: /dev/graphics/fb0 found" || {
    [ -d /dev/dri ] && ui_print "- display: no fb0, /dev/dri present (DRM path will be used)" ||
        ui_print "  ! no fb0 and no /dev/dri - display may fail (menu waits for keys anyway)"
}
KEYS=$(getevent -pl 2>/dev/null | grep -c KEY_POWER)
case "$KEYS" in ''|*[!0-9]*) KEYS=0 ;; esac
if [ "$KEYS" -ge 1 ]; then
    ui_print "- power key: $KEYS KEY_POWER device(s) found (getevent)"
else
    ui_print "  ! getevent shows no KEY_POWER yet (bootmenu scans by itself too)"
fi
[ -e /sys/class/timed_output/vibrator/enable ] && ui_print "- vibrator: haptic ack available"

# Use chmod: not every manager provides set_perm.
chmod 755 "$MODPATH" 2>/dev/null
chmod 755 "$MODPATH/bin" "$MODPATH/bin/bootmenu" "$MODPATH/src" "$MODPATH/alpine" 2>/dev/null
for F in post-fs-data.sh emulated-soft-reboot.sh service.sh boot-completed.sh action.sh uninstall.sh; do
    chmod 755 "$MODPATH/$F" 2>/dev/null
done
chmod 644 "$MODPATH/module.prop" "$MODPATH/config" "$MODPATH/README.md" 2>/dev/null
chmod 644 "$MODPATH/alpine/"*.tar.gz 2>/dev/null
mkdir -p "$MODPATH/logs"
chmod 755 "$MODPATH/logs" 2>/dev/null
chmod 644 "$MODPATH/system/etc/bootmenu/README.txt" 2>/dev/null

ui_print "- systemless: the /system partition is NEVER modified."
ui_print "  system/etc/bootmenu/ is only overlaid via magic mount."

TIMEOUT=300
TITLE_TEXT="Android Boot Menu"
[ -f "$MODPATH/config" ] && . "$MODPATH/config"
case "$TIMEOUT" in ''|*[!0-9]*) TIMEOUT=300 ;; esac

ui_print " "
ui_print "- installed. On the next boot the phone will show:"
ui_print "      $TITLE_TEXT"
ui_print "      Android / Alpine Linux"
ui_print "- VOL +/- selects, POWER confirms."
ui_print "- In the Alpine console, hold VOL+ and VOL- to return to the menu."
ui_print "- Android auto-continues after ${TIMEOUT} s (config file: TIMEOUT)."
ui_print "- full log: /sdcard/boot.log"
ui_print " "
ui_print "- NOTE: remove/disable the module in the root manager app"
ui_print "  to go back to a normal boot at any time."
ui_print " "

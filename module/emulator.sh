#!/system/bin/sh
# Backend for the File Manager emulator entry. One request per run; the
# request file is written by bootmenu before this script is executed.

MODDIR=${0%/*}
DATA=/data/local/bootmenu
REQ=$DATA/emulator.request

LOG=/sdcard/emulator.log
ADB=/sdcard/adb.log
[ -d /sdcard ] || { LOG=/data/media/0/emulator.log; ADB=/data/media/0/adb.log; }

log() {
    echo "$(date '+%H:%M:%S') $*" >>"$LOG"
}

[ -f "$REQ" ] || { log "emulator: no request file"; exit 0; }
IMAGE=$(sed -n 's/^IMAGE=//p' "$REQ" | head -n 1)
WIDTH=$(sed -n 's/^WIDTH=//p' "$REQ" | head -n 1)
HEIGHT=$(sed -n 's/^HEIGHT=//p' "$REQ" | head -n 1)
NAV3=$(sed -n 's/^NAV3=//p' "$REQ" | head -n 1)
AUDIO=$(sed -n 's/^AUDIO=//p' "$REQ" | head -n 1)
TOUCH=$(sed -n 's/^TOUCH=//p' "$REQ" | head -n 1)

[ -n "$IMAGE" ] && [ -f "$IMAGE" ] || { log "emulator: image missing: $IMAGE"; exit 1; }

QEMU=$MODDIR/qemu/qemu-system-aarch64
[ -x "$QEMU" ] || QEMU=$(command -v qemu-system-aarch64)
[ -n "$QEMU" ] || { log "emulator: qemu-system-aarch64 not bundled (run build/fetch_qemu.sh)"; exit 127; }

GUEST=$DATA/guests/$(basename "$IMAGE" | tr ' /\\' '___')
mkdir -p "$GUEST"
{
    echo "width=$WIDTH"
    echo "height=$HEIGHT"
    echo "nav3=$NAV3"
    echo "touch=$TOUCH"
    echo "audio=$AUDIO"
} >"$GUEST/emulator.prop"

log "emulator: $IMAGE"
log "emulator: ${WIDTH}x${HEIGHT} nav3=$NAV3 audio=$AUDIO touch=$TOUCH"
log "emulator: guest dir $GUEST"
log "emulator: vnc 127.0.0.1:5900"
if [ ! -f "$IMAGE.kernel" ]; then
    log "emulator: missing $IMAGE.kernel - QEMU virt cannot boot a raw image"
    log "emulator: provide <image>.kernel, optional .ramdisk/.dtb/.cmdline"
    exit 2
fi
[ -f "$IMAGE.ramdisk" ] || log "emulator: no $IMAGE.ramdisk (guest may not reach userspace)"

set -- -M virt -cpu max -m 2048 -smp 4
set -- "$@" -drive "file=$IMAGE,format=raw,if=virtio"
set -- "$@" -device virtio-gpu-pci -device virtio-tablet-pci
set -- "$@" -display none -monitor none -vnc 127.0.0.1:0
set -- "$@" -serial "file:$ADB"

[ -f "$IMAGE.kernel" ] && set -- "$@" -kernel "$IMAGE.kernel"
[ -f "$IMAGE.ramdisk" ] && set -- "$@" -initrd "$IMAGE.ramdisk"
[ -f "$IMAGE.dtb" ] && set -- "$@" -dtb "$IMAGE.dtb"
if [ -f "$IMAGE.cmdline" ]; then
    set -- "$@" -append "$(cat "$IMAGE.cmdline")"
fi

# No network yet: the guest has no NIC and no proxy/TLS sidecar.
# set -- "$@" -netdev user,id=net0 -device virtio-net-pci,netdev=net0

# GPU acceleration stays off until the guest has a working virtio-gpu driver.
# set -- "$@" -display egl-headless -device virtio-gpu-gl-pci
# set -- "$@" -device virtio-vga-gl

# Guest audio is optional and depends on a guest audio HAL.
# [ "$AUDIO" = "1" ] && set -- "$@" -audiodev alsa,id=snd0 \
#     -device intel-hda -device hda-duplex,audiodev=snd0

exec "$QEMU" "$@"

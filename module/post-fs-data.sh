#!/system/bin/sh
# OneUI 9 Boot Menu - post-fs-data stage. Runs before zygote and before
# /sdcard exists; logs stay in the module dir until flush.

MODDIR=${0%/*}

# config
TIMEOUT=300
SOFT_TIMEOUT=300
TITLE_TEXT="Android Boot Menu"
FAILSAFE=1

if [ -f "$MODDIR/config" ]; then
    . "$MODDIR/config"
fi

case "$TIMEOUT" in ''|*[!0-9]*) TIMEOUT=300 ;; esac
[ "$TIMEOUT" -lt 5 ] && TIMEOUT=5
[ "$TIMEOUT" -gt 3600 ] && TIMEOUT=3600

# soft / userspace reboot
# KernelSU's soft reboot stops the framework and runs post-fs-data again.
# A cold boot reaches post-fs-data seconds after the kernel starts, so
# uptime over 60 s also marks a soft reboot.
SOFT=0
[ -f "$MODDIR/.soft-reboot" ] && SOFT=1
rm -f "$MODDIR/.soft-reboot"
UPTIME=$(cut -d. -f1 /proc/uptime 2>/dev/null)
case "$UPTIME" in ''|*[!0-9]*) UPTIME=0 ;; esac
[ "$UPTIME" -gt 60 ] && SOFT=1

MENU_TIMEOUT=$TIMEOUT
if [ "$SOFT" = "1" ]; then
    case "$SOFT_TIMEOUT" in ''|*[!0-9]*) SOFT_TIMEOUT=$TIMEOUT ;; esac
    [ "$SOFT_TIMEOUT" -lt 5 ] && SOFT_TIMEOUT=5
    MENU_TIMEOUT=$SOFT_TIMEOUT
    [ "$MENU_TIMEOUT" -gt "$TIMEOUT" ] && MENU_TIMEOUT=$TIMEOUT
fi

# run log
mkdir -p "$MODDIR/logs"
BOOTTAG=$(date +%s 2>/dev/null || echo 0)
RUNLOG="$MODDIR/logs/boot-$BOOTTAG.log"

# If /sdcard is already writable, replace boot.log now and mirror shell lines
# into it. The full run log replaces it again at flush.
DIRECT=0
if [ -d /data/media/0 ] && echo . >/data/media/0/.bootmenu_probe 2>/dev/null; then
    rm -f /data/media/0/.bootmenu_probe
    DIRECT=1
    : > /data/media/0/boot.log
fi

log() {
    L="$(date '+%m-%d %H:%M:%S') $*"
    echo "$L" >> "$RUNLOG" 2>/dev/null
    if [ "$DIRECT" = "1" ]; then
        echo "$L" >> /data/media/0/boot.log 2>/dev/null
    fi
}

log "============================================================"
log "OneUI 9 Boot Menu v1.0.0 - boot $BOOTTAG (post-fs-data, pre-zygote)"
log "device: $(getprop ro.product.manufacturer 2>/dev/null) $(getprop ro.product.model 2>/dev/null) ($(getprop ro.product.device 2>/dev/null))"
log "android: $(getprop ro.build.version.release 2>/dev/null) sdk=$(getprop ro.build.version.sdk 2>/dev/null) oneui=$(getprop ro.build.version.oneui 2>/dev/null)"
log "kernel: $(uname -r 2>/dev/null) arch=$(uname -m 2>/dev/null)"
log "root manager dirs: $(ls /data/adb 2>/dev/null | tr '\n' ' ')"
log "mode: $([ "$SOFT" = "1" ] && echo 'soft/userspace reboot' || echo 'cold boot') (kernel uptime ${UPTIME}s)"
log "timeout=${MENU_TIMEOUT}s (config ${TIMEOUT}s) failsafe=$FAILSAFE direct_sdcard=$DIRECT"

if [ "$SOFT" = "1" ]; then
    for D in /sys/class/drm/*; do
        [ -e "$D/status" ] || continue
        log "drm-sysfs: ${D##*/} status=$(cat "$D/status" 2>/dev/null) modes=$(tr '\n' ' ' < "$D/modes" 2>/dev/null)"
    done
    log "dev-nodes: graphics=$(ls /dev/graphics 2>/dev/null | tr '\n' ' ') fb=$(ls /dev/fb* 2>/dev/null | tr '\n' ' ') dri=$(ls /dev/dri 2>/dev/null | tr '\n' ' ')"
    log "backlight: $(ls /sys/class/backlight 2>/dev/null | tr '\n' ' ')"
fi

# crash-loop failsafe
# After 3 boots in a row without boot completed, skip the menu once. A
# completed boot resets the counter.
if [ "$FAILSAFE" = "1" ]; then
    if [ -f "$MODDIR/.booted" ]; then
        echo 0 > "$MODDIR/.failcount" 2>/dev/null
    fi
    rm -f "$MODDIR/.booted"
    FAILS=$(cat "$MODDIR/.failcount" 2>/dev/null)
    case "$FAILS" in ''|*[!0-9]*) FAILS=0 ;; esac
    if [ "$FAILS" -ge 3 ]; then
        log "FAILSAFE: $FAILS boots in a row never completed - menu skipped this boot"
        echo 0 > "$MODDIR/.failcount" 2>/dev/null
        exit 0
    fi
    FAILS=$((FAILS + 1))
    echo "$FAILS" > "$MODDIR/.failcount" 2>/dev/null
    log "failsafe: boot attempt $FAILS of 3 before auto-skip"
fi

# SELinux: permissive for the menu
# Restored below as soon as the menu exits.
SE_RESTORE=0
SE_STATE=$(getenforce 2>/dev/null)
if [ "$SE_STATE" = "Enforcing" ]; then
    if setenforce 0 2>/dev/null; then
        SE_RESTORE=1
        log "selinux: Enforcing -> permissive for the menu session"
    else
        log "selinux: setenforce failed, continuing anyway"
    fi
else
    log "selinux: state '$SE_STATE'"
fi

# show the menu and wait for POWER
BIN="$MODDIR/bin/bootmenu"
if [ ! -x "$BIN" ]; then
    log "ERROR: $BIN is missing or not executable - continuing boot"
else
    # The vendor composer keeps DRM master after KernelSU's `stop`, so the
    # menu cannot set a CRTC. Stop it for the menu, start it again after.
    COMPOSER=""
    restore_composer() {
        [ -n "$COMPOSER" ] || return 0
        setprop ctl.start "$COMPOSER" 2>/dev/null
        log "composer: $COMPOSER start requested"
        COMPOSER=""
    }
    trap restore_composer EXIT
    if [ "$SOFT" = "1" ]; then
        for S in vendor.hwcomposer-3 vendor.hwcomposer-2-4 vendor.hwcomposer-2-3 composer3-service.exynos; do
            if [ "$(getprop init.svc.$S 2>/dev/null)" = "running" ]; then
                COMPOSER=$S
                break
            fi
        done
        if [ -n "$COMPOSER" ]; then
            log "composer: stopping $COMPOSER to release DRM master"
            setprop ctl.stop "$COMPOSER" 2>/dev/null
            N=0
            while [ "$N" -lt 20 ] && [ "$(getprop init.svc.$COMPOSER 2>/dev/null)" = "running" ]; do
                sleep 0.1
                N=$((N + 1))
            done
            log "composer: $COMPOSER state $(getprop init.svc.$COMPOSER 2>/dev/null)"
            for D in /sys/class/drm/card*-*; do
                [ -e "$D/status" ] || continue
                log "drm-after: ${D##*/} $(cat "$D/status" 2>/dev/null) $(tr '\n' ' ' < "$D/modes" 2>/dev/null)"
            done
        else
            log "composer: no known composer service is running"
        fi
    fi

    for B in /sys/class/backlight/*/brightness; do
        [ -e "$B" ] || continue
        BL=$(cat "$B" 2>/dev/null)
        log "backlight: $B = $BL"
        if [ "$BL" = "0" ]; then
            MAX=$(cat "${B%brightness}max_brightness" 2>/dev/null)
            if [ -n "$MAX" ] && echo "$MAX" > "$B" 2>/dev/null; then
                log "backlight: raised $B to $MAX (was 0)"
            fi
        fi
    done

    # Outer watchdog in case the menu hangs. The menu has its own timeout;
    # this only bounds the console and a stuck binary.
    FORCE_KILL=$((TIMEOUT + 3600))
    if [ "$SOFT" = "1" ]; then
        SOFTARG=--soft
        (
            dump_drm_state() {
                log "drm-state t=$1s:"
                grep -E 'plane\[|connector\[|crtc=|fb=|normalized-zpos|win_id|DPP #|state: |current mode|dsc:|op_mode' \
                    /sys/kernel/debug/dri/1/state 2>/dev/null | head -70 | while IFS= read -r L; do
                    log "drm-state: $L"
                done
            }
            sleep 4
            dump_drm_state 4
            sleep 4
            dump_drm_state 8
        ) &
    else
        SOFTARG=
    fi
    # A soft reboot stops system_server, whose watchdog thread is what keeps
    # /dev/watchdog1 (softdog, 100 s) alive. The timer stays armed after the
    # fd closes, so the menu must pet it while init is blocked here.
    WD_PID=
    if [ "$SOFT" = "1" ] && [ -c /dev/watchdog1 ]; then
        (
            exec 2>/dev/null 9>/dev/watchdog1 || exit 0
            while :; do
                printf x >&9 || exit 0
                sleep 10
            done
        ) &
        WD_PID=$!
        log "watchdog: petting /dev/watchdog1 (pid $WD_PID)"
    fi
    timeout -k 5 "$FORCE_KILL" "$BIN" \
        --timeout "$MENU_TIMEOUT" \
        $SOFTARG \
        --title "$TITLE_TEXT" \
        --mod-dir "$MODDIR" \
        --log "$RUNLOG"
    RC=$?
    if [ -n "$WD_PID" ]; then
        kill "$WD_PID" 2>/dev/null
        log "watchdog: stopped petting /dev/watchdog1"
    fi
    restore_composer
    case "$RC" in
        0)   log "menu: POWER key received - continuing boot" ;;
        2)   log "menu: timed out after ${MENU_TIMEOUT}s - continuing boot" ;;
        3)   log "menu: fail-open (no usable display or keys) - continuing boot" ;;
        124) log "menu: killed by watchdog timeout wrapper - continuing boot" ;;
        137) log "menu: killed hard by watchdog - continuing boot" ;;
        *)   log "menu: exited rc=$RC - continuing boot" ;;
    esac
    if [ "$SOFT" = "1" ]; then
        dmesg | grep -iE 'decon|dsim|panel|hiber' | tail -40 | while IFS= read -r L; do
            log "dmesg: $L"
        done
    fi
fi

# restore SELinux
if [ "$SE_RESTORE" = "1" ]; then
    if setenforce 1 2>/dev/null; then
        log "selinux: restored Enforcing"
    else
        log "WARNING: could not restore Enforcing (a reboot fixes it)"
    fi
fi

log "post-fs-data done - init resumes, zygote/OneUI 9 boot continues now"
exit 0

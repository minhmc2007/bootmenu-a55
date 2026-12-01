#!/system/bin/sh
# OneUI 9 Boot Menu - late_start service stage. Waits for writable storage in
# the background, then replaces /sdcard/boot.log with the newest run log.

MODDIR=${0%/*}

(
    LOGFILE=""
    N=0
    while [ "$N" -lt 600 ]; do
        for P in /storage/emulated/0 /data/media/0; do
            if [ -d "$P" ] && echo . >"$P/.bootmenu_probe" 2>/dev/null; then
                rm -f "$P/.bootmenu_probe"
                LOGFILE="$P/boot.log"
                break
            fi
        done
        [ -n "$LOGFILE" ] && break
        sleep 1
        N=$((N + 1))
    done

    [ -n "$LOGFILE" ] || exit 0

    # Newest run log wins; drop the rest so boot.log has one session.
    NEWEST=0
    for F in "$MODDIR"/logs/boot-*.log; do
        [ -f "$F" ] || continue
        TAG=${F##*/boot-}; TAG=${TAG%.log}
        case "$TAG" in ''|*[!0-9]*) continue ;; esac
        [ "$TAG" -gt "$NEWEST" ] && NEWEST=$TAG
    done
    [ "$NEWEST" -gt 0 ] || exit 0

    : > "$LOGFILE"
    F="$MODDIR/logs/boot-$NEWEST.log"
    cat "$F" >> "$LOGFILE" 2>/dev/null
    echo "$(date '+%m-%d %H:%M:%S') [flush] boot-$NEWEST moved to $LOGFILE" >> "$LOGFILE" 2>/dev/null
    rm -f "$MODDIR"/logs/boot-*.log "$MODDIR"/logs/direct-*
    sync 2>/dev/null
) &

exit 0

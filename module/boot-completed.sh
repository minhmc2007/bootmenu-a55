#!/system/bin/sh
# OneUI 9 Boot Menu - boot completed stage. Resets the failsafe and flushes any
# run log service.sh missed.

MODDIR=${0%/*}

touch "$MODDIR/.booted"
echo 0 > "$MODDIR/.failcount" 2>/dev/null

LATEST=$(ls -t "$MODDIR"/logs/boot-*.log 2>/dev/null | head -n 1)
[ -n "$LATEST" ] && echo "$(date '+%m-%d %H:%M:%S') [boot-completed] sys.boot_completed=1 reached" >> "$LATEST" 2>/dev/null

for P in /storage/emulated/0 /data/media/0; do
    if [ -d "$P" ] && echo . >"$P/.bootmenu_probe" 2>/dev/null; then
        rm -f "$P/.bootmenu_probe"
        SNAP="$MODDIR/logs/.flush.$$"
        if [ -n "$LATEST" ] && cp "$LATEST" "$SNAP" 2>/dev/null; then
            : > "$P/boot.log"
            cat "$SNAP" >> "$P/boot.log" 2>/dev/null
            echo "$(date '+%m-%d %H:%M:%S') [flush] ${LATEST##*/} moved to $P/boot.log" >> "$P/boot.log" 2>/dev/null
        fi
        rm -f "$SNAP" "$MODDIR"/logs/boot-*.log "$MODDIR"/logs/direct-*
        break
    fi
done

exit 0

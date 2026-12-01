#!/system/bin/sh
# OneUI 9 Boot Menu - Action button: config, failsafe state, boot log tail.

MODDIR=${0%/*}

echo "OneUI 9 Boot Menu v1.0.0"
echo "----------------------------------"
echo "config ($MODDIR/config):"
sed -n '1,40p' "$MODDIR/config" 2>/dev/null
echo "----------------------------------"
echo "failsafe: $(cat "$MODDIR/.failcount" 2>/dev/null || echo 0)/3 attempts, last boot completed: $([ -f "$MODDIR/.booted" ] && echo yes || echo no)"
echo "----------------------------------"
echo "/sdcard/boot.log (last 30 lines):"
tail -n 30 /sdcard/boot.log 2>/dev/null || tail -n 30 /storage/emulated/0/boot.log 2>/dev/null || echo "(not available yet)"
echo "----------------------------------"
echo "unflushed run logs:"
ls "$MODDIR"/logs/boot-*.log 2>/dev/null || echo "(none)"

#!/system/bin/sh
# OneUI 9 Boot Menu - uninstall cleanup.
# Module state is removed; /sdcard/boot.log stays (it is user data).

MODDIR=${0%/*}
rm -rf "$MODDIR/logs" "$MODDIR/.booted" "$MODDIR/.failcount" "$MODDIR/.soft-reboot"
echo "OneUI 9 Boot Menu removed. /sdcard/boot.log was kept."

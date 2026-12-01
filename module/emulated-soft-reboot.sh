#!/system/bin/sh
# OneUI 9 Boot Menu - KernelSU emulated soft reboot.
# Runs before "stop": mark the next post-fs-data run so the menu takes the
# display back from the stopped framework inside KernelSU's 35 s budget.

MODDIR=${0%/*}
: > "$MODDIR/.soft-reboot"
exit 0

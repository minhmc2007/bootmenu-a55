OneUI 9 Boot Menu - magic mount marker

This file is overlaid onto /system/etc/bootmenu/ by KernelSU's magic
mount (from the module's system/ directory). It shows the overlay is
active; no file on /system was modified, added, or replaced on disk.

The menu needs no system change. It runs from KernelSU's post-fs-data
stage, which blocks the exec of /system/bin/app_process (zygote) until
the script finishes.

To replace a system file (e.g. a bootanimation), put the modified copy
under <module>/system/... It is blind-mounted over /system the same way.
Never write to the partition directly.

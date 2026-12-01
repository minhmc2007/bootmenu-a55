# How it works

The module runs from KernelSU's `post-fs-data` stage. That stage blocks the
exec of `/system/bin/app_process`, so the menu appears before zygote,
SurfaceFlinger, or the boot animation exist.

`bin/bootmenu` is a static aarch64 binary. It draws with its own font into a
DRM dumb buffer and puts that buffer on the CRTC with `DRM_IOCTL_MODE_SETCRTC`.

## Display

1. `/dev/dri/card0` to `card3` are tried in order. The first card with a
   connected connector and a mode is used.
2. The connector's preferred mode is reused, so the menu renders at the
   panel's native resolution and refresh rate.
3. A dumb buffer is created, mapped, and registered with `ADDFB`. A second
   buffer is created for page flips (see below).
4. `SETCRTC` runs twice: first with no framebuffer to force a full modeset,
   then with the menu buffer and the connector.
5. The connector `DPMS` property is set to on.
6. Every frame is copied into the dumb buffers. `DIRTYFB` is attempted as
   well; the Samsung DPU returns `ENOSYS`, which is harmless for a full
   `SETCRTC`.

If no DRM card is usable, `/dev/graphics/fb0` and then `/dev/fb0` are tried.
On fbdev after a soft reboot, a forced `set_par` puts the fbdev buffer back
on the CRTC, because the stopped framework left its own frame programmed.

The DPU enters self refresh 50 ms after the last commit and a hibernated
CRTC ignores further updates. While the menu waits for input it flips
between the two buffers every 30 ms, which keeps the DPU awake. If a flip
returns `EINVAL` the CRTC already hibernated, and the menu runs a full
modeset again.

## Input

Every `/dev/input/event*` is opened and checked for the `KEY_POWER`
capability with `EVIOCGBIT`. All matching devices are polled. A press
(`value == 1`) continues the boot. Reading evdev does not consume the key
for Android.

## SELinux

If SELinux is enforcing, `post-fs-data.sh` sets it permissive for the menu
session and restores enforcing afterwards. A failed restore is logged and
fixed by the next reboot.

## Vibrator

A POWER press writes `150` to `/sys/class/timed_output/vibrator/enable`.

## Logging

The post-fs-data stage runs before `/sdcard` is mounted on FBE devices, so
every line goes to `logs/boot-<epoch>.log` in the module directory. If
`/data/media/0` is already writable at that point, lines are mirrored to
`/sdcard/boot.log` directly.

`service.sh` waits in the background for writable storage, then replaces
`/sdcard/boot.log` with the newest run log and drops the older ones.
`boot-completed.sh` resets the failsafe and flushes again if `service.sh`
did not run.

Lines are written by shell stages and by `bin/bootmenu` (`--log`). The
Action button in the root manager shows the config, the failsafe state, and
the tail of `/sdcard/boot.log`.

## Failsafe

The menu increments `.failcount` before it runs. `boot-completed.sh` clears
it. After 3 boots in a row that never reached `sys.boot_completed=1`, the
menu is skipped for one boot so a bad display takeover cannot lock the
device out.

Set `FAILSAFE=0` to always show the menu.

## System partition

`/system` is never written. `system/etc/bootmenu/README.txt` exists only to
be magic-mounted by KernelSU, as a marker that the overlay works. The menu
itself needs no system file.

## Exit codes of `bin/bootmenu`

| Code | Meaning |
| --- | --- |
| 0 | POWER key pressed - continue boot |
| 2 | timeout - continue boot |
| 3 | no POWER key device - continue boot |
| 4 | unexpected error |

## Credits

- OneOS (github.com/fahadalijaved/OneOS, Apache-2.0) - reference for
  pre-zygote display work, evdev key scanning, permissive SELinux during
  the menu session, and the vibrator ack.
- KernelSU - module stages and magic mount.
- DejaVu fonts (Bitstream Vera license) for the embedded bitmap font.

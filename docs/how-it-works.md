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

Every `/dev/input/event*` is opened and checked with `EVIOCGBIT` for
`KEY_POWER`, `KEY_VOLUMEUP`, and `KEY_VOLUMEDOWN`. All matching devices are
polled. VOL up/down moves the selection, POWER activates it. Reading evdev
does not consume the key for Android.

The menu and the console open the first multitouch device whose name contains
`touchscreen` and read `ABS_MT_POSITION_X/Y` and `ABS_MT_TRACKING_ID` for
taps. The touch range is scaled to the display. A gesture that moves more than
40 units is ignored, so only taps activate a button or key. The menu has
Android, Alpine, and Help buttons. Any VOL, POWER, or touch input cancels the
boot timeout and hides the countdown.

## Alpine console

`post-fs-data.sh` only starts `bin/bootmenu`; the console runs in the same
process. Selecting Alpine forks a shell:

1. A pty is opened and its window size is set from the display size.
2. The child starts a new session, takes the pty as controlling terminal,
   unshares the mount namespace, mounts proc, sys, dev, and tmp, then
   `chroot`s to `/data/local/alpine` and execs `/bin/sh -l`.
3. The parent keeps DRM master, reads the pty, and renders a text grid with
   the same font and dumb buffers as the menu. ANSI cursor movement, erase,
   and scroll are handled; colors are ignored. With the keyboard open the
   grid is shown in the top 55% of the screen, scrolled to keep the cursor
   visible.
4. The on-screen keyboard is a US QWERTY table with a Ctrl/Alt/Esc/Tab and
   arrow row on top. Shift, Ctrl, and Alt are one-shot modifiers. Tapping a
   key writes the matching bytes to the pty; arrows send `ESC [ A/B/C/D`.
5. In the console, POWER writes Enter and a single VOL up/down press sends
   the up/down arrow. Tapping both volume keys together toggles the keyboard.
   Holding both for 700 ms kills the shell's process group and returns to
   the menu. Closing the pty does the same if the shell exits.

The menu checks `/data/local/alpine/bin/busybox`. Without it the Alpine entry is
red and POWER does nothing. The installer extracts the bundled minirootfs
there, and skips extraction when a rootfs already exists.

No PID or user namespace is available on this kernel, so Alpine sees the
Android process list. Mount, UTS, IPC, network, time, and cgroup namespaces
are not all used yet; only the mount namespace is unshared for now.

## SELinux

If SELinux is enforcing, `post-fs-data.sh` sets it permissive for the menu
session and restores enforcing afterwards. A failed restore is logged and
fixed by the next reboot.

## Vibrator

A selection change and a POWER press each write `150` to
`/sys/class/timed_output/vibrator/enable`.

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
| 0 | Android selected - continue boot |
| 2 | timeout - continue boot |
| 3 | no key input device - continue boot |
| 4 | unexpected error |

## Credits

- [AEmulator](https://github.com/uxazu/aemulator, GPL-3.0) - native ARM64
  guest engine (`module/src/aemu/`), userspace binder, and the guest service
  protocols used by the in-menu emulator.
- OneOS (github.com/fahadalijaved/OneOS, Apache-2.0) - reference for
  pre-zygote display work, evdev key scanning, permissive SELinux during
  the menu session, and the vibrator ack.
- KernelSU - module stages and magic mount.
- DejaVu fonts (Bitstream Vera license) for the embedded bitmap font.

# Soft / userspace reboot

KernelSU's soft reboot stops the framework, re-runs the module scripts, and
waits 35 s for `post-fs-data` before starting the services again. The menu
has to appear inside that window, and the display has to be taken away from
the stopped framework first.

## Detection

- `emulated-soft-reboot.sh` runs before `stop` and touches `.soft-reboot`.
  `post-fs-data.sh` reads and deletes it.
- Kernel uptime over 60 s is also treated as a soft reboot, because a cold
  boot reaches this stage within seconds of boot.

## Budget

`SOFT_TIMEOUT` (default 20 s) replaces `TIMEOUT` on a soft reboot.
`post-fs-data.sh` also runs the binary under `timeout -k 5 <SOFT_TIMEOUT+10>`
so a hung menu cannot hold the stage. Keep `SOFT_TIMEOUT` well below 35 s.

## Display takeover

KernelSU's `stop` stops SurfaceFlinger and the framework, but the vendor
composer (`vendor.hwcomposer-3`) keeps running and keeps DRM master, so the
menu cannot set a CRTC. `post-fs-data.sh` stops the composer, waits for the
service state to settle, and restarts it after the menu exits, including on
the exit trap path.

With master in hand, the menu:

1. Disables the CRTC. The composer's teardown can leave it enabled with no
   planes, and the DPU then only does a partial update that never brings the
   panel back.
2. Sets the CRTC with the menu buffer and the connector, which is a full
   modeset.
3. Flips between two dumb buffers every 30 ms while waiting for POWER.

Step 3 matters: the DPU counts TE interrupts and enters self refresh 50 ms
after the last commit. A hibernated CRTC rejects legacy page flips, so the
menu re-runs the full modeset when a flip returns `EINVAL`.

If `SETCRTC` keeps failing, DRM master is released so the framework can
start, and the fbdev path is tried.

## After the menu

The script exits, the composer is restarted, and KernelSU continues with the
normal service startup. The framework does its own modeset and the menu
frame is replaced.

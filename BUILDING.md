# Building the module from source

Builds on a Linux host. The output is a static aarch64 binary, so it needs no
runtime dependencies on the phone.

## Compile

```bash
aarch64-linux-gnu-gcc -static -Os -s \
    module/src/bootmenu.c -o module/bin/bootmenu
```

Any aarch64 toolchain that can link statically works.

## Render test on the host

No device needed. Writes a PPM of the menu at 1080x2340:

```bash
gcc -O2 module/src/bootmenu.c -o bootmenu-host
./bootmenu-host --test 1080x2340 out.ppm
```

## Regenerate the bitmap font (optional)

`module/src/font.h` is in the tree: 1bpp, 24 px cells, ASCII 32..126, from
DejaVuSansMono. To regenerate it (needs Pillow):

```bash
python3 build/gen_font.py
```

## Fetch the emulator engine

The File Manager entry boots images with a static aarch64 QEMU. Fetch the
pinned build once; it lands in `module/qemu/` and is included in the zip.

```bash
sh build/fetch_qemu.sh
```

## Assemble the flashable zip

```bash
bash build/build_module.sh
```

Sets the permissions KernelSU/Magisk expect, zips `module/` into
`download/OneUI9-BootMenu-v1.0.0-KernelSU.zip`, then checks the archive
(root layout, static aarch64 ELF, shell syntax, no placeholders).

`bash build/test_module_scripts.sh` runs the shell stages against mocked
binaries and a fake filesystem.

## Layout

```
module/                  module root (flashable zip root)
  module.prop            KernelSU/Magisk metadata
  customize.sh           installer (arch + device checks)
  post-fs-data.sh        runs pre-zygote, shows the menu
  emulated-soft-reboot.sh  marks the next post-fs-data run as a soft reboot
  service.sh             flushes run logs to /sdcard/boot.log
  boot-completed.sh      resets the failsafe, flushes the log
  action.sh              Action button in the manager app
  uninstall.sh           cleanup
  config                 TIMEOUT / texts / failsafe switch
  src/bootmenu.c         C program (DRM/fbdev render, menu, console, files)
  src/font.h             generated 1bpp bitmap font (see gen_font.py)
  bin/bootmenu           compiled static aarch64 binary
  emulator.sh            QEMU backend for the File Manager entry
  qemu/                  static aarch64 qemu-system-aarch64
  alpine/*.tar.gz        bundled Alpine minirootfs, extracted by customize.sh
  system/etc/bootmenu/   magic-mount overlay (marker only)
build/                   build and test scripts
docs/                    how it works, soft reboot
```

## Reference

The pre-zygote display, evdev key scan, temporary permissive SELinux, and
vibrator ack follow the OneOS project:
https://github.com/fahadalijaved/OneOS

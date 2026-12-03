# Android Boot Menu (KernelSU)

Shows a boot menu before zygote starts: Android, or an Alpine Linux console
on the same display. **VOL +/-** selects, **POWER** confirms.

```
        Android Boot Menu
      6.1.162-android14-11
      RAM 5197 / 7428 MB

          [ Android ]
          Alpine Linux
          [ Help ]

   VOL +/-  select     POWER  ok
   auto Android in 300 s
```

Tap a menu button to select it, or tap **Help** for the menu and console
controls. Any VOL, POWER, or touch input cancels the countdown.

Built for the Samsung Galaxy A56 (SM-A556E, OneUI 9 / Android 17). Runs from
KernelSU's `post-fs-data` stage, before zygote, SurfaceFlinger, or the boot
animation exist. `/system` is never written.

The installer extracts the bundled Alpine minirootfs to
`/data/local/alpine`. The console has an on-screen US QWERTY keyboard over
the bottom 45% of the screen; tap a key to type, and use the top row for
Ctrl, Alt, Esc, Tab, and the four arrows. **POWER** sends Enter, a single
**VOL+** or **VOL-** press sends the up or down arrow, tapping both together
shows or hides the keyboard, and holding both returns to the menu. If the
rootfs is missing, the Alpine entry is red and cannot be selected.

## Configuration

Edit `config` in this directory:

| Key | Default | Meaning |
| --- | --- | --- |
| `TIMEOUT` | `300` | seconds before the first menu boots Android (5..3600) |
| `SOFT_TIMEOUT` | `300` | menu timeout during a soft reboot; does not limit the console |
| `TITLE_TEXT` | `Android Boot Menu` | title |
| `FAILSAFE` | `1` | skip one boot after 3 boots in a row never completed |

## Log

`/sdcard/boot.log` holds the newest run. The Action button in the root
manager shows the config, the failsafe state, and the log tail.

## Remove

Disable or uninstall the module in the root manager. KernelSU safe mode
(volume down during early boot) bypasses all modules. The Alpine rootfs at
`/data/local/alpine` is user data and is kept.

## Source

Build steps and design notes are in the project repository, not on the
device.

## License

GPL-3.0. The native ARM64 engine in `src/aemu/` is derived from AEmulator,
also GPL-3.0.

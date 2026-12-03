# Android Boot Menu (KernelSU)

Shows a boot menu on the display before zygote starts: boot Android, or drop
into an Alpine Linux console on the same screen.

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

Built for the Samsung Galaxy A56 (SM-A556E, OneUI 9 / Android 17, firmware
`AP_A556EXXUIEZJ1`). Other KernelSU-rooted aarch64 Samsungs with OneUI 9
should work too.

## Install

1. Install `download/OneUI9-BootMenu-v1.0.0-KernelSU.zip` from the KernelSU
   app (Install from storage) and reboot.
2. Remove or disable the module to get a normal boot back. KernelSU safe
   mode (volume down during early boot) also bypasses all modules.

## Alpine

The installer extracts the bundled Alpine minirootfs to `/data/local/alpine`.
Select **Alpine Linux** to run a shell there. An on-screen US QWERTY keyboard
covers the bottom 45% of the screen; tap a key to type. TERM keys are in the
top row: Ctrl, Alt, Esc, Tab, and the four arrows.

In the console, **POWER** sends Enter and a single **VOL+** or **VOL-** press
sends the up or down arrow. Tap **VOL+** and **VOL-** together to show or hide
the keyboard. Hold both to return to the menu.

If the rootfs is missing, the Alpine entry is red and cannot be selected.

## Configure

Edit `config` in the installed module directory, or `module/config` before
building.

| Key | Default | Meaning |
| --- | --- | --- |
| `TIMEOUT` | `300` | seconds before the first menu boots Android (5..3600) |
| `SOFT_TIMEOUT` | `300` | menu timeout during a soft reboot; does not limit the console |
| `TITLE_TEXT` | `Android Boot Menu` | title |
| `FAILSAFE` | `1` | skip one boot after 3 boots in a row never completed |

## Docs

- [docs/how-it-works.md](docs/how-it-works.md) - boot stages, display
  takeover, input, logging, exit codes
- [docs/soft-reboot.md](docs/soft-reboot.md) - userspace reboot handling
- [BUILDING.md](BUILDING.md) - build, test, package

## Credits

See [docs/how-it-works.md](docs/how-it-works.md#credits).

## License

GPL-3.0. See [LICENSE](LICENSE). The native ARM64 engine under
`module/src/aemu/` is derived from
[AEmulator](https://github.com/uxazu/aemulator), also GPL-3.0.

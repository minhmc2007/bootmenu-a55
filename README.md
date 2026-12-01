# OneUI 9 Boot Menu (KernelSU)

Shows a menu on the display before zygote starts, then continues the boot.
Press **POWER** to continue, or wait for the timeout.

```
        OneUI 9 Boot Menu
              Success
   Press POWER button to continue booting process
   auto-continue in 300 s
```

Built for the Samsung Galaxy A56 (SM-A556E, OneUI 9 / Android 17, firmware
`AP_A556EXXUIEZJ1`). Other KernelSU-rooted aarch64 Samsungs with OneUI 9
should work too.

## Install

1. Install `download/OneUI9-BootMenu-v1.0.0-KernelSU.zip` from the KernelSU
   app (Install from storage) and reboot.
2. Remove or disable the module to get a normal boot back. KernelSU safe
   mode (volume down during early boot) also bypasses all modules.

## Configure

Edit `config` in the installed module directory, or `module/config` before
building.

| Key | Default | Meaning |
| --- | --- | --- |
| `TIMEOUT` | `300` | seconds before the boot continues (5..3600) |
| `SOFT_TIMEOUT` | `20` | timeout during a soft reboot, must stay under 35 s |
| `TITLE_TEXT` | `OneUI 9 Boot Menu` | title |
| `STATUS_TEXT` | `Success` | status line |
| `MESSAGE_TEXT` | `Press POWER button to continue booting process` | instruction |
| `FAILSAFE` | `1` | skip one boot after 3 boots in a row never completed |

## Docs

- [docs/how-it-works.md](docs/how-it-works.md) - boot stages, display
  takeover, input, logging, exit codes
- [docs/soft-reboot.md](docs/soft-reboot.md) - userspace reboot handling
- [BUILDING.md](BUILDING.md) - build, test, package

## Credits

See [docs/how-it-works.md](docs/how-it-works.md#credits).

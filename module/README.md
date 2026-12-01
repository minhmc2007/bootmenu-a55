# OneUI 9 Boot Menu (KernelSU)

Shows a menu before zygote starts, then continues the boot. Press **POWER**
to continue, or wait for the timeout.

```
        OneUI 9 Boot Menu
              Success
   Press POWER button to continue booting process
   auto-continue in 300 s
```

Built for the Samsung Galaxy A56 (SM-A556E, OneUI 9 / Android 17). Runs from
KernelSU's `post-fs-data` stage, before zygote, SurfaceFlinger, or the boot
animation exist. `/system` is never written.

## Configuration

Edit `config` in this directory:

| Key | Default | Meaning |
| --- | --- | --- |
| `TIMEOUT` | `300` | seconds before the boot continues (5..3600) |
| `SOFT_TIMEOUT` | `20` | timeout during a soft reboot, must stay under 35 s |
| `TITLE_TEXT` | `OneUI 9 Boot Menu` | title |
| `STATUS_TEXT` | `Success` | status line |
| `MESSAGE_TEXT` | `Press POWER button to continue booting process` | instruction |
| `FAILSAFE` | `1` | skip one boot after 3 boots in a row never completed |

## Log

`/sdcard/boot.log` holds the newest run. The Action button in the root
manager shows the config, the failsafe state, and the log tail.

## Remove

Disable or uninstall the module in the root manager. KernelSU safe mode
(volume down during early boot) bypasses all modules.

## Source

Build steps and design notes are in the project repository, not on the
device.

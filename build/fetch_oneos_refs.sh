#!/bin/bash
# Fetch OneOS session scripts and extract the relevant techniques:
# - getevent key reading / capability scanning (button mapping)
# - SELinux handling
# - zygote stop/start (boot control)
set -e
REF=d20f20e6ffd5f99774af2b4484fa14476564549c
BASE=https://raw.githubusercontent.com/fahadalijaved/OneOS/$REF/switcher/assets
curl -sS -o /tmp/oneos_switch.sh      "$BASE/oneos_switch.sh"
curl -sS -o /tmp/return_to_oneui.sh   "$BASE/return_to_oneui.sh"
curl -sS -o /tmp/guest_start.sh       "$BASE/guest_start.sh"
curl -sS -o /tmp/boot_status.sh       "$BASE/boot_status.sh"
ls -la /tmp/oneos_switch.sh /tmp/return_to_oneui.sh /tmp/guest_start.sh /tmp/boot_status.sh

echo "=== getevent usage (oneos_switch.sh) ==="
rg -n "getevent" /tmp/oneos_switch.sh | head -25
echo "=== getevent usage (return_to_oneui.sh) ==="
rg -n "getevent" /tmp/return_to_oneui.sh | head -10
echo "=== getevent usage (guest_start.sh) ==="
rg -n "getevent" /tmp/guest_start.sh | head -10
echo "=== setenforce (oneos_switch.sh) ==="
rg -n "setenforce" /tmp/oneos_switch.sh | head -10
echo "=== zygote control (oneos_switch.sh) ==="
rg -n "ctl\.(start|stop) zygote|ctl\.restart zygote" /tmp/oneos_switch.sh | head -10
echo "=== zygote control (return_to_oneui.sh) ==="
rg -n "ctl\.(start|stop) zygote|ctl\.restart zygote" /tmp/return_to_oneui.sh | head -10
echo "=== input events reading (raw mode) ==="
rg -n "evtest|/dev/input" /tmp/oneos_switch.sh | head -20

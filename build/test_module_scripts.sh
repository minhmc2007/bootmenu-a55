#!/bin/bash
# Mock-test the module scripts (service.sh flush, boot-completed.sh, post-fs-data.sh flow)
set -u
MOCK=/tmp/bootmenu_mock
rm -rf $MOCK
mkdir -p $MOCK/storage $MOCK/data_media $MOCK/mod/logs
ROOT=$(cd "$(dirname "$0")/.." && pwd)
MOD=$ROOT/module

# Test 1: service.sh replaces boot.log with the newest run log
cp $MOD/service.sh $MOCK/mod/service.sh
echo "12-01 09:00:00 stale line from an earlier boot" > $MOCK/mod/logs/boot-1000.log
echo "12-01 09:05:00 current line from boot menu" > $MOCK/mod/logs/boot-2000.log
echo "12-01 09:06:00 second current line" >> $MOCK/mod/logs/boot-2000.log
echo "12-01 08:00:00 old session line" > $MOCK/storage/boot.log

sed -e 's|/storage/emulated/0|'$MOCK'/storage|g' -e 's|/data/media/0|'$MOCK'/data_media|g' \
    $MOCK/mod/service.sh > $MOCK/mod/service_mock.sh
chmod +x $MOCK/mod/service_mock.sh
sh $MOCK/mod/service_mock.sh
sleep 2   # background subshell needs a moment

echo "=== Test 1: storage/boot.log ==="
cat $MOCK/storage/boot.log
echo "=== remaining run logs (expect none) ==="
ls $MOCK/mod/logs/ | sed 's/^/  /'
grep -q "current line from boot menu" $MOCK/storage/boot.log && echo "T1a PASS: newest run log flushed"
grep -q "second current line" $MOCK/storage/boot.log && echo "T1b PASS: full newest run log flushed"
grep -q "stale line" $MOCK/storage/boot.log && echo "T1c FAIL: older run log mixed in" || echo "T1c PASS: older run log dropped"
grep -q "old session" $MOCK/storage/boot.log && echo "T1d FAIL: previous boot.log kept" || echo "T1d PASS: previous boot.log replaced"
[ ! -f $MOCK/mod/logs/boot-1000.log ] && [ ! -f $MOCK/mod/logs/boot-2000.log ] && echo "T1e PASS: run logs cleaned up"

# Test 2: boot-completed.sh markers
cp $MOD/boot-completed.sh $MOCK/mod/boot-completed.sh
echo 3 > $MOCK/mod/.failcount
echo "12-01 09:10:00 pre" > $MOCK/mod/logs/boot-3000.log
sed -e 's|/storage/emulated/0|'$MOCK'/storage|g' -e 's|/data/media/0|'$MOCK'/data_media|g' \
    $MOCK/mod/boot-completed.sh > $MOCK/mod/bc_mock.sh
sh $MOCK/mod/bc_mock.sh
[ -f $MOCK/mod/.booted ] && echo "T2a PASS: .booted marker set"
[ "$(cat $MOCK/mod/.failcount)" = "0" ] && echo "T2b PASS: failcount reset"
grep -q "boot-completed" $MOCK/storage/boot.log 2>/dev/null && echo "T2c PASS: completion logged in flushed log"
grep -q "boot-3000" $MOCK/storage/boot.log && echo "T2d PASS: runlog flushed by boot-completed"

# Test 3: post-fs-data.sh flow with stub binary
cp $MOD/post-fs-data.sh $MOCK/mod/post-fs-data.sh
cp $MOD/config $MOCK/mod/config
# stub binary: pretend the POWER key was pressed (exit 0) and write args to the log
cat > $MOCK/mod/bin_dir_stub <<'EOF'
#!/bin/sh
echo "STUB binary called with: $*" >> "$STUB_LOG"
exit 0
EOF
chmod +x $MOCK/mod/bin_dir_stub
mkdir -p $MOCK/mod/bin
cp $MOCK/mod/bin_dir_stub $MOCK/mod/bin/bootmenu
sed -i "s|^log \"menu: POWER key received\"|log \"menu: POWER key received\"|" $MOCK/mod/post-fs-data.sh
sed -e 's|^BIN=.*|BIN="$MODDIR/bin/bootmenu"|' \
    -e 's|/dev/watchdog1|/dev/null|g' $MOCK/mod/post-fs-data.sh > $MOCK/mod/pfd_mock.sh
# force the soft-reboot path (KernelSU writes this marker before "stop")
touch $MOCK/mod/.soft-reboot
STUB_LOG=$MOCK/stub.log sh $MOCK/mod/pfd_mock.sh
RC=$?
echo "=== post-fs-data rc=$RC, runlog: ==="
cat $MOCK/mod/logs/boot-*.log | tail -8
[ $RC -eq 0 ] && echo "T3a PASS: post-fs-data exits 0 (never blocks boot on errors)"
grep -q "STUB binary called with: --timeout 20 --soft" $MOCK/stub.log && echo "T3b PASS: soft reboot uses short timeout and --soft"
grep -q "mode: soft/userspace reboot" $MOCK/mod/logs/boot-*.log && echo "T3f PASS: soft reboot logged"
[ ! -f $MOCK/mod/.soft-reboot ] && echo "T3g PASS: soft reboot marker consumed"
grep -q "menu: POWER key received" $MOCK/mod/logs/boot-*.log && echo "T3c PASS: rc=0 handled as power press"
grep -q "post-fs-data done" $MOCK/mod/logs/boot-*.log && echo "T3d PASS: handoff logged"
grep -q "failsafe: boot attempt" $MOCK/mod/logs/boot-*.log && echo "T3e PASS: failsafe armed"
grep -q "watchdog: petting" $MOCK/mod/logs/boot-*.log && echo "T3h PASS: soft reboot pets the softdog"
grep -q "watchdog: stopped petting" $MOCK/mod/logs/boot-*.log && echo "T3i PASS: softdog petting stopped after the menu"

# Test 4: failsafe skip after 3 failures
rm -rf $MOCK/mod/logs $MOCK/mod/.failcount $MOCK/mod/.booted
mkdir -p $MOCK/mod/logs
: > $MOCK/stub.log
echo 3 > $MOCK/mod/.failcount
sh $MOCK/mod/pfd_mock.sh
RC=$?
[ $RC -eq 0 ] && echo "T4a PASS: failsafe boot exits 0"
grep -q "FAILSAFE: 3 boots" $MOCK/mod/logs/boot-*.log && echo "T4b PASS: menu skipped, logged"
grep -q "STUB binary" $MOCK/stub.log && echo "T4c FAIL: binary still ran" || echo "T4c PASS: binary not called"
echo "=== ALL MOCK TESTS DONE ==="

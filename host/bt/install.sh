#!/bin/sh
# before XNU starts, on the snapshot in RAM only: install btpty and point bluetoothd at its pseudo-terminal
set -e
D=$1; DM="/dm/ld-linux-aarch64.so.1 --library-path /dm /dm/dmsetup"; V=/mnt/app
case $D in */iosroot) ;; *) echo "bt-in: only the RAM copy"; exit 1;; esac
chmod 755 /tmp/hfsreplay; /tmp/hfsreplay "$D"
a=$(dd if="$D" bs=1 skip=1030 count=1 2>/dev/null | od -An -tu1 | tr -d ' ')
printf "\\$(printf '%03o' $((a | 1)))" | dd of="$D" bs=1 seek=1030 conv=notrunc 2>/dev/null
DM_DISABLE_UDEV=1 $DM create appvol --noudevsync --table "0 33554432 linear $D 0"
modprobe -q hfsplus; modprobe -q nls_utf8
mkdir -p $V; mount -t hfsplus -o rw,force /dev/mapper/appvol $V
grep -q " $V hfsplus rw" /proc/mounts
mkdir -p $V/usr/local/bin
cp /tmp/btpty $V/usr/local/bin/btpty; chmod 755 $V/usr/local/bin/btpty
P=$V/System/Library/LaunchDaemons
cp /tmp/local.btpty.plist $P/local.btpty.plist; chmod 644 $P/local.btpty.plist
cat /tmp/com.apple.bluetoothd.plist > $P/com.apple.bluetoothd.plist
cat /tmp/com.apple.BlueTool.plist > $P/com.apple.BlueTool.plist
Q=$V/private/var/mobile/Library/Preferences; mkdir -p $Q; cp /tmp/com.apple.MobileBluetooth.debug.plist $Q/; chown 501:501 $Q/com.apple.MobileBluetooth.debug.plist; chmod 600 $Q/com.apple.MobileBluetooth.debug.plist
X=$V/usr/sbin/bluetoothd
b=$(dd if=$X bs=1 skip=2564148 count=4 2>/dev/null | od -An -tx1 | tr -d " "); [ "$b" = ff8304d1 ] || { echo "bt-in: bluetoothd not as expected: $b $(ls -l $X)"; exit 1; }
. /tmp/bt.dd; echo "bt-in: BlueTool step skipped"
for d in $V/Library/Database $V/private/var/mobile/Library/MobileBluetooth; do mkdir -p $d; chown 501:501 $d; chmod 755 $d; done
chown 0:0 $V/usr/local/bin/btpty $P/local.btpty.plist
sync; umount $V; DM_DISABLE_UDEV=1 $DM remove --noudevsync appvol; sync
echo "bt-in ok"

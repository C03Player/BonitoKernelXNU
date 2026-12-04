#!/bin/sh
# va-in.sh (XNU_PRESTART, the RAM copy only): switch Apple's VirtualAudio plug-in back on and install ours (docs/AUDIO.md).
# Needs /tmp/hfsreplay, and /tmp/sweetaudio.tar for our plug-in. A UID in /tmp/sweetuid changes the device's UID.
set -e
D=$1; DM="/dm/ld-linux-aarch64.so.1 --library-path /dm /dm/dmsetup"; V=/mnt/app
case $D in */iosroot) ;; *) echo "va-in: only the RAM copy"; exit 1;; esac
chmod 755 /tmp/hfsreplay; /tmp/hfsreplay "$D"
a=$(dd if="$D" bs=1 skip=1030 count=1 2>/dev/null | od -An -tu1 | tr -d ' ')
printf "\\$(printf '%03o' $((a | 1)))" | dd of="$D" bs=1 seek=1030 conv=notrunc 2>/dev/null
modprobe -q hfsplus; modprobe -q nls_utf8
DM_DISABLE_UDEV=1 $DM create appvol --noudevsync --table "0 33554432 linear $D 0"
mkdir -p $V; mount -t hfsplus -o rw,force /dev/mapper/appvol $V
grep -q " $V hfsplus rw" /proc/mounts
P=$V/Library/Audio/Plug-Ins
[ -d $P/HAL.disabled/VirtualAudio.plugin ] && mkdir -p $P/HAL && mv $P/HAL.disabled/VirtualAudio.plugin $P/HAL/
if [ -f /tmp/sweetaudio.tar ]; then
	rm -rf $P/HAL/SweetAudio.driver; tar -xf /tmp/sweetaudio.tar -C $P/HAL; chown -R 0:0 $P/HAL/SweetAudio.driver; chmod -R go-w $P/HAL/SweetAudio.driver
	[ -f /tmp/sweetuid ] && sed -i "s|<key>SweetUID</key><string>[^<]*</string>|<key>SweetUID</key><string>$(cat /tmp/sweetuid)</string>|" $P/HAL/SweetAudio.driver/Info.plist
fi
# debugging only: /tmp/mediaserverd.plist replaces the launch daemon (e.g. to turn on debug logging)
[ -f /tmp/mediaserverd.plist ] && cat /tmp/mediaserverd.plist > $V/System/Library/LaunchDaemons/com.apple.mediaserverd.plist
# debugging only: /tmp/VirtualAudio replaces the plug-in's program (re-signed; e.g. with its debug log lines made to be kept)
[ -f /tmp/VirtualAudio ] && cat /tmp/VirtualAudio > $P/HAL/VirtualAudio.plugin/VirtualAudio
ls $P/HAL
sync; umount $V; DM_DISABLE_UDEV=1 $DM remove --noudevsync appvol; sync
echo "va-in ok"

#!/bin/sh
# The hosted iOS started by the phone itself, from slot B (docs/STANDALONE.md): host/standalone.sh build|flash|arm|disarm [KERNEL]
#   build [KERNEL]  the image work/host/linux-standalone.img: iOS on the saved changes, no timed reboot (nothing is sent to the phone)
#   flash           that image to boot_b (replaces what slot B holds; slot A is never touched)
#   arm             slot B active, then reboot: the phone starts iOS by itself. The bootloader allows 3 starts per arm (it counts
#                   them down since nothing marks the slot good: that mark is in the partition table, which is never written)
#   disarm          slot A active again
# flash, arm and disarm need the phone in fastboot (volume down + power).
set -e
cd "$(dirname "$0")/.."
IMG=work/host/linux-standalone.img
case "$1" in
build)
	K=${2:-work/host/kernel.next}
	[ -s "$K" ] || { echo "no kernel at $K"; exit 1; }
	HOSTED_KERNEL=$K host/mkboot.sh $IMG "xnuauto xnusave reboot=0" > /dev/null
	[ "$(stat -c %s $IMG)" -le 67108864 ] || { echo "$IMG is larger than the boot partition"; exit 1; }
	ls -l $IMG ;;
flash)
	[ -s $IMG ] || { echo "build it first"; exit 1; }
	fastboot flash boot_b $IMG ;;
arm)
	fastboot set_active b
	fastboot reboot ;;
disarm)
	fastboot set_active a ;;
*)
	sed -n '2,9p' "$0"; exit 2 ;;
esac

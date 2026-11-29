#!/bin/sh
# rearm.sh: give slot B of the Pixel 3a XL its 3 starts again, and start it (macOS, Linux).    rearm.sh off: back to slot A
# Needs Google's platform-tools ("fastboot"), on the PATH or next to this file. Writes nothing itself: it asks the phone's bootloader
# ("fastboot set_active"). Put the phone in fastboot first: off or restarting, hold Volume Down + Power.
cd "$(dirname "$0")"
F=./fastboot; [ -x "$F" ] || F=fastboot
command -v "$F" > /dev/null || { echo "fastboot not found: put Google's platform-tools next to this file or on the PATH"; exit 1; }
echo "waiting for the phone in fastboot (Ctrl+C to stop)..."
P=$("$F" getvar product 2>&1)
case "$P" in
*"product: bonito"*) ;;
*) echo "this is not a Pixel 3a XL, nothing done:"; echo "$P"; exit 1 ;;
esac
if [ "$1" = off ]; then
	"$F" set_active a && echo "slot A is active again" || exit 1
else
	"$F" set_active b || exit 1
	"$F" reboot && echo "done: slot B starts now, 3 starts in all (this is the first)"
fi

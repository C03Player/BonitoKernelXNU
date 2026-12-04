#!/bin/sh
# bundle.sh: what the phone's Linux needs on top of the boot image to try the speakers (docs/AUDIO.md): the kernel's sound modules (left out
# of the image for size), ALSA's tools from Debian packages unpacked under AUDIO/root, and the audio processor's firmware from the phone's
# own vendor image, and Global_cal.acdb (lineage-device-bonito, acdbdata/OEM/sdm670-intcodec-b4-snd-card), in AUDIO/fw (local only). Result: work/host/audio.tgz, to unpack at / on the phone.
set -e
cd "$(dirname "$0")/../.."
A=${AUDIO:-/usb/work/audio}
S=$A/stage
rm -rf "$S" "$A/mods"
make -s -C "${SRC:-/usb/work/linux/src}" O="${KOUT:-/usb/work/linux/out}" ARCH=arm64 INSTALL_MOD_PATH="$A/mods" INSTALL_MOD_STRIP=1 modules_install >/dev/null
V=$(ls "$A/mods/lib/modules")
M=$A/mods/lib/modules/$V
for d in drivers/media/usb drivers/media/pci drivers/media/dvb-frontends drivers/media/tuners drivers/infiniband drivers/net/ethernet drivers/staging fs/xfs fs/btrfs fs/nfs fs/smb; do rm -rf "$M/kernel/$d"; done
depmod -b "$A/mods" "$V"
mkdir -p "$S/lib/modules/$V/kernel" "$S/lib/firmware/qcom/sdm670/sargo" "$S/bin" "$S/lib/aarch64-linux-gnu" "$S/usr/share"
cp -a "$M/kernel/sound" "$S/lib/modules/$V/kernel/"
cp "$M"/modules.* "$S/lib/modules/$V/"
cp "$A/fw/adsp.mbn" "$A/fw/adspr.jsn" "$A/fw/adspua.jsn" "$A/fw/Global_cal.acdb" "$S/lib/firmware/qcom/sdm670/sargo/"
cp "$A/root/usr/bin/aplay" "$A/root/usr/bin/amixer" "$A/root/usr/bin/speaker-test" "$S/bin/"
cp -a "$A"/root/usr/lib/aarch64-linux-gnu/*.so* "$S/lib/aarch64-linux-gnu/"
for l in libc.so.6 libm.so.6; do cp -L "/lib/aarch64-linux-gnu/$l" "$S/lib/aarch64-linux-gnu/"; done
cp -L /lib/ld-linux-aarch64.so.1 "$S/lib/"
cp -a "$A/root/usr/share/alsa" "$S/usr/share/"
tar -C "$S" -czf work/host/audio.tgz .
ls -l work/host/audio.tgz

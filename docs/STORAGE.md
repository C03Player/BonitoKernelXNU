# Storage (hosted)

The iOS volume is the direct port's HFS+ volume (16 GiB) at the start of the `userdata` partition (about 50 GiB). The direct port mounted
it read-write; the hosted system never writes it. `xnu-run` gives XNU a device-mapper stack:

    partition (iosbase, read-only) -> iosroot: snapshot in RAM, holds the patches to iOS's code (docs/IOS-PATCHES.md)
                                   -> iossaved: persistent snapshot in the save area

- `host/boot-ios.sh` saves changes (boot-arg `xnusave`). `SAVE=0 host/boot-ios.sh` writes nothing to the phone, as `xnu-run` alone does;
  `SAVE=reset` throws the saved changes away.
- The save area is 8 GiB starting 20 GiB into the partition: behind the volume, clear of the last 4 MiB that the direct port's log uses.
  `xnu-save check` refuses if the volume or the partition does not leave that room.
- The area's first MiB holds a mark with a hash of the volume's header. If the direct port (or anything else) writes the volume, the saved
  changes no longer fit it: they are then neither used nor added to until `SAVE=reset`.
- Linux writes its cache out every 3 seconds. A forced power-off can lose the last moments, and write ordering is not kept as a real disk
  would keep it: if iOS stops booting from the saved changes, `SAVE=reset`.
- When the area fills up, the snapshot stops working; `xnu-run` prints how much is used (a first boot used about 100 MiB).

Verified 2026-11-27: Light appearance set in Settings was still set after a reboot without `sync`; `SAVE=reset` brought back the stored
Dark setting; the volume header's hash was the same on every boot. Not verified: whether the keychain (Wi-Fi passwords) can be read back
after a reboot (the key store is a software stand-in), long use, a full save area.

## Backing up the saved changes (2026-11-28)

The persistent snapshot's store starts 1 MiB into the save area: header chunk, then areas of 256 exceptions (16 bytes: old and new chunk,
4 KiB chunks) each followed by its 256 data chunks; the highest new chunk gives how much is used. A backup is the area's first MiB plus that
many chunks, taken with nothing mapped (a test boot, no `xnuauto`), gzipped to the PC and compared by SHA-256:
`dd bs=1M skip=20480 count=1` and `dd bs=4096 skip=5243136 count=CHUNKS` of the partition. Restoring is writing the same two ranges back
(not tried). Backups hold the user's data: keep them in `backup/` (ignored by git).

Before the stock apps and the camera app went into the saved changes (`host/stores/stockapps.sh /dev/mapper/iossaved`, on the user's
request), the same run was rehearsed on a RAM snapshot over `iossaved`.

## Shut down and restart from iOS

`host/initramfs/xnu-halt` follows the kernel log: iOS's shut down powers the phone off, its restart goes to the bootloader. Without it
the phone stayed on with Linux unresponsive (seen 2026-11-27). Tested 2026-11-27 with the phone on USB: it left USB 19 s after
the slider (iOS had unmounted its disk), then appeared again 20 s later, apparently because it is powered: the bootloader starts slot A
(the recovery), whose timer goes to the bootloader. Not tested unplugged. Restart was not tested.

On the user's own boot an XNU panic (the startup crash seen in tests had a cause, since fixed: docs/PORT-HOSTED.md) now sends the
phone to the bootloader after 30 s, so that it can be booted again (checked with the script on the PC, not by a crash on the phone).

## Adding files to the iOS disk (tests, 2026-11-28)

Before XNU starts (`XNU_PRESTART=script xnu-run`, or after a failed start, on the existing `/dev/mapper/iosroot`):

1. `hfsreplay /dev/mapper/iosroot` (host/hfsreplay.c): the volume's journal holds changes that Linux would ignore.
2. Set bit 8 of the volume header's attributes (byte 1030, "cleanly unmounted"), or Linux mounts it read-only.
3. Mount a 33554432-sector dm linear of it with `-t hfsplus -o rw,force`, copy, unmount, remove the mapping.

Tried in the snapshot in RAM only: Zebra 1.1.37 and Sileo 2.5.1 copied to /Applications (their app list database removed so iOS rebuilds
it) both appeared; Zebra opens in its demo mode (no right to install: no package tools), Sileo aborts for a missing libzstd. After the
copy, `xnu.ko` could not get its memory until `XNU_RAM=1216`. Not tried on the saved changes.

Package tools (2026-11-28, test copy in RAM only): the Procursus rootless bootstrap (`bootstrap-iphoneos-arm64.tar.zst`, suite 1900)
unpacked to `/private/var/jb` the same way, plus a RunAtLoad job in `/System/Library/xpc/launchd.plist` to run `prep_bootstrap.sh`,
`dpkg -i` and `uicache`. **The job never ran**: no `exec dash`, and a `sweettrace=var/jb,xpc/launchd` boot showed only launchd opening
the plist once, nothing under `/var/jb`. No hosted log shows the direct port's `dropbear` job starting either (not verified another way).
Next: log failed posix_spawn calls in the hosted kernel. `/private/var/jb` and the apps are not on the saved changes.

## 2026-11-29: 44 GiB volume, 34 GiB save area

The save area now starts 16 GiB into the partition and takes the rest of it (`host/initramfs/xnu-save`); the existing store was copied
there from 20 GiB with `dd` and compared (persistent dm snapshot stores can be moved and given a longer device). The hosted volume was
grown to 44 GiB (28 GiB free) with `bonito/userland/hfsgrow`: XNU's own resize (`HFSIOC_RESIZE_VOLUME`) run once as a launchd job, in
the saved changes only; the direct port's volume underneath keeps its 16 GiB. Mounting the saved volume from Linux must use the size in
the volume header, not 33554432 sectors. The saved changes can hold 33.9 GiB of changes in all; if they fill up, they are lost whole.
An image built before this uses the old area and must not be booted.

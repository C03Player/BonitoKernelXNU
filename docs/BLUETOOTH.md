# Bluetooth in the hosted iOS

Status 2026-12-03, on a test boot (nothing saved): Settings > Bluetooth switches on and the chip scans (classic inquiry every 5 s, LE
reports arrive). Not tried: pairing, any device, audio. Not yet part of a normal boot.

Path: bluetoothd (iOS) -> two named pipes -> `bonito/userland/btpty` -> TCP over en0 -> `host/btbridge.c` (Linux) -> `hci0` (WCN3990,
HCI user channel).

What it needs:
- Linux: `qca/crbtfw21.tlv` and `qca/crnv21.bin` (linux-firmware; `BTFW=DIR host/mkboot.sh`, local only). `btscan` checks the chip alone.
- Device tree: `/arm-io/bluetooth` with `local-mac-address` (`XNU_BT=1 xnu-run`).
- bluetoothd's launch job: `BT_HCI_TRANSPORT=VIRT:VIRT:/private/var/tmp/bt` (its "virtual controller" driver; it writes `bt-in`, reads
  `bt-out`). Its POSIX serial driver wants a kernel control socket, not a tty.
- bluetoothd patched so that the BlueTool step (Broadcom firmware loading) reports success; the page's CodeDirectory hash is rewritten too,
  or the page is marked invalid and the stack fails (`host/bt/prepare.py`).
- `/Library/Database` and `/private/var/mobile/Library/MobileBluetooth`, owned by mobile.
- Made up by `host/btbridge.c`: erroneous data reporting (commands 0c5a/0c5b and its feature bits); LE command 204a (the Qualcomm chip
  then refuses the older LE commands); every Broadcom vendor command (success, its first byte echoed, zeros). So antenna, coexistence and
  audio routing settings reach nothing.

Test boot as used (en0 wired, so not together with the Wi-Fi stand-in yet: `XNU_WIFI=`): upload `hfsreplay`, `btpty` (CI workflow
`persona-stress`), `bonito/userland/btpty/local.btpty.plist` and prepare.py's files to /tmp, start `btbridge`, then
`XNU_BT=1 XNU_WIFI= XNU_BOOTARGS=wlan.debug.generate-mac XNU_PRESTART=/tmp/bt-in.sh xnu-run && xnu-net` with `host/bt/install.sh` as
`/tmp/bt-in.sh` (it writes the RAM copy only).

Looking at it: bluetoothd's own messages are in iOS's unified log (`host/tracev3.py`). Do not read or print names of nearby devices.

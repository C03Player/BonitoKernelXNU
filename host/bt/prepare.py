#!/usr/bin/env python3
"""prepare.py BLUETOOTHD BLUETOOTHD_PLIST BLUETOOL_PLIST OUTDIR: what host/bt/install.sh needs in /tmp, made from this iOS's own files
(docs/BLUETOOTH.md). bt.dd patches bluetoothd's "run BlueTool" function (iOS 16.7, iPhone10,3) to report success, and its page's code hash."""
import hashlib, os, plistlib, struct, sys

AT, WAS, NOW = 2564148, bytes.fromhex('ff8304d1e9230c6d'), struct.pack('<II', 0x52800000, 0xd65f03c0)	# mov w0, #0; ret
binary, daemon, tool, out = sys.argv[1:]
d = open(binary, 'rb').read()
assert d[AT:AT + 8] == WAS, 'not the bluetoothd this was written for'
new = d[:AT] + NOW + d[AT + 8:]
writes = [(AT, NOW)]
p = 32
for _ in range(struct.unpack_from('<I', d, 16)[0]):
    cmd, size = struct.unpack_from('<II', d, p)
    if cmd == 0x1d:
        sig = struct.unpack_from('<I', d, p + 8)[0]
    p += size
for i in range(struct.unpack_from('>I', d, sig + 8)[0]):
    b = sig + struct.unpack_from('>II', d, sig + 12 + 8 * i)[1]
    if struct.unpack_from('>I', d, b)[0] != 0xfade0c02:	# a CodeDirectory
        continue
    hashes, limit = struct.unpack_from('>I', d, b + 16)[0], struct.unpack_from('>I', d, b + 32)[0]
    length, kind, _, shift = struct.unpack_from('>4B', d, b + 36)
    page = AT >> shift
    span = slice(page << shift, min((page + 1) << shift, limit))
    h = lambda x: (hashlib.sha1 if kind == 1 else hashlib.sha256)(x).digest()[:length]
    at = b + hashes + page * length
    assert h(d[span]) == d[at:at + length], 'code hash does not match the file'
    writes.append((at, h(new[span])))
os.makedirs(out, exist_ok=True)
with open(os.path.join(out, 'bt.dd'), 'w') as f:
    for at, b in writes:
        f.write("printf '%s' | dd of=$X bs=1 seek=%d conv=notrunc 2>/dev/null\n" % (''.join('\\%03o' % x for x in b), at))
job = plistlib.load(open(daemon, 'rb'))
job.update(UserName='mobile', RunAtLoad=True, EnvironmentVariables={'BT_HCI_TRANSPORT': 'VIRT:VIRT:/private/var/tmp/bt'})
plistlib.dump(job, open(os.path.join(out, 'com.apple.bluetoothd.plist'), 'wb'), fmt=plistlib.FMT_BINARY)
job = plistlib.load(open(tool, 'rb'))
job['EnvironmentVariables'] = {'BT_HCI_TRANSPORT': 'H4:POSIX:/dev/cu.bluetooth'}
plistlib.dump(job, open(os.path.join(out, 'com.apple.BlueTool.plist'), 'wb'), fmt=plistlib.FMT_BINARY)
plistlib.dump({}, open(os.path.join(out, 'com.apple.MobileBluetooth.debug.plist'), 'wb'), fmt=plistlib.FMT_BINARY)

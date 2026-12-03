#!/usr/bin/env python3
"""prepare.py BLUETOOTHD BLUETOOTHD_PLIST BLUETOOL_PLIST OUTDIR: what host/bt/install.sh needs in /tmp, made from this iOS's own files
(docs/BLUETOOTH.md). bt.dd patches bluetoothd's "run BlueTool" function (iOS 16.7, iPhone10,3) to report success, and its page's code hash."""
import hashlib, os, plistlib, struct, sys

PATCHES = [	# (file offset, bytes there, bytes put there)
    (0x272034, 'ff8304d1e9230c6d', struct.pack('<II', 0x52800000, 0xd65f03c0)),	# "run BlueTool": mov w0, #0; ret
    # the PAN (network sharing) connect that fails at once on this chip's stack: reported as under way (mov x19, xzr; b <return>). Its failure
    # made Settings put up "unsuccessful" before pairing had begun, and then ignore the pairing code (docs/BLUETOOTH.md)
    (0x48f074, 'f30300aa20010034', struct.pack('<II', 0xaa1f03f3, 0x14000009)),
]

binary, daemon, tool, out = sys.argv[1:]
d = open(binary, 'rb').read()
new = bytearray(d)
for at, was, now in PATCHES:
    assert d[at:at + 8] == bytes.fromhex(was), 'not the bluetoothd this was written for (offset 0x%x: %s)' % (at, d[at:at + 8].hex())
    new[at:at + 8] = now
writes = [(at, now) for at, _, now in PATCHES]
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
    h = lambda x: (hashlib.sha1 if kind == 1 else hashlib.sha256)(x).digest()[:length]
    for page in sorted({at >> shift for at, _, _ in PATCHES}):
        span = slice(page << shift, min((page + 1) << shift, limit))
        at = b + hashes + page * length
        assert h(d[span]) == d[at:at + length], 'code hash does not match the file'
        writes.append((at, h(bytes(new[span]))))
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

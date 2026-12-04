#!/usr/bin/env python3
"""vadebug.py VirtualAudio DISASSEMBLY OUT: debugging aid for the RAM copy only (docs/AUDIO.md). VirtualAudio of iOS 16.7, iPhone10,3;
DISASSEMBLY is `llvm-objdump --macho -d VirtualAudio`. Writes OUT.bin: every log call enabled and made at the default level, so that
iOS keeps the line, RoutingManager's verbosity tests removed, the changed pages' code hashes redone."""
import hashlib, re, struct, sys
binary, asm, out = sys.argv[1:]
d = open(binary, 'rb').read(); new = bytearray(d)
assert d[:4] == bytes.fromhex('cffaedfe')
L = open(asm, errors='replace').read().split('\n')
ret1 = struct.pack('<II', 0x52800020, 0xd65f03c0)
new[0x240e8:0x240f0] = ret1		# the plug-in's own scope filter
new[0x496f48:0x496f50] = ret1		# os_log_type_enabled
n = 0
for i, l in enumerate(L):
    if not re.search(r'\tbl\t0x496ad4 ', l): continue
    for j in range(i - 1, i - 14, -1):
        m = re.match(r'\s+([0-9a-f]+):\s.*\tmov\tw2, #(\d+)', L[j])
        if m:
            if m[2] in ('1', '2'):
                at = int(m[1], 16); assert struct.unpack_from('<I', d, at)[0] == 0x52800002 | int(m[2]) << 5
                struct.pack_into('<I', new, at, 0x52800002); n += 1
            break
        if re.search(r'\tbl\t', L[j]): break
print('debug/info calls made default:', n)
# the per-scope verbosity test in front of the chattiest lines (ldr w,[scope,#8]; cmp w,#N; b.lt skip)
m = 0
for i in range(len(L) - 2):
    a = re.match(r'\s+[0-9a-f]+:\s.*\tldr\t(w\d+), \[x\d+, #8\]$', L[i])
    if not a or not re.search(r'\tcmp\t%s, #[2-9]$' % a[1], L[i + 1]): continue
    b = re.match(r'\s+([0-9a-f]+):\s.*\tb\.lt\t', L[i + 2])
    after = '\n'.join(L[i + 3:i + 16])
    if b and 'literal pool for: "RoutingManager.cpp"' in '\n'.join(L[i + 3:i + 45]) and '__os_log_default' in after and 'bl\t0x496f48' in after: struct.pack_into('<I', new, int(b[1], 16), 0xd503201f); m += 1
print('verbosity tests removed:', m)
p = 32
for _ in range(struct.unpack_from('<I', d, 16)[0]):
    cmd, size = struct.unpack_from('<II', d, p)
    if cmd == 0x1d: sig = struct.unpack_from('<I', d, p + 8)[0]
    p += size
changed = [k for k in range(0, len(d), 4) if d[k:k+4] != new[k:k+4]]
writes = {k: bytes(new[k:k+4]) for k in changed}
for i in range(struct.unpack_from('>I', d, sig + 8)[0]):
    b = sig + struct.unpack_from('>II', d, sig + 12 + 8 * i)[1]
    if struct.unpack_from('>I', d, b)[0] != 0xfade0c02: continue
    hashes, limit = struct.unpack_from('>I', d, b + 16)[0], struct.unpack_from('>I', d, b + 32)[0]
    length, kind, _, shift = struct.unpack_from('>4B', d, b + 36)
    h = lambda x: (hashlib.sha1 if kind == 1 else hashlib.sha256)(x).digest()[:length]
    for page in sorted({k >> shift for k in changed}):
        span = slice(page << shift, min((page + 1) << shift, limit))
        at = b + hashes + page * length
        assert h(d[span]) == d[at:at + length]
        writes[at] = h(bytes(new[span]))
final = bytearray(d)
for at, v in writes.items(): final[at:at+len(v)] = v
open(out + '.bin', 'wb').write(final)
print(len(changed), 'words,', len(writes), 'writes,', len(final), 'bytes')

# MT Framework ARC v7 repacker (the collection's nativeDX11x64\arc\pc\*.arc).
#   arcpack.py <in.arc> <out.arc> [replace:<name>=<file>]... [add:<name>=<file>:<typeHex>]... [copy:<newname>=<existing name>]...
# Entries: name[64], u32 type hash, u32 compressed size, u32 (decompressed size | 0x40000000), u32 offset.
import struct, sys, zlib

def read(path):
    d = open(path, 'rb').read()
    assert d[:4] == b'ARC\0'
    ver, n = struct.unpack_from('<HH', d, 4)
    ents = []
    for i in range(n):
        base = 8 + i * 80
        name = d[base:base + 64].split(b'\0')[0].decode('ascii')
        typ, cs, ds, off = struct.unpack_from('<IIII', d, base + 64)
        ents.append(dict(name=name, type=typ, flags=ds & 0xFF000000, size=ds & 0xFFFFFF, comp=d[off:off + cs]))
    first = min(struct.unpack_from('<I', d, 8 + i * 80 + 76)[0] for i in range(n))
    return ver, ents, first

def write(path, ver, ents, first):
    n = len(ents)
    hdr_end = 8 + n * 80
    off = max(first, (hdr_end + 0x7FFF) // 0x8000 * 0x8000 if first % 0x8000 == 0 else hdr_end)
    out = bytearray(off)
    out[:8] = b'ARC\0' + struct.pack('<HH', ver, n)
    for i, e in enumerate(ents):
        base = 8 + i * 80
        nm = e['name'].encode('ascii')
        out[base:base + 64] = nm + b'\0' * (64 - len(nm))
        struct.pack_into('<IIII', out, base + 64, e['type'], len(e['comp']), e['size'] | e['flags'], len(out))
        out += e['comp']
    open(path, 'wb').write(out)

if __name__ == '__main__':
    ver, ents, first = read(sys.argv[1])
    byname = {e['name']: e for e in ents}
    for a in sys.argv[3:]:
        kind, rest = a.split(':', 1)
        if kind == 'replace':
            name, f = rest.split('=', 1)
            raw = open(f, 'rb').read()
            byname[name]['comp'] = zlib.compress(raw, 9); byname[name]['size'] = len(raw)
        elif kind == 'copy':
            new, old = rest.split('=', 1)
            e = dict(byname[old]); e['name'] = new
            ents.append(e); byname[new] = e
    write(sys.argv[2], ver, ents, first)
    print('entries', len(ents), 'first data offset', hex(first))

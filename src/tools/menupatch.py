"""menu.arc as a patch (2026-12-19, capcom-audit fix 2): the installers no longer ship the game's menu archive.

The 8-tile Select Game menu used to ship as a whole menu.arc (9 MB of the game's own data + a copy of the MvC2 box art).
Now the installer gets a small patch and makes the new menu.arc on the player's PC from their own menu.arc:
  - ui\\1_menu\\13_gameSelect\\game_select_8: the 8-tile layout (carousel8.py's output). Shipped as a delta against the
    player's own game_select_2 (copies of its byte ranges + the bytes carousel8 wrote: new indices, positions, names);
    the installer stores it uncompressed (zlib "stored" blocks).
  - ui\\1_menu\\13_gameSelect\\tex\\gSel_Jacket20_BM: the Party tile's box art, our own picture (partytile.py),
    shipped zlib-compressed as it goes into the archive.
Every other entry is the player's own, copied as it is. The layout of the file is arcpack.write()'s.

  menupatch.py make <orig menu.arc> <8-tile menu.arc> <tile.tex> <out.patch>
      (the 8-tile archive: build\\menu.arc, from carousel8.py + arcpack.py + menuarc_dual.py; only its game_select_8 is used)
  menupatch.py apply <orig menu.arc> <patch> <out menu.arc>      the installer's job (reference for src\\installer\\menupatch.h)
  menupatch.py check <orig menu.arc> <8-tile menu.arc> <tile.tex> <patch>   apply + compare every entry (unpacked)

Patch file "MVC2MNP2" (MNP1 + the old Party menu's size and crc, 2026-12-20):
  u32 size of the original menu.arc, u32 crc32 of it (a different file = an updated game: the installer skips the menu)
  u32 size, u32 crc32 of the 8-tile menu.arc the installers shipped whole before 2026-12-19 (the <8-tile> argument):
      a player who has that as menu.arc gets the patch applied to it, entries it already has replaced in place
  u32 entries to add, each:
    u16 + name, u16 + name of the entry to insert it after ("" = at the end), u32 type, u32 flags (0x40000000 ...),
    u32 unpacked size, u8 kind:
      0 = packed as is: u32 n + n bytes (the zlib stream as it goes into the archive)
      1 = delta: u16 + source entry name, u32 crc32 of the source entry unpacked, u32 ops, each:
          u8 0 = copy: u32 offset in the source, u32 length;  u8 1 = literal: u32 n + n bytes
          (the result is stored in the archive as zlib with stored blocks)
      2 = generated tile (2026-12-20): u16 + source entry name (the player's gSel_Jacket05_BM, the MvC2 box art),
          u32 crc32 of its mip 0 decoded to 512 x 512 RGBA, u32 n + zlib of the 512 x 512 RGBA overlay (our text),
          u32 n + zlib of the fallback TEX (party_tile.png, used if the box art can't be read or decodes differently).
          The tile = the box art tinted + the overlay, 9 box-filtered mips, BC7 mode 6 (partytile.py generated(),
          menupatch.h MakeTile); stored as zlib with stored blocks.

  menupatch.py make <orig> <8-tile> <tile.tex> <out.patch> [overlay.png]   (with the overlay: kind 2 for the tile)
"""
import struct, sys, zlib, os

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import arcpack as ap

GUI8 = 'ui\\1_menu\\13_gameSelect\\game_select_8'
GUI2 = 'ui\\1_menu\\13_gameSelect\\game_select_2'
TILE = 'ui\\1_menu\\13_gameSelect\\tex\\gSel_Jacket20_BM'
TEX_TYPE = 0x241F5DEB
MAGIC = b'MVC2MNP2'


def s16(s): b = s.encode('ascii'); return struct.pack('<H', len(b)) + b


def delta(src, dst, minlen=12, key=8):
    """dst as copies of src's ranges + literals (greedy, hashed 8-byte keys)."""
    idx = {}
    for i in range(len(src) - key + 1):
        idx.setdefault(src[i:i + key], []).append(i)
    ops, lit, i = [], bytearray(), 0
    while i < len(dst):
        best, bo = 0, 0
        for j in idx.get(dst[i:i + key], [])[:64]:
            n = key
            while i + n < len(dst) and j + n < len(src) and dst[i + n] == src[j + n]: n += 1
            if n > best: best, bo = n, j
        if best >= minlen:
            if lit: ops.append((1, bytes(lit))); lit = bytearray()
            ops.append((0, bo, best)); i += best
        else:
            lit.append(dst[i]); i += 1
    if lit: ops.append((1, bytes(lit)))
    return ops


def stored_zlib(raw):
    """zlib stream with stored (uncompressed) blocks - what the C++ installer writes (it has no deflate)."""
    out = bytearray(b'\x78\x01')
    for k in range(0, max(1, len(raw)), 65535):
        chunk = raw[k:k + 65535]; last = k + 65535 >= len(raw)
        out += struct.pack('<BHH', 1 if last else 0, len(chunk), len(chunk) ^ 0xFFFF) + chunk
    return bytes(out + struct.pack('>I', zlib.adler32(raw)))


JACKET = 'ui\\1_menu\\13_gameSelect\\tex\\gSel_Jacket05_BM'


def jacket_crc(ents):
    import partytile
    j = zlib.decompress(next(e for e in ents if e['name'] == JACKET)['comp'])
    return zlib.crc32(partytile.jacket_rgba(j).tobytes())


def make(orig, eight, tile, out, overlay=None):
    od = open(orig, 'rb').read()
    _, oe, _ = ap.read(orig); _, ee, _ = ap.read(eight)
    on = {e['name']: e for e in oe}; en = {e['name']: e for e in ee}
    src = zlib.decompress(on[GUI2]['comp']); g8 = zlib.decompress(en[GUI8]['comp'])
    ops = delta(src, g8)
    lit = sum(len(o[1]) for o in ops if o[0] == 1)
    t = open(tile, 'rb').read()
    old = open(eight, 'rb').read()
    p = bytearray(MAGIC) + struct.pack('<IIIII', len(od), zlib.crc32(od), len(old), zlib.crc32(old), 2)
    e8 = en[GUI8]
    p += s16(GUI8) + s16(GUI2) + struct.pack('<IIIB', e8['type'], e8['flags'], len(g8), 1)
    p += s16(GUI2) + struct.pack('<II', zlib.crc32(src), len(ops))
    for o in ops:
        p += struct.pack('<BII', 0, o[1], o[2]) if o[0] == 0 else struct.pack('<BI', 1, len(o[1])) + o[1]
    tc = zlib.compress(t, 9)
    if overlay:
        from PIL import Image
        ov = Image.open(overlay).convert('RGBA'); assert ov.size == (512, 512)
        oc = zlib.compress(ov.tobytes(), 9)
        p += s16(TILE) + s16('') + struct.pack('<IIIB', TEX_TYPE, 0x40000000, len(t), 2)
        p += s16(JACKET) + struct.pack('<II', jacket_crc(oe), len(oc)) + oc + struct.pack('<I', len(tc)) + tc
    else:
        p += s16(TILE) + s16('') + struct.pack('<IIIB', TEX_TYPE, 0x40000000, len(t), 0) + struct.pack('<I', len(tc)) + tc
    open(out, 'wb').write(p)
    print('patch %s: %d bytes; game_select_8 = %d ops, %d literal bytes of %d (%.1f %%); tile %d -> %d bytes' %
          (out, len(p), len(ops), lit, len(g8), 100.0 * lit / len(g8), len(t), len(tc)))


class Rd:
    def __init__(s, b): s.b = b; s.o = 0
    def get(s, f): v = struct.unpack_from('<' + f, s.b, s.o); s.o += struct.calcsize('<' + f); return v
    def raw(s, n): v = s.b[s.o:s.o + n]; assert len(v) == n; s.o += n; return v
    def name(s): return s.raw(s.get('H')[0]).decode('ascii')


def apply(orig, patch, out):
    od = open(orig, 'rb').read(); p = open(patch, 'rb').read()
    assert p[:8] == MAGIC
    r = Rd(p); r.o = 8
    size, crc, osize, ocrc, n = r.get('IIIII')
    upgrade = (len(od), zlib.crc32(od)) == (osize, ocrc)
    if (len(od), zlib.crc32(od)) != (size, crc) and not upgrade: raise SystemExit('not the menu.arc the patch was made for')
    ver, ents, first = ap.read(orig)
    for _ in range(n):
        name, after = r.name(), r.name()
        typ, flags, usize, kind = r.get('IIIB')
        if kind == 0:
            comp = r.raw(r.get('I')[0])
        elif kind == 2:
            import numpy as np, partytile
            sname = r.name(); scrc, = r.get('I')
            ov = np.frombuffer(zlib.decompress(r.raw(r.get('I')[0])), np.uint8).reshape(512, 512, 4)
            comp = r.raw(r.get('I')[0])
            j = zlib.decompress(next(e for e in ents if e['name'] == sname)['comp'])
            if zlib.crc32(partytile.jacket_rgba(j).tobytes()) == scrc:
                raw = partytile.generated(j, ov)[0]; assert len(raw) == usize
                comp = stored_zlib(raw)
            else:
                print('the box art decodes differently: the fallback tile')
        else:
            sname = r.name(); scrc, nops = r.get('II')
            src = zlib.decompress(next(e for e in ents if e['name'] == sname)['comp'])
            assert zlib.crc32(src) == scrc
            raw = bytearray()
            for _ in range(nops):
                k, = r.get('B')
                if k == 0: o, l = r.get('II'); raw += src[o:o + l]
                else: raw += r.raw(r.get('I')[0])
            assert len(raw) == usize
            comp = stored_zlib(bytes(raw))
        e = dict(name=name, type=typ, flags=flags, size=usize, comp=comp)
        have = [i for i, x in enumerate(ents) if x['name'] == name]
        if have:   # the old Party menu already has it: replace it where it is
            assert upgrade, name; ents[have[0]] = e
        elif after:
            k = next(i for i, x in enumerate(ents) if x['name'] == after); ents.insert(k + 1, e)
        else:
            ents.append(e)
    assert r.o == len(p)
    ap.write(out, ver, ents, first)


def check(orig, eight, tile, patch, overlay=None):
    import tempfile
    tmp = os.path.join(tempfile.mkdtemp(), 'menu.arc')
    apply(orig, patch, tmp)
    _, a, _ = ap.read(tmp); _, b, _ = ap.read(eight)
    t = open(tile, 'rb').read()
    if overlay:   # the generated tile instead of the fallback
        import numpy as np, partytile
        from PIL import Image
        _, oe, _ = ap.read(orig)
        j = zlib.decompress(next(e for e in oe if e['name'] == JACKET)['comp'])
        t = partytile.generated(j, np.array(Image.open(overlay).convert('RGBA')))[0]
    assert [e['name'] for e in a] == [e['name'] for e in b], 'entry order differs'
    for x, y in zip(a, b):
        ux = zlib.decompress(x['comp'])
        uy = t if x['name'] == TILE else zlib.decompress(y['comp'])
        assert ux == uy and x['type'] == y['type'] and x['flags'] == y['flags'] and x['size'] == len(uy), x['name']
    print('check: %d entries, all the same as the 8-tile menu (with our tile art); %s = %d bytes' % (len(a), tmp, os.path.getsize(tmp)))


if __name__ == '__main__':
    c = sys.argv[1]
    if c == 'make': make(*sys.argv[2:7])
    elif c == 'apply': apply(*sys.argv[2:5])
    elif c == 'check': check(*sys.argv[2:7])
    else: raise SystemExit(__doc__)

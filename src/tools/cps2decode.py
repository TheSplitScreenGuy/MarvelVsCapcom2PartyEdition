"""CPS2 recipes, picture kind 5 "decoded" (2026-12-20): pictures the arcade game's own code draws, rebuilt by following
that code over the player's ROM (program + graphics) instead of matching pixels. cps2recipe.py uses a decoder only when its
picture comes out exactly like the stored one, else the picture stays a kind 4 picture. The installer's port:
src\\installer\\cps2decode.h (same names, same order of work; integer maths only).

Kind 5 in a CPR2 recipe: u16 w, u16 h, u8 decoder, u32 n, n bytes of the decoder's data (below; little-endian).
Program reads (68000 addresses, data view: the plain copy, not the decrypted opcodes) are big-endian; graphics tile n of
16 px = bytes G[n*128 + row*8 + col/2], of 32 px = G[n*512 + row*16 + col/2], low nibble = the left pixel.
Colour of a palette word c (brightness OR 0xF000, cps2stage's formula): channel = nibble * 0x11 * (0x0F + 2 * 0xF) // 0x2D,
alpha 255; pen 15 of a layer = alpha 0 with its colour kept. Pictures start as 0 (A R G B = 0).
A layer record (as CPR2's layers): u32 table entry, u8 tile px, u8 tiles per chunk side, u8 chunks per block side,
u8 column-major, u32 tile code offset; the entry holds u32 map, u32 blocks, u32 chunks, the map +4 u8 w, +5 u8 h, +6 blocks.

 1 COTA sprite sheet (xmcota-wolverine dinosaur_herd / t_rex, xmcota-colossus actor_25_* / spr_25; fix4r3\\cota REPORT):
   u32 palette table (long per stage byte -> palette 21 of the stage's sprite block), u8 stage byte, u16 frames,
   u32 frame address each, u32 cells, each: u16 sx, sy, w, h (its box in the sheet), u16 cx, cy (its top left on the
   1536 x 1536 capture canvas), u8 palette k (16 words at [table + 4 * stage] - 0x2A0 + 32 k), u16 draws, each: u8 frame,
   u8 flip, u16 ox, u16 oy, u8 first piece, u8 pieces. Frame: words w0 w1 w2, long table; w1 != 0: w2 + 1 (code, attr),
   else w0 codes sharing attr w2; table: word mode, x0, y0, then deltas (mode bit 1: signed bytes dx dy, else words).
   Piece: nx = (attr >> 8 & 15) + 1, ny = (attr >> 12 & 15) + 1 tiles of 16 px, tile = code + 0x10000 + col + 16 row
   (mirrored by attr 0x20 / 0x40); flip: px = -px - 16 nx, attr ^= 0x20. raw = (o + p) & 0x3FF, canvas = raw + 256
   (raw < 768) else raw - 768, minus (cx, cy); clipped to the cell; pen 15 not drawn; later pieces on top.
 2 MvC Control Room tile animators (mvc-control-room vt_s2_3..18; fix4r3\\mvc REPORT): layer record (s2), u32 palette
   table, u8 stage, u32 scripts, u32 palette lists, u16 window start, end, runs, u8 objects, each: u8 sub, u16 x, y,
   first run, u8 palette changes; then the picture: u16 x, y, w, h (in the map), u16 sheet columns, u8 groups of map
   cells kept (u8 row, col from, col to), u16 snapshots, u16 run each. See mvc_* below.
 3 MSH Daily Bugle reflection lights (db_reflection_lights_*__night; fix4r3\\msh REPORT 1): u32 x 4 source tables
   (sets 0/4/8/12; 1-3 are the stage's s1 / s2 / s3 palettes), u8 stage, u32 animation table, u8 subs, u8 each, layer
   record (s3), u16 extra rows, u8 times (the map's last rows repeated below it), u16 first row, end row, u8 palette,
   u16 pen mask, u16 x, y, w, h (in the map), u16 cells, u16 cy, cx each (16 px cells), u8 states, u16 frame each (frames
   after the objects' spawn, when the palette holds that state).
 4 MSH Rocky Mountains rapids (rm_rapids__s3_; REPORT 2): u32 palette table, u8 stage, u32 blocks, u32 chunks, u8 tile
   px, chunk tiles, block chunks, column-major, u32 code offset, u8 cells, each u32 map (u8 w, u8 h, blocks), u16 x, y;
   u16 window w, h, u16 extra rows, u8 mirror from, to, u8 sheet columns, u64 x extra: the shade of each extra row (an
   IEEE double; channel = floor(round-to-nearest-even(channel * shade)), done with integers).
 5 MSH Latverian Submarine still floor (ground_s2_still; REPORT 3): u32 x 4 source tables, u8 stage, layer record (s2),
   u32 scheme script table, u16 row offset, u16 rows, each: u16 y, i16 shift, u16 cover from, to, u8 runs, each u16 x,
   u8 scheme (animation 0's entry).
 6 MSH Rocky Mountains rapids seen from the bridge (rm_rapids_bridge__s3_, 2026-12-24): decoder 4's data, then u16 first row,
   u16 rows of the cut (4 finds them itself; this sheet was cut like the other one).
"""
import base64, struct, zlib
import numpy as np

COTA, MVC, BUGLE, RAPIDS, LVSTILL, RAPIDS2 = 1, 2, 3, 4, 5, 6


class Rom:
    """The 68000 program (data view, as parts() gives it: big-endian at the 68000 address) and the graphics."""
    def __init__(s, ps, G): s.p = ps; s.G = np.asarray(G, np.uint8)
    def u8(s, a): return s.p[a]
    def u16(s, a): return s.p[a] << 8 | s.p[a + 1]
    def s16(s, a): v = s.u16(a); return v - 0x10000 if v & 0x8000 else v
    def s8(s, a): v = s.p[a]; return v - 256 if v & 0x80 else v
    def u32(s, a): return s.u16(a) << 16 | s.u16(a + 2)


class Rd:
    def __init__(s, b): s.b = b; s.o = 0
    def get(s, f):
        v = struct.unpack_from("<" + f, s.b, s.o); s.o += struct.calcsize("<" + f); return v
    def one(s, f): return s.get(f)[0]


def argb(w):
    w = int(w) | 0xF000; b = 0x0F + ((w >> 12) << 1)
    r, g, bl = [min(255, ((w >> s) & 15) * 0x11 * b // 0x2D) for s in (8, 4, 0)]
    return 0xFF000000 | r << 16 | g << 8 | bl


def colours(words):
    return np.array([argb(w) for w in words], np.uint32)


def grid(R, mp, blocks, chunks, ct, bc, colmajor):
    """A block map at mp (u8 w, u8 h, u8 block[w*h]) -> tile codes, attrs (rows x columns)."""
    w, h = R.u8(mp), R.u8(mp + 1); bt = ct * bc
    codes = np.zeros((h * bt, w * bt), np.int64); attrs = np.zeros_like(codes)
    for by in range(h):
        for bx in range(w):
            b = R.u8(mp + 2 + by * w + bx)
            for cy in range(bc):
                for cx in range(bc):
                    ca = chunks + R.u16(blocks + b * bc * bc * 2 + (cy * bc + cx) * 2) * ct * ct * 4
                    for tx in range(ct):
                        for ty in range(ct):
                            a = (ca + ((tx * ct + ty) if colmajor else (ty * ct + tx)) * 4) & ~1
                            codes[by * bt + cy * ct + ty, bx * bt + cx * ct + tx] = R.u16(a)
                            attrs[by * bt + cy * ct + ty, bx * bt + cx * ct + tx] = R.u16(a + 2)
    return codes, attrs


def layer_grid(R, rec):
    entry, tpx, ct, bc, colmajor, codeoff = rec
    return grid(R, R.u32(entry) + 4, R.u32(entry + 4), R.u32(entry + 8), ct, bc, colmajor)


def pens(R, codes, attrs, tpx, codeoff):
    """Tile codes / attrs -> palette * 16 + pen per pixel (pen 15 included)."""
    n = codes + codeoff; rb = tpx // 2
    idx = (n * (rb * tpx))[..., None, None] + np.arange(tpx)[:, None] * rb + np.arange(rb)
    assert idx.max() < len(R.G)
    b = R.G[idx]; t = np.stack([b & 15, b >> 4], -1).reshape(*codes.shape, tpx, tpx).astype(np.int64)
    t = np.where(((attrs & 0x20) != 0)[..., None, None], t[..., ::-1], t)
    t = np.where(((attrs & 0x40) != 0)[..., None, None], t[..., ::-1, :], t)
    p = (attrs & 31)[..., None, None] * 16 + t
    return p.transpose(0, 2, 1, 3).reshape(codes.shape[0] * tpx, -1)


def paint(P, col):
    """palette * 16 + pen -> ARGB with col (512 colours); pen 15 = alpha 0, its colour kept."""
    o = col[P]
    return np.where(P % 16 == 15, o & 0xFFFFFF, o).astype(np.uint32)


def shade(c, bits):
    """floor(c * d) for the IEEE double with these bits (0 < d < 1), the product rounded to nearest even first."""
    e = bits >> 52 & 0x7FF; M = (1 << 52) | (bits & ((1 << 52) - 1)); P = c * M
    if P == 0: return 0
    nb = P.bit_length()
    if nb > 53:
        sh = nb - 53; q = P >> sh; rem = P & ((1 << sh) - 1); half = 1 << (sh - 1)
        if rem > half or (rem == half and q & 1): q += 1
        P = q << sh
    return P >> (1075 - e)


# ---------------------------------------------------------------- 1 COTA sprite sheets
def cota_pieces(R, fp):
    w0, w1, w2, pt = R.u16(fp), R.u16(fp + 2), R.u16(fp + 4), R.u32(fp + 6)
    if w1: n = w2 + 1; pr = [(R.u16(fp + 10 + 4 * i), R.u16(fp + 12 + 4 * i)) for i in range(n)]
    else: n = w0; pr = [(R.u16(fp + 10 + 2 * i), w2) for i in range(n)]
    x, y = R.s16(pt + 2), R.s16(pt + 4); out = []
    for i in range(n):
        if i:
            if R.u16(pt) & 2: x += R.s8(pt + 6 + 2 * (i - 1)); y += R.s8(pt + 7 + 2 * (i - 1))
            else: x += R.s16(pt + 6 + 4 * (i - 1)); y += R.s16(pt + 8 + 4 * (i - 1))
        out.append((pr[i][0], pr[i][1], x, y))
    return out


def r_cota(R, q, W, H):
    ptab, sb = q.get("IB"); frames = q.get("%dI" % q.one("H")); base = R.u32(ptab + 4 * sb) - 0x2A0
    o = np.zeros((H, W), np.uint32); pcs = {}
    for _ in range(q.one("I")):
        sx, sy, cw, ch, cx, cy, k, nd = q.get("HHHHHHBH")
        pal = colours([R.u16(base + 32 * k + 2 * i) for i in range(16)])
        for _ in range(nd):
            fi, flip, ox, oy, k0, n = q.get("BBHHBB"); fp = frames[fi]
            if fp not in pcs: pcs[fp] = cota_pieces(R, fp)
            for code, a, px, py in pcs[fp][k0:k0 + n]:
                nx = ((a >> 8) & 15) + 1; ny = ((a >> 12) & 15) + 1
                if flip & 1: px = -px - 16 * nx; a ^= 0x20
                rx, ry = (ox + px) & 0x3FF, (oy + py) & 0x3FF
                X0 = (rx + 256 if rx < 768 else rx - 768) - cx; Y0 = (ry + 256 if ry < 768 else ry - 768) - cy
                for by in range(ny):
                    for bx in range(nx):
                        X = X0 + 16 * bx; Y = Y0 + 16 * by
                        if X >= cw or Y >= ch or X + 16 <= 0 or Y + 16 <= 0: continue
                        fx = (nx - 1 - bx) if a & 0x20 else bx; fy = (ny - 1 - by) if a & 0x40 else by
                        tn = code + 0x10000 + fx + 16 * fy; assert (tn + 1) * 128 <= len(R.G)
                        b = R.G[tn * 128:tn * 128 + 128].reshape(16, 8); t = np.stack([b & 15, b >> 4], -1).reshape(16, 16)
                        if a & 0x20: t = t[:, ::-1]
                        if a & 0x40: t = t[::-1]
                        y0, x0 = max(0, -Y), max(0, -X); y1, x1 = min(16, ch - Y, H - sy - Y), min(16, cw - X, W - sx - X)
                        if y0 >= y1 or x0 >= x1: continue
                        tt = t[y0:y1, x0:x1]; m = tt != 15; reg = o[sy + Y + y0:sy + Y + y1, sx + X + x0:sx + X + x1]; reg[m] = pal[tt[m]]
    return o


# ---------------------------------------------------------------- 2 MvC Control Room tile animators
def mvc_script(R, scripts, sub):
    a = a0 = scripts + R.u16(scripts + 2 * sub); out = []
    while True:
        assert len(out) < 4096
        out.append((R.u16(a), R.u16(a + 2) & 0x7FFF, R.u32(a + 4)))
        if R.u16(a + 2) & 0x8000: return out, (R.u32(a + 8) - a0) // 8
        a += 8


def r_mvc(R, q, W, H):
    rec = q.get("IBBBBI"); ptab, stage, scripts, paltab = q.get("IBII"); start, end, N = q.get("HHH")
    objs = [q.get("BHHHB") for _ in range(q.one("B"))]
    x, y, wd, ht, cols = q.get("HHHHH"); groups = [q.get("BBB") for _ in range(q.one("B"))]; snaps = q.get("%dH" % q.one("H"))
    codes, attrs = layer_grid(R, rec); tpx, codeoff = rec[1], rec[5]
    pb = R.u32(ptab + 4 * stage); pw = np.array([R.u16(pb + 2 * i) | 0xF000 for i in range(512)], np.int64)
    ev = {}   # ("t", row, col) -> [(run, (code, attr))], ("p", colour) -> [(run, word)]
    for sub, ox, oy, t, palf in objs:
        st, lp = mvc_script(R, scripts, sub); k = 0
        while t < N:
            flags, dur, fr = st[k]; assert dur
            rows, cl = R.u16(fr + 2) + 1, R.u16(fr + 4) + 1; a = fr + 6
            for c in range(cl):
                for r in range(rows):
                    ev.setdefault(("t", ((oy >> 4) + r) & 63, ((ox >> 4) + c) & 63), []).append((t, (R.u16(a), R.u16(a + 2)))); a += 4
            if flags & 0x8000 and palf:
                p = R.u32(paltab + ((flags >> 8) & 0x7F)); base = pb + 0x400
                for i in range(R.u16(p) + 1):
                    dst, src = R.u16(p + 2 + 4 * i), R.u16(p + 4 + 4 * i)
                    for e in range(16): ev.setdefault(("p", dst // 2 + e), []).append((t + 1, R.u16(base + src + 2 * e)))
            t += dur; k = k + 1 if k + 1 < len(st) else lp
    for v in ev.values(): v.sort(key=lambda e: e[0])
    mv = set()      # the words that change in runs start .. end (written once before: the ROM value stays)
    for k, ser in ev.items():
        prev = [v for t, v in ser if t < start][-1:]; vals = [v for t, v in ser if start <= t < end - 1]
        for h in ((0, 1) if k[0] == "t" else (None,)):
            seq = [(v if h is None else v[h]) for v in prev + vals]
            if k[0] == "p" and not prev: seq = [0] + seq
            if len(set(seq)) > 1: mv.add((k, h))
    z = tpx; r0, r1, q0, q1 = y // z, -(-(y + ht) // z), x // z, -(-(x + wd) // z)
    assert r1 <= codes.shape[0] and q1 <= codes.shape[1]
    keep = np.zeros(codes.shape, bool)
    for r, a, b in groups: keep[r, a:b] = True
    M = np.repeat(np.repeat(keep, z, 0), z, 1)[y:y + ht, x:x + wd]

    def img(c2, a2, p2):
        return paint(pens(R, c2[r0:r1, q0:q1], a2[r0:r1, q0:q1], tpx, codeoff), colours(p2))[y - r0 * z:y - r0 * z + ht, x - q0 * z:x - q0 * z + wd]
    base = img(codes, attrs, pw); A = []
    for s in snaps:
        c2, a2, p2 = codes.copy(), attrs.copy(), pw.copy()
        for k, ser in ev.items():
            v = None
            for t, val in ser:
                if t > s: break
                v = val
            if k[0] == "t":
                if k[1] >= c2.shape[0] or k[2] >= c2.shape[1] or v is None: continue
                if (k, 0) in mv: c2[k[1], k[2]] = v[0]
                if (k, 1) in mv: a2[k[1], k[2]] = v[1]
            elif (k, None) in mv and k[1] % 16 != 15:
                assert k[1] < 512
                p2[k[1]] = (v if v is not None else 0) | 0xF000
        im = img(c2, a2, p2); im[~M] = 0; A.append(im)
    A = np.stack(A); ch = (A != A[:1]).any(0) | ((A[0] != base) & M); A[:, ~ch] = 0
    o = np.zeros((H, W), np.uint32)
    for i, f in enumerate(A):
        Y, X = i // cols * (ht + 2), i % cols * (wd + 2); o[Y:Y + ht, X:X + wd] = f[:max(0, H - Y), :max(0, W - X)]
    return o


# ---------------------------------------------------------------- 3 / 5 MSH palette animation objects (0x1C, 0x4C)
def anim_entry(R, a):
    d, w, n = R.u32(a), R.s16(a + 4), R.u16(a + 6)
    return d, w, n & 0x7FFF, (R.u32(a + 8) if n & 0x8000 else a + 8)


def anim_apply(R, sets, stage, desc, ram):
    for _ in range(4096):
        off, sel, so = R.u16(desc), R.u16(desc + 2), R.u16(desc + 4); desc += 6
        src = R.u32(sets[(sel // 4) & 3] + stage * 4) + (so & 0x7FFF)
        assert off // 2 + 15 <= len(ram)
        for i in range(15): ram[off // 2 + i] = (ram[off // 2 + i] & 0xF000) | R.u16(src + 2 * i)
        if so & 0x8000: return
    raise ValueError("descriptor")


def stage_ram(R, sets, stage):
    ram = np.zeros(0x800, np.int64)
    for k in (1, 2, 3):
        p = R.u32(sets[k] + stage * 4); ram[k * 512:(k + 1) * 512] = [R.u16(p + 2 * i) | 0xF000 for i in range(512)]
    return ram


def anim_run(R, sets, stage, table, subs, ram, frames, keep=None):
    """frame 0 = the spawn frame (start + first entry), one step a frame after; -> {frame: copy of the RAM} for keep"""
    st = []
    for k in subs:
        d, w, n, nx = anim_entry(R, table + R.u16(table + 2 * k)); anim_apply(R, sets, stage, d, ram); st.append([True, w, n, nx])
    out = {}
    for f in range(frames):
        if f:
            for s in st:
                if not s[0]: continue
                if s[1] < 0: s[0] = False; continue
                s[2] -= 1
                if s[2]: continue
                d, s[1], s[2], s[3] = anim_entry(R, s[3]); anim_apply(R, sets, stage, d, ram)
        if keep is None or f in keep: out[f] = ram.copy()
    return out


def r_bugle(R, q, W, H):
    sets = q.get("4I"); stage, table = q.get("BI"); subs = q.get("%dB" % q.one("B")); rec = q.get("IBBBBI")
    extra, times, y0r, y1r, pal, pmask = q.get("HBHHBH"); bx, by, bw, bh = q.get("HHHH")
    cells = {q.get("HH") for _ in range(q.one("H"))}; frames = q.get("%dH" % q.one("B"))
    snap = anim_run(R, sets, stage, table, subs, stage_ram(R, sets, stage), max(frames) + 1, set(frames))
    cl = [colours(snap[f][3 * 512 + pal * 16:3 * 512 + pal * 16 + 16]) for f in frames]
    codes, attrs = layer_grid(R, rec); P = pens(R, codes, attrs, rec[1], rec[5]); mh = P.shape[0]
    assert extra <= mh and by + bh <= mh + extra * times and bx + bw <= P.shape[1]
    yy = np.arange(by, by + bh); src = np.where(yy < mh, yy, mh - extra + (yy - mh) % max(extra, 1))
    I = P[src][:, bx:bx + bw]; Y, X = np.mgrid[by:by + bh, bx:bx + bw]
    cg = np.zeros(((mh + extra * times) // 16 + 1, P.shape[1] // 16 + 1), bool)
    for cy, cx in cells:
        if cy < cg.shape[0] and cx < cg.shape[1]: cg[cy, cx] = True
    cm = cg[Y // 16, X // 16]
    mk = (I // 16 == pal) & ((pmask >> (I % 16)) & 1 != 0) & (I % 16 != 15) & cm & (Y >= y0r) & (Y < y1r)
    o = np.zeros((H, W), np.uint32)
    for i, c in enumerate(cl):
        cell = np.where(mk, c[I % 16], 0).astype(np.uint32); X0 = i * (bw + 2)
        o[:min(bh, H), X0:X0 + bw] = cell[:H, :max(0, W - X0)]
    return o


# ---------------------------------------------------------------- 4 MSH Rocky Mountains rapids
def r_rapids(R, q, W, H, cut=False):
    ptab, stage, blocks, chunks = q.get("IBII"); tpx, ct, bc, cm = q.get("BBBB"); codeoff = q.one("I")
    cells = [q.get("IHH") for _ in range(q.one("B"))]; ww, wh, EX, m0, m1, cols = q.get("HHHBBB"); sb = q.get("%dQ" % EX)
    pb = R.u32(ptab + 4 * stage); col = colours([R.u16(pb + 2 * i) for i in range(512)]); rend = {}; A = []
    for mp, x0, y0 in cells:
        if mp not in rend: rend[mp] = pens(R, *grid(R, mp, blocks, chunks, ct, bc, cm), tpx, codeoff)
        P = rend[mp]; assert y0 + wh <= P.shape[0] and x0 + ww <= P.shape[1]; A.append(P[y0:y0 + wh, x0:x0 + ww])
    A = np.stack(A); al = A % 16 != 15
    r0 = int(np.nonzero(al.any((0, 2)))[0][0]); full = [int(np.nonzero(al[i].all(1))[0][-1]) for i in range(len(A))]
    k = min(full) + 1 - r0; L = m0 - m1
    if cut: r0, k = q.get("HH"); assert r0 + k <= wh
    assert k >= m0 and 0 < L and EX <= 4 * L
    o = np.zeros((H, W), np.uint32); Hc = k + EX
    for i, P in enumerate(A):
        c = paint(P, col)[r0:r0 + k]; Y, X = i // cols * Hc, i % cols * ww
        o[Y:Y + k, X:X + ww] = c; w = c[k - m0:k - m1]
        for j in range(EX):
            s, f = divmod(j, L); row = w[L - 1 - f] if s % 2 == 0 else w[f]
            lut = np.array([shade(v, sb[j]) for v in range(256)], np.uint32)
            o[Y + k + j, X:X + ww] = 0xFF000000 | lut[row >> 16 & 255] << 16 | lut[row >> 8 & 255] << 8 | lut[row & 255]
    return o


# ---------------------------------------------------------------- 5 MSH Latverian Submarine still floor
def r_lvstill(R, q, W, H):
    sets = q.get("4I"); stage = q.one("B"); rec = q.get("IBBBBI"); tab, roff = q.get("IH")
    rows = []
    for _ in range(q.one("H")):
        y, d, L_, R_ = q.get("HhHH"); rows.append((y, d, L_, R_, [q.get("HB") for _ in range(q.one("B"))]))
    codes, attrs = layer_grid(R, rec); P = pens(R, codes, attrs, rec[1], rec[5]); RW = P.shape[1]
    base = stage_ram(R, sets, stage); a0 = tab + R.u16(tab); sc = {}
    o = np.zeros((H, W), np.uint32)
    for y, d, L_, R_, runs in rows:
        assert y < H and y + roff < P.shape[0]
        for k, (x0, s) in enumerate(runs):
            if s not in sc:
                ram = base.copy(); anim_apply(R, sets, stage, R.u32(a0 + 8 * s), ram); sc[s] = colours(ram[1024:1536])
            x1 = min(runs[k + 1][0] if k + 1 < len(runs) else R_, W)
            if x0 < x1: o[y, x0:x1] = paint(P[y + roff, (np.arange(x0, x1) + d) % RW], sc[s])
    return o


RENDER = {COTA: r_cota, MVC: r_mvc, BUGLE: r_bugle, RAPIDS: r_rapids, LVSTILL: r_lvstill, RAPIDS2: lambda R, q, W, H: r_rapids(R, q, W, H, True)}


def render(sub, data, ps, G, w, h):
    """A kind 5 picture -> ARGB (h x w, u32). The reference for cps2decode.h."""
    q = Rd(data); o = RENDER[sub](Rom(ps, G), q, w, h); assert q.o == len(data) and o.shape == (h, w)
    return o


# ---------------------------------------------------------------- which pictures (cps2recipe.py asks; its check decides)
MVC_S2 = (0x289368 + 5 * 16, 16, 2, 8, 0, 0x10000 + 0x6800)   # mvscu stage 5 s2 (cotarom: table, GEOM, bank + codebase)
MVC_HEAD = struct.pack("<IBBBBI", *MVC_S2) + struct.pack("<IBII", 0x1B02DA, 5, 0xB91C0, 0xB9140) + struct.pack("<HHH", 150, 3000, 3000)
# objects (spawn list 0x1B011C): sub, x, y, first step run (0x0F spends run 1 spawning its child), applies palette lists
MVC_OBJS = [(0x0F, 320, 192, 1, 1), (0x10, 720, 272, 0, 0), (0x11, 720, 384, 0, 0), (0x12, 352, 336, 0, 0), (0x13, 0, 272, 0, 0),
            (0x16, 560, 160, 0, 1), (0x17, 624, 304, 0, 0)]
G3 = [(8, 28, 30), (9, 24, 31), (10, 21, 31), (11, 20, 31), (12, 20, 31), (13, 20, 31), (14, 20, 31), (15, 20, 32), (16, 20, 32), (17, 20, 32), (18, 20, 32), (19, 20, 31)]
G4 = [(10, 35, 37), (11, 36, 42), (12, 35, 40), (13, 35, 41), (14, 35, 41), (15, 35, 42), (16, 35, 36), (16, 37, 42), (17, 37, 39)]
G6 = [(18, 0, 2), (19, 0, 5), (20, 0, 5), (21, 0, 7), (22, 0, 4), (22, 5, 7), (23, 0, 7), (24, 2, 4)]
G8 = [(18, 46, 48), (19, 46, 48), (20, 46, 48), (21, 46, 48), (22, 46, 48), (23, 46, 48)]
G10 = [(20, 42, 43), (24, 39, 41), (24, 43, 44)]
G14 = [(21, 31, 33), (22, 27, 34), (23, 26, 34), (24, 26, 34), (25, 28, 29), (25, 30, 34)]
G17 = [(24, 46, 47), (25, 46, 47)]
S6 = list(range(160, 641, 16)) + [149]
S8 = [168, 176, 208, 240, 288, 296, 304, 368, 400, 464, 520, 584, 616, 624, 656, 664, 672, 752, 760, 792, 824, 832, 864, 149]
S4 = [409, 414, 420, 676, 712, 987, 992, 998, 1004]
S14 = list(range(150, 601, 10)) + [620, 640, 660, 670, 680, 690, 700, 710, 720, 730, 740, 750, 770, 800, 810, 820, 840, 850, 860, 870, 890, 900, 910, 920, 930, 149]
S17 = [162, 176, 190, 204, 218, 232, 246, 260, 149]
MVC_PICS = {   # name: rectangle in the s2 map, sheet columns, map cells kept, the run each sheet cell shows
    "vt_s2_3.png": ((320, 143, 182, 177), 12, G3, [282, 287, 293, 549, 574, 579, 585, 841, 866, 871, 877, 1133]),
    "vt_s2_4.png": ((560, 160, 112, 112), 9, G4, S4), "vt_s2_5.png": ((642, 160, 30, 112), 9, G4, S4),
    "vt_s2_6.png": ((0, 288, 109, 112), 32, G6, S6), "vt_s2_7.png": ((0, 288, 109, 112), 32, G6, S6),
    "vt_s2_8.png": ((736, 288, 32, 85), 24, G8, S8), "vt_s2_9.png": ((736, 288, 32, 85), 24, G8, S8),
    "vt_s2_10.png": ((682, 325, 5, 5), 2, G10, [159, 149]), "vt_s2_11.png": ((682, 325, 5, 5), 2, G10, [159, 149]),
    "vt_s2_12.png": ((639, 384, 57, 10), 2, G10, [159, 149]), "vt_s2_13.png": ((642, 384, 54, 10), 2, G10, [159, 149]),
    "vt_s2_14.png": ((426, 351, 108, 54), 37, G14, S14),
    "vt_s2_15.png": ((359, 391, 41, 12), 11, [(24, 22, 23), (24, 24, 25), (25, 22, 23)], list(range(150, 250, 10)) + [149]),
    "vt_s2_16.png": ((400, 393, 14, 5), 8, [(24, 25, 26)], [150, 170, 180, 190, 210, 230, 240, 149]),
    "vt_s2_17.png": ((742, 391, 8, 18), 9, G17, S17), "vt_s2_18.png": ((742, 391, 8, 18), 9, G17, S17),
}
MSH_SETS = (0x160D7E, 0x16F070, 0x16F0C0, 0x16F110)   # (code view 0x1B0C; 1-3 = cotarom's mshh palette tables)
# Rocky Mountains (stage 4): the rapids' maps (pages 0x9000 / 0x9040), the stage's s3 block / chunk tables; the builder's
# 8 cells (768 x 400 windows) in sheet order; 150 extra rows: rows k-60 .. k-10 mirrored, shaded .92 -> .45
RM_CELLS = [(0x26A844, 768, 1536), (0x26A844, 0, 512), (0x26A876, 0, 512), (0x26A876, 0, 1536),
            (0x26A876, 768, 512), (0x26A876, 768, 1536), (0x26A844, 0, 1536), (0x26A844, 768, 512)]
RM_BRIDGE = [(m, x, y) for m in (0x26A740, 0x26A8A8) for x in (0, 768) for y in (512, 1536)]   # pages 0x9100 / 0x9200, before the drop
# Latverian Submarine (stage 10): rows of the still floor: y, row scroll, stitched cover [from, to), runs x:scheme
LV_ROWS = """117 220 404 692 404:2|118 219 405 693 405:2|119 218 406 694 406:2|120 218 406 694 406:2|121 217 407 695 407:2|
122 216 408 696 408:2|123 215 409 697 409:2|124 215 409 697 409:2|125 214 410 698 410:2|126 213 411 699 411:2|127 212 412 700 412:2|
128 212 284 823 284:2|129 211 285 825 285:2|130 210 286 826 286:2|131 210 286 827 286:2|132 209 287 829 287:2|133 208 288 830 288:2|
134 207 289 832 289:2,703:1,706:2|135 207 289 833 289:2,704:1,707:2|136 206 290 834 290:2,705:1,708:2|137 205 291 835 291:2,707:1,710:2|
138 204 292 836 292:2,709:1,711:2|139 204 292 836 292:2,709:1,712:2|140 203 293 837 293:2,711:1,713:2,770:1|
141 202 294 838 294:2,713:1,715:2,758:1|142 201 295 839 295:2,714:1,716:2,757:1|143 201 295 839 295:2,715:1,716:2,755:1|
144 200 168 846 168:2,717:1,718:2,753:1|145 199 169 848 169:2,719:1,720:2,752:1|146 199 169 848 169:2,719:1,720:2,750:1|
147 198 170 850 170:2,721:1,722:2,749:1|148 197 171 852 171:2,723:1,724:2,748:1|149 196 172 853 172:2,724:1,725:2,747:1|
150 196 172 854 172:2,725:1,726:2,744:1|151 195 173 856 173:2,727:1,728:2,743:1|152 194 174 857 174:2,728:1,729:2,742:1|
153 193 175 859 175:2,730:1,731:2,741:1|154 193 175 860 175:2,731:1,732:2,739:1|155 192 176 861 176:2,732:1,733:2,738:1|
156 191 177 863 177:2,734:1,735:2,736:1|157 190 178 865 178:2,736:1|158 190 178 865 178:2,736:1|159 189 179 867 179:2,738:1|
160 188 91 869 91:2,740:1|161 188 89 869 89:2,740:1|162 187 87 871 87:2,742:1|163 186 86 873 86:2,744:1|164 185 85 874 85:2,745:1|
165 185 83 875 83:2,746:1|166 184 82 877 82:2,748:1|167 183 81 879 81:2,750:1|168 182 79 880 79:2,766:1|169 182 77 881 77:2,769:1|
170 181 76 883 76:2,774:1|171 180 75 884 75:2,778:1|172 180 73 885 73:2,781:1|173 179 72 887 72:2,785:1|174 178 70 888 70:2,789:1|
175 177 69 890 69:2,794:1|176 177 67 891 67:2,797:1|177 176 66 892 66:2,802:1|178 175 65 894 65:2,806:1|179 174 64 896 64:2,810:1|
180 174 61 896 61:2,813:1|181 173 60 898 60:2,818:1|182 172 59 900 59:2,822:1|183 171 58 901 58:2,826:1|184 171 56 902 56:2,829:1|
185 170 55 904 55:2,833:1|186 169 53 905 53:2,835:1|187 169 51 906 51:2,835:1|188 168 50 908 50:2,779:1|189 167 49 910 49:2,781:1|
190 166 48 911 48:2,782:1|191 166 46 912 46:2,783:1|192 165 44 914 44:2,785:1|193 164 43 915 43:2,786:1|194 163 42 917 42:2,788:1|
195 163 40 918 40:2,789:1|196 162 39 919 39:2,790:1|197 161 38 921 38:2,792:1|198 160 36 923 36:2,794:1|199 160 34 923 34:2,794:1|
200 159 33 925 33:2,796:1|201 158 32 927 32:2,798:1|202 158 30 927 30:2,798:1|203 157 28 929 28:2,800:1|204 156 27 931 27:2,802:1|
205 155 26 932 26:2,803:1|206 155 24 933 24:2,804:1|207 154 23 935 23:2,806:1|208 153 22 936 22:2,807:1|209 152 20 938 20:2,809:1|
210 152 18 939 18:2,810:1|211 151 17 940 17:2,811:1|212 150 16 942 16:2,813:1|213 149 15 944 15:2,815:1|214 149 13 945 13:2,816:1|
215 148 11 946 11:2,817:1|216 147 10 948 10:2,819:1|217 147 8 949 8:2,820:1|218 146 7 950 7:2,821:1|219 145 6 952 6:2,823:1|
220 144 5 954 5:2,825:1|221 144 2 954 2:2,825:1|222 143 1 956 1:2,827:1|223 142 0 958 0:2,829:1"""


def _table():
    """{(stage id, file): (decoder, data)}: the sprite sheets and the Bugle lights from cps2decode_data.py (made from the
    decoders' tables, fix4r3\\cota\\cota_cells.json / msh\\tables.json), the rest from the tables above."""
    import cps2decode_data
    b = zlib.decompress(base64.b64decode("".join(cps2decode_data.DATA.split()))); q = Rd(b); out = {}
    while q.o < len(b):
        sub, = q.get("B"); st = q.b[q.o + 1:q.o + 1 + q.b[q.o]].decode(); q.o += 1 + len(st)
        fn = q.b[q.o + 1:q.o + 1 + q.b[q.o]].decode(); q.o += 1 + len(fn); n = q.one("I")
        out[(st, fn)] = (sub, bytes(q.b[q.o:q.o + n])); q.o += n
    for name, (rect, cols, groups, snaps) in MVC_PICS.items():
        d = MVC_HEAD + struct.pack("<B", len(MVC_OBJS)) + b"".join(struct.pack("<BHHHB", *o) for o in MVC_OBJS)
        d += struct.pack("<HHHHH", *rect, cols) + struct.pack("<B", len(groups)) + b"".join(struct.pack("<BBB", *g) for g in groups)
        out[("mvc-control-room", name)] = (MVC, d + struct.pack("<H%dH" % len(snaps), len(snaps), *snaps))
    shades = np.linspace(0.92, 0.45, 150)   # (rockybuild.py's float64 shades)
    d = struct.pack("<IBIIBBBBI", MSH_SETS[3], 4, 0x25F6F0, 0x263090, 32, 2, 4, 0, 0x4000) + struct.pack("<B", len(RM_CELLS))
    end = struct.pack("<HHHBBB", 768, 400, 150, 60, 10, 4) + shades.astype("<f8").tobytes(); d2 = d + b"".join(struct.pack("<IHH", *c) for c in RM_BRIDGE) + end
    d += b"".join(struct.pack("<IHH", *c) for c in RM_CELLS) + end
    out[("msh-rocky-mountains", "rm_rapids__s3_.png")] = (RAPIDS, d)
    out[("msh-rocky-mountains", "rm_rapids_bridge__s3_.png")] = (RAPIDS2, d2 + struct.pack("<HH", 10, 207))
    d = struct.pack("<4IB", *MSH_SETS, 10) + struct.pack("<IBBBBI", 0x26A398 + 10 * 16, 16, 2, 8, 0, 0x10000) + struct.pack("<IH", 0x5BD4C, 272)
    rows = [r.split() for r in LV_ROWS.replace("\n", "").split("|")]; d += struct.pack("<H", len(rows))
    for y, s, a, b_, runs in rows:
        rr = [tuple(map(int, t.split(":"))) for t in runs.split(",")]
        d += struct.pack("<HhHHB", int(y), int(s), int(a), int(b_), len(rr)) + b"".join(struct.pack("<HB", *t) for t in rr)
    out[("msh-latverian-submarine", "ground_s2_still.png")] = (LVSTILL, d)
    return out


_T = None
def find(stage_id, fname):
    """-> (decoder, data) for a picture a decoder knows, else None."""
    global _T
    if _T is None: _T = _table()
    return _T.get((stage_id, fname))

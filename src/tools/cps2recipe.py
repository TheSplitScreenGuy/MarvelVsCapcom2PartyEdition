"""CPS2 stage recipes (2026-12-18): the arcade stages (xmcota-, msh-, xvsf-, mvs-, mvc-) without Capcom's pictures. A recipe
says how each picture of the stage folder is put together from the player's own arcade ROMs (inside the Collection's
game_NN.arc, bin\\<set>): whole ROM layers placed at an offset, single 8 x 8 blocks of the graphics ROM, rows of a layer (bent
floors), each with the colours it was seen with, plus the pixels the ROM doesn't have ("leftovers"). Every other file of the
stage (stage.json, our own pictures, sounds) is stored as it is. The installer (src\\installer\\rebuild.h, Cps2*) builds the
folder; rebuild() below is the reference it follows. Method: the prototype cota_trace3.py (side-session notes, stage-recipes\\).

  cps2recipe.py all <custom folder> <out folder> [game folder]   every CPS2 stage -> <id>.recipe (unchanged ones kept: <id>.key)
  cps2recipe.py make <stage folder> <out.recipe> [game folder]   one stage
  cps2recipe.py check <stage folder> <rebuilt folder>            a folder the installer rebuilt against the original
Exit code 1 if a stage isn't the same after a rebuild. Never writes into a stage folder. Findings: docs\\stage-recipes.md.

Which files: exactly what makeinstaller.ps1 shipped for these folders (.json .png .obj .wav, without bak / before files and
unused layer-mx pictures, unless stage.json names them). thumb*.png are not stored (2026-12-19: the installer draws them, thumbinstall.h).

2026-12-20 ("CPR2", picture kind 4; CPR1 / kind 3 recipes are no longer read): fills for flat colour, the colour under alpha 0
is matched too (pictures are compared as full ARGB), placed layers may draw a few wrong pixels that later parts / leftovers
correct (overlaps, holes), the same layer offset again with other colours (palette cycles), whole sprites followed from a
found tile (neighbour codes, partly hidden ones drawn first), offsets found in the stage's other pictures tried too, and
every picture with any ROM or flat pixel is a kind 4 picture (no more size threshold: small sprites too).
2026-12-20 (later): picture kind 5 "decoded": pictures the game's own code draws (COTA sprite sheets, the MvC Control Room
monitors, the MSH Daily Bugle lights / Rocky Mountains rapids / Latverian still floor), rebuilt by following that code
(cps2decode.py, its data cps2decode_data.py; installer: cps2decode.h). Used only when it comes out exactly like the file.
2026-12-24: picture kind 6 = kind 4 + "masked blocks" (cps2mask.py: the parts of partly hidden / bent / recoloured art the matcher left
over, again from the ROM); pictures no stage.json names are not stored any more (old build leftovers; the folder keeps them); the
parts of a picture that is still the same are taken from the previous recipe in the out folder instead of searched again (the slow
part; set CPS2_FRESH=1 after changing analyse() or cps2mask.py).

File: "CPR2", u32 size of the body unpacked, u64 bytes of the stage on disk, u16 + UTF-8 stage name (stage.json "name"),
zlib stream of the body:
  u8 + arc name ("game_01.arc"), u8 + entry name ("bin\\xmcotau"), u32 package size, u32 crc32 of the unpacked package
  (IBIS: u32 parts at +4, {u32 offset, u32 size} at +8: part 0 = 68000 program, byte-swapped; part 1 = graphics)
  u16 layers, each: u32 table entry (68000 address), u8 tile px (8 / 16 / 32), u8 tiles per chunk side, u8 chunks per
     block side, u8 column-major chunks, u32 tile code offset
     The program's data: byte at 68000 address a = part0[a ^ 1]; u16 / u32 big-endian. Entry: u32 map, u32 blocks,
     u32 chunks; map: +4 u8 w, +5 u8 h (256 px blocks), +6 u8 block[w*h]; block b: u16 chunk[bc*bc] at blocks + b*bc*bc*2;
     chunk ch: {u16 code, u16 attr}[ct*ct] at chunks + ch*ct*ct*4 (index tx*ct+ty column-major, else ty*ct+tx).
     Tile pixels: code + offset = n; 8 px: bytes part1[n*64 + (column & 1)*4 + row*8 + 0..3]; 16 / 32 px: part1[n*size*size/2
     + row*size/2 + ...]; low nibble = left pixel; attr 0x20 flips x, 0x40 flips y; pen = 15 -> none, else (attr & 31)*16 + pixel.
  u32 files, each: u8 kind, u16 + UTF-8 name, then
   0 stored    u32 size, bytes
   4 picture   u16 w, u16 h (all positions below in picture pixels, (0, 0) top left; outside the picture = dropped)
     fills: u32 n, n x u32 colour; u32 runs, then columns: u32 gap (pixels since the end of the previous run, raster order),
        u32 length, u16 colour index. A run may go on into the next rows. (Flat colour only: runs of >= RUN equal pixels.)
     u16 placements, each: u16 layer, i32 dy, u32 dx, u16 n, n x {u16 pen, u32 colour}, mask: a bit per 8 x 8 block of the
        picture (ceil(h/8) rows of ceil(w/8), packed MSB first, whole bytes): pixel (x, y) of a marked block = layer pen at
        row y + dy, column (x + dx) mod layer width (rows outside the layer, pen none and pens not listed: left alone)
     u16 palettes, each 16 x u32 (pens 0-15; pen 15 colour 0 = pen 15 left alone, else drawn like the others)
     u32 blocks, then columns of n each: i32 (unit*4 + flip) as differences, i32 x as differences, i32 y as differences,
        u16 palette. Unit u of the graphics: u < N1 (= part1 size / 32): bytes part1[(u>>1)*64 + row*8 + (u&1)*4 + 0..3],
        else v = u - N1: part1[(v>>2)*128 + row*16 + (v&3)*4 + 0..3]; low nibble left. Flip 2 = upside down, 1 = mirrored.
        Pen 15: see the palette. Drawn in the file's order (blocks with hidden pixels first, then the rest by y, x).
     u32 runs, each: u16 layer, u32 offset in the layer (row * width + column), i32 x, i32 y, u16 length, u16 colour set: a row of pens
     u32 run colours, each: u16 colour set, u16 layer, u16 pen, u32 colour (sorted by set, layer, pen; every pen a run draws is listed)
     u8 leftover kind (0 none, 1 u8 index, 2 u16 index, 4 u32 index) [, u32 n, n x u32 colours, w*h index]
        (index 0 = left alone, k > 0 = colour k-1; that colour may be 0: a hole punched into what was drawn)
   6 picture   as 4, with the masked blocks between the run colours and the leftovers: u16 palettes, each 16 x u32 (0 = none);
     u32 blocks, then columns of n each: i32 (unit*4 + flip) as differences, i32 x, i32 y as differences, u16 palette, 8 bytes mask
     (a row each, top first, MSB = left): the pixels of the block (as shown, after the flip) that are drawn; pen 15 is never in it.
   7 picture   as 6, and after the leftovers: u16 cells, each: u16 x, y, w, h, u16 ax, ay, u16 bx, by, u16 n, n x {u32 colour a, u32 colour b,
     u32 colour}: a frame that fades from one frame of the sheet into another: a pixel gets the colour listed for the two pixels at the
     same place of the cells a and b (as they are now); a pair that isn't listed: left alone.
   5 decoded   u16 w, u16 h, u8 decoder, u32 n, n bytes: the decoder's data (cps2decode.py has the decoders and formats)
   Colours are u32 ARGB (a pixel with alpha 0 keeps its colour). Drawn in that order onto a picture of 0s (A R G B = 0 0 0 0).
"""
import hashlib, json, multiprocessing as mp, os, re, shutil, struct, sys, tempfile, zlib
import numpy as np
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import cps2decode, cps2mask
from gamepath import game_dir, backup_dir   # finds the game through Steam (or MVC2_GAME)
GAME =game_dir()
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
PREFIX = {"xmcota": ("game_01.arc", "xmcotau"), "msh": ("game_11.arc", "mshh"), "xvsf": ("game_21.arc", "xmvsfu"),
          "mvs": ("game_31.arc", "mshvsfu"), "mvc": ("game_41.arc", "mvscu")}
INDEX_VER = 1   # bump when hashing / pen_grid change (the cached indexes are remade)


def game_of(stage_id):
    return PREFIX.get(stage_id.split("-")[0])


# ---------------------------------------------------------------- the player's ROM package
def package(game, arc, rom):
    d = open(os.path.join(game, "nativeDX11x64", "arc", "pc", arc), "rb").read()
    assert d[:4] == b"ARC\0"
    for i in range(struct.unpack_from("<H", d, 6)[0]):
        b = 8 + i * 80
        if d[b:b + 64].split(b"\0")[0] == ("bin\\" + rom).encode():
            cs, ds, off = struct.unpack_from("<III", d, b + 68)
            p = zlib.decompressobj().decompress(d[off:off + cs])
            assert p[:4] == b"IBIS" and len(p) == ds & 0x1FFFFFFF, "bad package " + rom
            return p
    raise KeyError(rom)


def parts(p):
    n = struct.unpack_from("<I", p, 4)[0]
    s = [struct.unpack_from("<II", p, 8 + 8 * i) for i in range(n)]
    prog = p[s[0][0]:s[0][0] + s[0][1]]
    sw = bytearray(len(prog)); sw[0::2] = prog[1::2]; sw[1::2] = prog[0::2]
    return bytes(sw), np.frombuffer(p, np.uint8, s[1][1], s[1][0])


def layer_params(rom):
    import cotarom, cps2stage
    g = cotarom.GAMES[rom]; out = []
    for st in range(g["stages"]):
        for l in ("s1", "s2", "s3"):
            tpx, ct, bc = cotarom.GEOM[l]
            out.append((g["layers"][l] + st * 16, tpx, ct, bc, int(g["colmajor"]), cps2stage.LAYERS[l][3] + g.get("codebase", {}).get(l, 0)))
    return out


def pen_grid(ps, G, prm):
    """A whole ROM layer as pens (rows x columns of pixels, u16; 0xFFFF = none), or None. ps = the program as the 68000 sees it (parts())."""
    entry, tpx, ct, bc, colmajor, codeoff = prm
    try:
        u16 = lambda a: ps[a] << 8 | ps[a + 1]
        u32 = lambda a: u16(a) << 16 | u16(a + 2)
        m, blocks, chunks = u32(entry), u32(entry + 4), u32(entry + 8)
        if m == 0: return None
        w, h = ps[m + 4], ps[m + 5]
        if not 0 < w * h <= 64: return None
        bt = ct * bc; csize = ct * ct * 4; bsize = bc * bc * 2
        codes = np.zeros((h * bt, w * bt), np.int64); attrs = np.zeros_like(codes)
        for by in range(h):
            for bx in range(w):
                b = ps[m + 6 + by * w + bx]
                for cy in range(bc):
                    for cx in range(bc):
                        ca = chunks + u16(blocks + b * bsize + (cy * bc + cx) * 2) * csize
                        for tx in range(ct):
                            for ty in range(ct):
                                a = (ca + ((tx * ct + ty) if colmajor else (ty * ct + tx)) * 4) & ~1
                                r, c = by * bt + cy * ct + ty, bx * bt + cx * ct + tx
                                codes[r, c] = u16(a); attrs[r, c] = u16(a + 2)
    except IndexError:
        return None
    n = codes + codeoff; cols = np.broadcast_to(np.arange(codes.shape[1]), codes.shape)
    if tpx == 8:
        base = n * 64 + (cols & 1) * 4; idx = base[..., None, None] + np.arange(8)[:, None] * 8 + np.arange(4)
    else:
        rb = tpx // 2; base = n * (rb * tpx); idx = base[..., None, None] + np.arange(tpx)[:, None] * rb + np.arange(rb)
    if idx.max() >= len(G): return None
    b = G[idx]; t = np.stack([b & 15, b >> 4], -1).reshape(*codes.shape, tpx, tpx)
    t = np.where(((attrs & 0x20) != 0)[..., None, None], t[..., ::-1], t)
    t = np.where(((attrs & 0x40) != 0)[..., None, None], t[..., ::-1, :], t)
    p = np.where(t == 15, 0xFFFF, (attrs & 31)[..., None, None] * 16 + t).astype(np.uint16)
    return p.transpose(0, 2, 1, 3).reshape(codes.shape[0] * tpx, -1)


def units(G):
    """Every 8 x 8 block of the graphics (stride 8: 8 / 16 px tiles, then stride 16: 32 px tiles) -> N x 8 x 8 pens."""
    u1 = G.reshape(-1, 8, 2, 4).transpose(0, 2, 1, 3).reshape(-1, 8, 4)
    u2 = G.reshape(-1, 8, 4, 4).transpose(0, 2, 1, 3).reshape(-1, 8, 4)
    q = np.concatenate([u1, u2])
    return np.stack([q & 15, q >> 4], -1).reshape(-1, 8, 8)


def unit_px(G, ids):
    """The same, for some units only (the rebuild's way)."""
    ids = np.asarray(ids, np.int64); n1 = len(G) // 32; lo = ids < n1; v = ids - n1
    base = np.where(lo, (ids >> 1) * 64 + (ids & 1) * 4, (v >> 2) * 128 + (v & 3) * 4)
    stride = np.where(lo, 8, 16)
    b = G[base[:, None, None] + np.arange(8)[None, :, None] * stride[:, None, None] + np.arange(4)]
    return np.stack([b & 15, b >> 4], -1).reshape(-1, 8, 8)


# ---------------------------------------------------------------- the search (cota_trace3.py's, unchanged in substance)
rg = np.random.default_rng(5); WH = rg.integers(1, 2**63, (8, 7), dtype=np.uint64); WV = rg.integers(1, 2**63, (7, 8), dtype=np.uint64)
MINE = 14
W = 16; KW = np.random.default_rng(9).integers(1, 2**63, (W, W), dtype=np.uint64)


def hsh(t):
    h = t[:, :, 1:] != t[:, :, :-1]; v = t[:, 1:] != t[:, :-1]
    out = np.zeros(len(t), np.uint64); n = np.zeros(len(t), np.uint16)
    for y in range(8):
        for x in range(7): out += h[:, y, x] * WH[y, x]; n += h[:, y, x]
    for y in range(7):
        for x in range(8): out += v[:, y, x] * WV[y, x]; n += v[:, y, x]
    return out, n


def winhash(a):       # a: h x w -> hash of the "which pixels are equal" pattern of every 16 px run, independent of the colours
    h, w = a.shape; H = np.zeros((h, w - W + 1), np.uint64); new = np.zeros((h, w - W + 1), np.uint8); ed = np.zeros((h, w - W + 1), np.uint8)
    for k in range(1, W):
        cur = a[:, k:k + w - W + 1]; found = np.zeros(cur.shape, bool)
        for d in range(1, k + 1):
            e = (a[:, k - d:k - d + w - W + 1] == cur) & ~found; H += e * KW[k, d]; found |= e
            if d == 1: ed += ~e
        new += ~found
    return H, new + 1, ed


def build_index(pkg, rom, path):
    """Hash index of every 8 x 8 graphics block (4 flips) and every 16 px run of every stage layer -> path (.npz + _U.npy)."""
    ps, G = parts(pkg); U = units(G); H = []; I = []
    for f in range(4):
        t = U[:, ::-1] if f & 2 else U
        t = t[:, :, ::-1] if f & 1 else t
        for k in range(0, len(t), 1 << 18):
            h, n = hsh(t[k:k + (1 << 18)]); ok = np.nonzero(n >= MINE)[0]; H.append(h[ok]); I.append((ok + k) * 4 + f)
    H = np.concatenate(H); I = np.concatenate(I).astype(np.int64); o = np.argsort(H, kind="stable"); H, I = H[o], I[o]
    LH = []; LI = []; off = 0; flat = []; meta = []; prms = []
    for prm in layer_params(rom):
        a = pen_grid(ps, G, prm)
        if a is None or a.shape[1] < W: continue
        h, n, e = winhash(a); y, x = np.nonzero((n >= 4) & (e >= 6)); LH.append(h[y, x]); LI.append(off + y * a.shape[1] + x)
        meta.append((off, a.shape[0], a.shape[1])); flat.append(a.ravel()); off += a.size; prms.append(prm)
    LH = np.concatenate(LH); LI = np.concatenate(LI); o = np.argsort(LH, kind="stable")
    np.save(path + "_U.npy", U); cps2mask.row_index(G, path); np.save(path + "_W.npy", cps2mask.words(ps))
    np.savez(path + ".npz", H=H, I=I, LH=LH[o], LI=LI[o], F=np.concatenate(flat), M=np.array(meta, np.int64), P=np.array(prms, np.int64))
    print("  index %s: %d blocks, %d layers" % (rom, len(H), len(prms)), flush=True)


_s = {}
def _init(path):
    z = np.load(path + ".npz"); _s.update({k: z[k] for k in z.files}); _s["U"] = np.load(path + "_U.npy", mmap_mode="r")
    for k in ("k", "i", "W"): _s["row_" + k] = np.load(path + "_%s.npy" % k, mmap_mode="r")
    if os.name == "nt":      # (a long job next to whatever else the PC does)
        import ctypes; k32 = ctypes.windll.kernel32; k32.GetCurrentProcess.restype = ctypes.c_void_p; k32.SetPriorityClass(ctypes.c_void_p(k32.GetCurrentProcess()), 0x4000)


def third(arg):
    """Masked blocks, then more layer rows, over what a picture still has left (cps2mask.py) -> its parts with "blocks", "bpals"."""
    r, sp, cells = arg; F, M = _s["F"], _s["M"]; n0 = int(r["left"].sum()); r["pairs"] = cps2mask.pairs(r, cells)
    B, bp = cps2mask.fill(r, sp, _s["U"], _s["row_k"], _s["row_i"], _s["row_W"])
    for uf, x, y, pi, m in B:
        yy, xx = np.nonzero(np.unpackbits(np.frombuffer(m, np.uint8)).reshape(8, 8)); assert r["left"][yy + y, xx + x].all(); r["left"][yy + y, xx + x] = False
    cps2mask.rows(r, lambda mi: F[M[mi, 0]:M[mi, 0] + M[mi, 1] * M[mi, 2]].reshape(M[mi, 1], M[mi, 2]))
    r["blocks"], r["bpals"] = B, bp; r["rom"] += n0 - int(r["left"].sum()); r["hidden"] = int((r["left"] & (r["full"] >> 24 == 0)).sum()); return r


def unit(U, uf):
    t = U[uf >> 2]; t = t[::-1] if uf & 2 else t; return t[:, ::-1] if uf & 1 else t


RUN = 8   # a "fill": at least this many equal pixels in a row (flat colour: sky, backdrops, hidden colour under alpha 0)


def flat_base(c):
    """The fill colour of every pixel that lies in a run of >= RUN equal non-0 pixels of its row, else 0."""
    h, w = c.shape; st = np.ones((h, w), bool); st[:, 1:] = c[:, 1:] != c[:, :-1]
    rid = np.cumsum(st.ravel()) - 1; n = np.bincount(rid)
    return np.where((n[rid] >= RUN).reshape(h, w) & (c != 0), c, 0).astype(np.uint32)


def bsum(m, H8, W8):
    b = np.zeros((H8 * 8, W8 * 8), np.int32); b[:m.shape[0], :m.shape[1]] = m
    return b.reshape(H8, 8, W8, 8).sum((1, 3))


def expand(g, h, w):
    return np.repeat(np.repeat(g, 8, 0), 8, 1)[:h, :w]


def render(w, h, fills, place, pals, tiles, runs, rp, grid, px_of):
    """Fills, then placed layers, graphics blocks and layer rows (the format's order, without the leftovers) -> (ARGB h x w,
    drawn: the pixels a ROM part wrote). grid(layer) -> its pens (2-D); px_of(units) -> n x 8 x 8 pens. rebuild() uses it too."""
    o = np.zeros(h * w, np.uint32)
    fc, fs, fn, fk = fills
    for s, n, k in zip(fs, fn, fk): o[s:s + n] = fc[k]
    o = o.reshape(h, w); dr = np.zeros((h, w), bool)
    for li, dy, dx, good, P in place:
        lut = np.zeros(65536, np.uint32); listed = np.zeros(65536, bool)   # (a pen not listed: left alone)
        if P: lut[np.array(list(P.keys()), np.int64)] = np.array(list(P.values()), np.uint32); listed[np.array(list(P.keys()), np.int64)] = True
        g = grid(li); lh, lw = g.shape
        yy, xx = np.nonzero(expand(good, h, w)); sy = yy + dy; k = (sy >= 0) & (sy < lh)
        yy, xx, sy = yy[k], xx[k], sy[k]; pn = g[sy, (xx + dx) % lw]; k = listed[pn]; o[yy[k], xx[k]] = lut[pn[k]]; dr[yy[k], xx[k]] = True
    if len(tiles):
        t = np.asarray(tiles, np.int64).reshape(-1, 4); uf = t[:, 0]
        px = px_of(uf >> 2)
        px = np.where((uf & 2 != 0)[:, None, None], px[:, ::-1], px); px = np.where((uf & 1 != 0)[:, None, None], px[:, :, ::-1], px)
        for e, x, y, pi in zip(px, t[:, 1].tolist(), t[:, 2].tolist(), t[:, 3].tolist()):
            y0, y1, x0, x1 = max(y, 0), min(y + 8, h), max(x, 0), min(x + 8, w)
            if y0 >= y1 or x0 >= x1: continue
            e = e[y0 - y:y1 - y, x0 - x:x1 - x]; s = (e != 15) | (pals[pi][15] != 0); z = o[y0:y1, x0:x1]; z[s] = pals[pi][e][s]; dr[y0:y1, x0:x1] |= s
    for li, s0, x, y, n, si in runs:
        row = grid(li).ravel()[s0:s0 + n]; assert len(row) == n
        for k, v in enumerate(row.tolist()):
            if v != 0xFFFF and 0 <= y < h and 0 <= x + k < w: o[y, x + k] = rp[(si, li, v)]; dr[y, x + k] = True
    return o, dr


def make_fills(need, base, block):
    """Runs (raster order, may cross rows) of one colour over the pixels that need a fill; they may pass over pixels a ROM part
    or a leftover draws later, never over a 'block' pixel (one that must stay 0). -> (colours, starts, lengths, colour index)."""
    idx = np.flatnonzero(need)
    if not len(idx): return (np.zeros(0, np.uint32), [], [], [])
    col = base.ravel()[idx]; B = np.concatenate([[0], np.cumsum(block.ravel())])
    brk = np.ones(len(idx), bool); brk[1:] = (col[1:] != col[:-1]) | (B[idx[1:]] != B[idx[:-1] + 1])
    g = np.cumsum(brk) - 1; first = idx[brk]; last = np.zeros(len(first), np.int64); np.maximum.at(last, g, idx)
    fc, fk = np.unique(col[brk], return_inverse=True)
    return fc.astype(np.uint32), first.tolist(), (last - first + 1).tolist(), fk.ravel().tolist()


HOLES = True   # a placed layer may cover pixels that must stay 0 (holes punched into it: cracks); a leftover 0 restores them
GROW = 2     # a neighbour graphics tile joins a sprite when 1 / GROW of its pixels are right (the rest hidden or fixed later)
KEYS = 200   # layer offsets tried per picture (most voted first; strips of frames have many)


def analyse(arg):
    """One picture (path, or (path, extra layer offsets to try)) -> its parts (see the file format)."""
    p, extra = (arg, ()) if isinstance(arg, str) else arg
    H, I, U, LH, LI, F, M = (_s[k] for k in ("H", "I", "U", "LH", "LI", "F", "M")); N1 = len(U) // 2
    im = np.array(Image.open(p).convert("RGBA")).astype(np.uint32); h0, w0 = im.shape[:2]
    full = im[..., 3] << 24 | im[..., 0] << 16 | im[..., 1] << 8 | im[..., 2]
    c = np.pad(full, 16); h, w = c.shape; op = c != 0; cov = np.zeros_like(op); base = flat_base(c)
    hard = np.zeros_like(op)   # right by a placed layer or a block drawn early (later blocks with hidden pixels must not draw over it)
    H8, W8 = -(-h // 8), -(-w // 8)
    eh = c[:, 1:] != c[:, :-1]; ev = c[1:] != c[:-1]; hh = np.zeros((h - 7, w - 7), np.uint64); nn = np.zeros((h - 7, w - 7), np.uint16)
    for y in range(8):
        for x in range(7): e = eh[y:y + h - 7, x:x + w - 7]; hh += e * WH[y, x]; nn += e
    for y in range(7):
        for x in range(8): e = ev[y:y + h - 7, x:x + w - 7]; hh += e * WV[y, x]; nn += e
    ys, xs = np.nonzero(nn >= MINE); q = hh[ys, xs]; lo = np.searchsorted(H, q); ok = lo < len(H); ok[ok] = H[lo[ok]] == q[ok]
    ys, xs, q, lo = ys[ok], xs[ok], q[ok], lo[ok]; hi = np.searchsorted(H, q, "right")
    ph = (ys % 8) * 8 + xs % 8; cnt = np.bincount(ph, minlength=64); order = np.lexsort((xs, ys, -cnt[ph])); pals = []; tiles = []

    def mp_(uf, y, x, o15=False):     # pen 15 = left alone: what is under it (a fill or nothing) must be right (o15: drawn too)
        m = {}
        for pen, col, b in zip(unit(U, uf).ravel().tolist(), c[y:y + 8, x:x + 8].ravel().tolist(), base[y:y + 8, x:x + 8].ravel().tolist()):
            if pen == 15 and not o15:
                if col != b: return None
            elif col == 0 or m.setdefault(pen, col) != col: return None
        return m
    # ---- whole ROM layers at their place (offset voted by 16 px runs), colours learned per placement; a block may be drawn
    # with a few wrong pixels (fixed by what comes later, a leftover 0 for a hole) as long as it breaks nothing already right
    place = []
    hw, nw, ew = winhash(c); wy, wx = np.nonzero((nw >= 4) & (ew >= 6)); wq = hw[wy, wx]; wl = np.searchsorted(LH, wq); keys = []; src = []
    for j in range(12):
        k = np.minimum(wl + j, len(LH) - 1); g = np.nonzero(LH[k] == wq)[0]; i = LI[k[g]]; mi = np.searchsorted(M[:, 0], i, "right") - 1; o_ = i - M[mi, 0]; lw = M[mi, 2]
        keys.append((mi.astype(np.int64) << 40) | ((o_ // lw - wy[g] + (1 << 19)).astype(np.int64) << 20) | ((o_ % lw - wx[g]) % lw)); src.append(g)
    keys = np.concatenate(keys); src = np.concatenate(src); u_, inv, cn = np.unique(keys, return_inverse=True, return_counts=True); YY, XX = np.arange(h), np.arange(w)

    def try_key(mi, dy, dx, hm):     # a layer at an offset (padded picture), up to 4 times with other colours (palette cycles, fades)
        nonlocal cov, hard
        o_, lh, lw = M[mi].tolist(); sy = YY + dy; oky = (sy >= 0) & (sy < lh)
        if not oky.any(): return
        A = np.full((h, w), 0xFFFF, np.uint16); A[oky] = F[o_:o_ + lh * lw].reshape(lh, lw)[sy[oky]][:, (XX + dx) % lw]
        want = A != 0xFFFF
        for rep in range(4):
            lut = np.zeros(65536, np.uint32); have = np.zeros(65536, bool)
            for m_ in (hm, None):
                z = (op & ~cov & want) if m_ is None else (m_ & op & ~cov & want); v = (A[z].astype(np.uint64) << np.uint64(32)) | c[z].astype(np.uint64)
                if not len(v): continue
                a_, b_ = np.unique(v, return_counts=True); q_ = np.argsort(b_, kind="stable"); pn = (a_[q_] >> np.uint64(32)).astype(np.int64); nw_ = ~have[pn]
                lut[pn[nw_]] = (a_[q_] & np.uint64(0xFFFFFFFF)).astype(np.uint32)[nw_]; have[pn] = True
            drawn = have[A]; match = drawn & (lut[A] == c); newm = match & ~cov; unfix = drawn & ~match & (cov if HOLES else (cov | ~op))
            good = (bsum(unfix, H8, W8) == 0) & (bsum(newm, H8, W8) > 0) & (2 * bsum(match, H8, W8) >= bsum(drawn, H8, W8))
            mk = expand(good, h, w) & newm
            if mk.sum() < min(400, max(16, int(0.2 * (op & ~cov).sum()))): break
            pens = np.unique(A[expand(good, h, w) & drawn]); place.append((int(mi), dy + 16, (dx + 16) % lw, good, {int(p_): int(lut[p_]) for p_ in pens})); cov |= mk; hard |= mk
    tried = set()
    for ki in np.argsort(-cn)[:KEYS]:
        if cn[ki] < 24: break
        key = int(u_[ki]); mi = key >> 40; dy = ((key >> 20) & 0xFFFFF) - (1 << 19); dx = key & 0xFFFFF
        hm = np.zeros((h, w), bool); g = src[inv == ki]
        for k in range(W): hm[wy[g], wx[g] + k] = True
        try_key(mi, dy, dx, hm); tried.add((mi, dy, dx))
    for mi, dy, dx in extra:         # offsets found in the stage's other pictures (lights, glints, other frames)
        if not (op & ~cov).any(): break
        dy -= 16; dx = (dx - 16) % int(M[mi, 2])
        if (mi, dy, dx) not in tried: tried.add((mi, dy, dx)); try_key(mi, dy, dx, None)

    under = []      # graphics blocks drawn with some wrong pixels (what comes later fixes them): drawn first, in this order

    def grow(T, fl, tx0, ty0, pi):       # a whole 16 x 16 graphics tile at (tx0, ty0) (pen 15 = don't care; others may be hidden) -> added?
        P = pals[pi]; got = []; cnt = {}
        for ry in (0, 1):
            for rx in (0, 1):
                uf = (4 * T + 2 * ry + rx) * 4 + fl; x = tx0 + 8 * ((1 - rx) if fl & 1 else rx); y = ty0 + 8 * ((1 - ry) if fl & 2 else ry)
                if x < 0 or y < 0 or x + 8 > w or y + 8 > h: continue
                t = unit(U, uf); s = (t != 15) | (15 in P)
                if not s.any(): continue
                got.append((uf, x, y, s, t))
                for pen, col in zip(t[s].tolist(), c[y:y + 8, x:x + 8][s].tolist()):
                    if pen not in P and col: cnt[(pen, col)] = cnt.get((pen, col), 0) + 1
        if not got: return False
        m = {}
        for (pen, col), n_ in sorted(cnt.items(), key=lambda e: e[1]): m[pen] = col
        Q = np.zeros(16, np.uint32)
        for k_, v_ in list(m.items()) + list(P.items()): Q[k_] = v_
        tot = ok_ = 0; units_ = []
        for uf, x, y, s, t in got:
            cc = c[y:y + 8, x:x + 8]; cv = cov[y:y + 8, x:x + 8]; mt = s & (Q[t] == cc) & (cc != 0)
            if (s & ~mt & (hard[y:y + 8, x:x + 8] | (cc == 0))).any(): return False   # (hidden behind a block drawn later: fine)
            tot += int(s.sum()); ok_ += int(mt.sum()); units_.append((uf, x, y, mt, int((mt & ~cv).sum()), bool((s & ~mt).any())))
        if ok_ < max(8, tot // GROW) or not any(u[4] for u in units_): return False
        P.update(m)
        for uf, x, y, mt, n_, broken in units_:
            if not n_: continue
            (under if broken else tiles).append((uf, x - 16, y - 16, pi)); cov[y:y + 8, x:x + 8] |= mt
            if broken: hard[y:y + 8, x:x + 8] |= mt
        return True

    seen = set()
    def flood(T, fl, tx0, ty0, pi):      # the sprite around it: neighbour tiles are code +-1 (low 4 bits wrap) / +-16
        todo = [(T, fl, tx0, ty0)]
        while todo:
            T, fl, tx0, ty0 = todo.pop()
            for ddx, ddy in ((16, 0), (-16, 0), (0, 16), (0, -16)):
                if ddx: st = 1 if (ddx > 0) != bool(fl & 1) else -1; cand = {(T & ~15) | ((T + st) & 15), T + st}
                else: cand = {T + (16 if (ddy > 0) != bool(fl & 2) else -16)}
                for T2 in cand:
                    k = (T2, fl, tx0 + ddx, ty0 + ddy)
                    if T2 < 0 or 4 * T2 + 3 >= N1 or k in seen: continue
                    seen.add(k)
                    if grow(T2, fl, tx0 + ddx, ty0 + ddy, pi): todo.append(k)
    for k in order:
        y, x = int(ys[k]), int(xs[k])
        if not (op[y:y + 8, x:x + 8] & ~cov[y:y + 8, x:x + 8]).any(): continue
        hit = None
        for o15 in (False, True):      # (then pen 15 drawn too: a tile sheet shown with its "see-through" colour)
            for j in range(lo[k], min(hi[k], lo[k] + 64)):
                uf = int(I[j]); m = mp_(uf, y, x, o15)
                if m is not None and (not o15 or 15 in m): hit = uf; break
            if hit is not None: break
        if hit is None: continue
        for pi, P in enumerate(pals):
            if (15 in P) == (15 in m) and all(P.get(a, v) == v for a, v in m.items()): P.update(m); break
        else: pi = len(pals); pals.append(dict(m))
        tiles.append((hit, x - 16, y - 16, pi)); cov[y:y + 8, x:x + 8] = True
        u = hit >> 2; fl = hit & 3; P = pals[pi]          # the rest of the same 16 x 16 / 32 x 32 tile (its flat parts too)
        n = 2 if u < N1 else 4; r0 = u - (0 if n == 2 else N1); g = r0 // (n * n) * (n * n); ry, rx = divmod(r0 - g, n)
        for ty in range(n):
            for tx in range(n):
                yy = y + (ty - ry) * 8 * (-1 if fl & 2 else 1); xx = x + (tx - rx) * 8 * (-1 if fl & 1 else 1)
                if yy < 0 or xx < 0 or yy + 8 > h or xx + 8 > w or not (op[yy:yy + 8, xx:xx + 8] & ~cov[yy:yy + 8, xx:xx + 8]).any(): continue
                v = ((g + ty * n + tx) + (0 if n == 2 else N1)) * 4 + fl; m = mp_(v, yy, xx, 15 in P)
                if m is None or any(P.get(a, b) != b for a, b in m.items()): continue
                P.update(m); tiles.append((v, xx - 16, yy - 16, pi)); cov[yy:yy + 8, xx:xx + 8] = True
        if n == 2:
            T = u >> 2; seen.add((T, fl, x - 8 * ((1 - rx) if fl & 1 else rx), y - 8 * ((1 - ry) if fl & 2 else ry)))
            flood(T, fl, x - 8 * ((1 - rx) if fl & 1 else rx), y - 8 * ((1 - ry) if fl & 2 else ry), pi)
    runs = []; sets = []      # rows bent by the floor / sea scroll; each row with one of the colour sets (palette cycle frames)
    if (op & ~cov).any():
        ys, xs = np.nonzero((nw >= 4) & (ew >= 6)); q = hw[ys, xs]; lo = np.searchsorted(LH, q); ok = lo < len(LH); ok[ok] = LH[lo[ok]] == q[ok]
        for y, x, l0, q0 in zip(ys[ok].tolist(), xs[ok].tolist(), lo[ok].tolist(), q[ok]):
            if not (op[y, x:x + W] & ~cov[y, x:x + W]).any(): continue
            best = None
            for j in range(l0, min(l0 + 24, len(LH))):
                if LH[j] != q0: break
                i = int(LI[j]); mi = int(np.searchsorted(M[:, 0], i, "right")) - 1; o, _, lw = M[mi].tolist(); sx = (i - o) % lw; rs = i - sx
                for si in list(range(max(0, len(sets) - 4), len(sets))) + [-1]:
                    R = sets[si] if si >= 0 else {}; m = {}

                    def put(k):
                        pen = int(F[rs + sx + k]); col = int(c[y, x + k])
                        if pen == 0xFFFF: return col == int(base[y, x + k])
                        if col == 0 or m.get(pen, col) != col or R.get((mi, pen), col) != col: return False
                        m[pen] = col; return True
                    if not all(put(k) for k in range(W)): continue
                    b = W
                    while x + b < w and sx + b < lw and put(b): b += 1
                    a_ = 0
                    while x + a_ - 1 >= 0 and sx + a_ - 1 >= 0 and put(a_ - 1): a_ -= 1
                    if best is None or b - a_ > best[0]: best = (b - a_, mi, rs + sx + a_, x + a_, m, si)
            if best:
                n, mi, s0, x0, m, si = best
                if si < 0: si = len(sets); sets.append({})
                sets[si].update({(mi, k): v for k, v in m.items()}); runs.append((mi, s0 - int(M[mi, 0]), x0 - 16, y - 16, n, si)); cov[y, x0:x0 + n] = True
    rp = {(si, mi, pen): v for si, S in enumerate(sets) for (mi, pen), v in S.items()}
    # ---- what the ROM parts draw, exactly as the rebuild does; the rest: fills (flat colour) and leftovers
    hb, wb = -(-h0 // 8), -(-w0 // 8)
    place = [(mi, dy, dx, good[2:2 + hb, 2:2 + wb].copy(), P) for mi, dy, dx, good, P in place]
    tiles = under + sorted((t for t in tiles if t[1] > -8 and t[2] > -8 and t[1] < w0 and t[2] < h0), key=lambda t: (t[2], t[1], t[0]))
    runs = [r_ for r_ in runs if 0 <= r_[3] < h0]
    pa = [np.array([P.get(i, 0) for i in range(16)], np.uint32) for P in pals]
    grid = lambda mi: F[M[mi, 0]:M[mi, 0] + M[mi, 1] * M[mi, 2]].reshape(M[mi, 1], M[mi, 2])
    o, dr = render(w0, h0, (np.zeros(0, np.uint32), [], [], []), place, pa, tiles, runs, rp, grid, lambda ids: U[np.asarray(ids)])
    b0 = base[16:-16, 16:-16]; nz = full != 0
    left = (dr & (o != full)) | (~dr & nz & (b0 == 0)); need = ~dr & nz & (b0 != 0)
    fills = make_fills(need, b0, ~dr & ~nz)
    return dict(w=w0, h=h0, fills=fills, place=place, pals=pals, tiles=tiles, runs=runs, rp=rp, left=left, full=full.astype(np.uint32),
                rom=int((dr & ~left).sum()), opaque=int(nz.sum()), fill=int(need.sum()), hidden=int((left & (im[..., 3] == 0)).sum()),
                rgba=im.astype(np.uint8))


# ---------------------------------------------------------------- recipe bytes
def s8(b): return struct.pack("<B", len(b)) + b
def s16(b): return struct.pack("<H", len(b)) + b


def picture_bytes(r, lmap):
    """r: analyse()'s parts; lmap: index layer -> recipe layer. -> a kind 4 picture (without the kind and name)."""
    w, h = r["w"], r["h"]; o = struct.pack("<HH", w, h)
    fc, fs, fn, fk = r["fills"]; fs = np.asarray(fs, np.int64); fn = np.asarray(fn, np.int64); assert len(fc) < 65536
    o += struct.pack("<I", len(fc)) + np.asarray(fc, "<u4").tobytes() + struct.pack("<I", len(fs))
    gap = fs - np.concatenate([[0], (fs + fn)[:-1]]) if len(fs) else fs
    o += gap.astype("<u4").tobytes() + fn.astype("<u4").tobytes() + np.asarray(fk, "<u2").tobytes()
    o += struct.pack("<H", len(r["place"]))
    for mi, dy, dx, good, P in r["place"]:
        o += struct.pack("<HiIH", lmap[mi], dy, dx, len(P)) + b"".join(struct.pack("<HI", k, v) for k, v in sorted(P.items()))
        o += np.packbits(good, axis=1).tobytes()
    o += struct.pack("<H", len(r["pals"])) + b"".join(struct.pack("<16I", *[P.get(i, 0) for i in range(16)]) for P in r["pals"])
    t = np.array(r["tiles"], np.int64).reshape(-1, 4)   # (drawn in this order: the ones with hidden pixels first)
    o += struct.pack("<I", len(t))
    for i in range(3): o += np.diff(t[:, i], prepend=0).astype("<i4").tobytes()
    o += t[:, 3].astype("<u2").tobytes()
    o += struct.pack("<I", len(r["runs"])) + b"".join(struct.pack("<HIiiHH", lmap[mi], s0, x, y, n, si) for mi, s0, x, y, n, si in r["runs"])
    o += struct.pack("<I", len(r["rp"])) + b"".join(struct.pack("<HHHI", si, lmap[mi], pen, v) for (si, mi, pen), v in sorted(r["rp"].items(), key=lambda e: (e[0][0], lmap[e[0][1]], e[0][2])))
    if kind_of(r) > 4:
        o += struct.pack("<H", len(r["bpals"])) + b"".join(struct.pack("<16I", *[P.get(i, 0) for i in range(16)]) for P in r["bpals"])
        t = np.array([b[:4] for b in r["blocks"]], np.int64).reshape(-1, 4); o += struct.pack("<I", len(t))
        for i in range(3): o += np.diff(t[:, i], prepend=0).astype("<i4").tobytes()
        o += t[:, 3].astype("<u2").tobytes() + b"".join(b[4] for b in r["blocks"])
    L = r["left"]
    end = b""
    if r.get("pairs"):
        end = struct.pack("<H", len(r["pairs"]))
        for c, a, b, T in r["pairs"]: end += struct.pack("<9H", *c, *a, *b, len(T)) + b"".join(struct.pack("<III", p, q, v) for (p, q), v in sorted(T.items()))
    if not L.any(): return o + b"\0" + end
    ls = np.unique(r["full"][L]); li = np.zeros(L.shape, np.int64); li[L] = np.searchsorted(ls, r["full"][L]) + 1
    lk, t_ = (1, "u1") if len(ls) < 256 else (2, "<u2") if len(ls) < 65536 else (4, "<u4")
    return o + struct.pack("<BI", lk, len(ls)) + ls.astype("<u4").tobytes() + li.astype(t_).tobytes() + end


def kind_of(r):
    return 7 if r.get("pairs") else 6 if r.get("blocks") else 4


class Rd:
    def __init__(s, b): s.b = b; s.o = 0
    def get(s, f):
        v = struct.unpack_from("<" + f, s.b, s.o); s.o += struct.calcsize("<" + f); return v
    def arr(s, t, n):
        v = np.frombuffer(s.b, t, n, s.o); s.o += v.nbytes; return v
    def raw(s, n):
        v = s.b[s.o:s.o + n]; assert len(v) == n; s.o += n; return v


def rebuild(blob, pkg, parts_out=None, raw_out=None):
    """The installer's job in Python (the reference for rebuild.h): {file name: bytes, or an RGBA array for a picture}."""
    assert blob[:4] == b"CPR2"
    size, _ = struct.unpack_from("<IQ", blob, 4); nl, = struct.unpack_from("<H", blob, 16)
    body = zlib.decompress(blob[18 + nl:]); assert len(body) == size
    r = Rd(body)
    r.raw(r.get("B")[0]); r.raw(r.get("B")[0]); psize, crc = r.get("II")
    assert len(pkg) == psize and zlib.crc32(pkg) == crc, "not the package the recipe was made from"
    ps, G = parts(pkg)
    grids = []
    for _ in range(r.get("H")[0]):
        g = pen_grid(ps, G, r.get("IBBBBI")); assert g is not None; grids.append(g)
    out = {}
    for _ in range(r.get("I")[0]):
        kind, = r.get("B"); name = r.raw(r.get("H")[0]).decode()
        if kind == 0: out[name] = r.raw(r.get("I")[0]); continue
        if kind == 5:
            w, h, sub = r.get("HHB"); o = cps2decode.render(sub, r.raw(r.get("I")[0]), ps, G, w, h)
            out[name] = np.stack([o >> 16 & 255, o >> 8 & 255, o & 255, o >> 24], -1).astype(np.uint8); continue
        assert kind in (4, 6, 7)
        w, h = r.get("HH"); hb, wb = -(-h // 8), -(-w // 8)
        fc = r.arr("<u4", r.get("I")[0]); n, = r.get("I")
        gap = r.arr("<u4", n).astype(np.int64); fn = r.arr("<u4", n).astype(np.int64); fk = r.arr("<u2", n)
        fs = np.cumsum(gap + np.concatenate([[0], fn[:-1]])) if n else gap
        assert all(s + l <= w * h for s, l in zip(fs.tolist(), fn.tolist())) and (fk < len(fc)).all()
        place = []
        for _ in range(r.get("H")[0]):
            li, dy, dx, n = r.get("HiIH"); P = dict(r.get("HI") for _ in range(n))
            good = np.unpackbits(r.arr("u1", hb * (-(-wb // 8))).reshape(hb, -1), axis=1)[:, :wb].astype(bool); place.append((li, dy, dx, good, P))
        pals = [np.array(r.get("16I"), np.uint32) for _ in range(r.get("H")[0])]
        n, = r.get("I"); uf = np.cumsum(r.arr("<i4", n).astype(np.int64)); tx = np.cumsum(r.arr("<i4", n).astype(np.int64))
        ty = np.cumsum(r.arr("<i4", n).astype(np.int64)); tp = r.arr("<u2", n).astype(np.int64)
        tiles = np.stack([uf, tx, ty, tp], 1) if n else []
        runs = [r.get("HIiiHH") for _ in range(r.get("I")[0])]
        rp = {}
        for _ in range(r.get("I")[0]): si, li, pen, v = r.get("HHHI"); rp[(si, li, pen)] = v
        o, dr = render(w, h, (fc, fs.tolist(), fn.tolist(), fk.tolist()), place, pals, tiles, runs, rp, lambda li: grids[li], lambda ids: unit_px(G, ids))
        bp = []; bl = []; prs = []
        if kind >= 6:
            bp = [np.array(r.get("16I"), np.uint32) for _ in range(r.get("H")[0])]; n, = r.get("I"); t = [np.cumsum(r.arr("<i4", n).astype(np.int64)) for _ in range(3)]
            t.append(r.arr("<u2", n).astype(np.int64)); mk = r.arr("u1", 8 * n).reshape(n, 8); bl = np.stack(t, 1)
            px = unit_px(G, t[0] >> 2); px = np.where((t[0] & 2 != 0)[:, None, None], px[:, ::-1], px); px = np.where((t[0] & 1 != 0)[:, None, None], px[:, :, ::-1], px)
            q, yy, xx = np.nonzero(np.unpackbits(mk, axis=1).reshape(n, 8, 8)); e = px[q, yy, xx]; assert (e != 15).all()
            o[t[2][q] + yy, t[1][q] + xx] = np.stack(bp)[t[3][q], e] if n else 0; dr[t[2][q] + yy, t[1][q] + xx] = True
        lk, = r.get("B"); L = np.zeros((h, w), np.uint8)
        if lk:
            tab = np.concatenate([[0], r.arr("<u4", r.get("I")[0])]).astype(np.uint32)
            L = r.arr({1: "u1", 2: "<u2", 4: "<u4"}[lk], w * h).reshape(h, w); o = np.where(L != 0, tab[L], o)
        if kind == 7:
            for _ in range(r.get("H")[0]):
                cx, cy, cw, ch, ax, ay, bx, by, n = r.get("9H"); T = {(p, q): v for p, q, v in (r.get("III") for _ in range(n))}; prs.append(((cx, cy, cw, ch), (ax, ay), (bx, by), T))
                A, B = o[ay:ay + ch, ax:ax + cw].astype(np.uint64), o[by:by + ch, bx:bx + cw].astype(np.uint64); k = A << np.uint64(32) | B; z = o[cy:cy + ch, cx:cx + cw]
                ks = np.array([p << 32 | q for p, q in sorted(T)], np.uint64); vs = np.array([T[e] for e in sorted(T)], np.uint32); j = np.minimum(np.searchsorted(ks, k), len(ks) - 1); hit = ks[j] == k
                z[hit] = vs[j[hit]]; dr[cy:cy + ch, cx:cx + cw] |= hit
        if parts_out is not None: parts_out[name] = dict(drawn=dr, left=L != 0)
        if raw_out is not None:     # (analyse()'s parts again, layers as the recipe numbers them)
            pd = lambda P: {i: int(v) for i, v in enumerate(P) if v}
            raw_out[name] = dict(w=w, h=h, fills=(fc, fs.tolist(), fn.tolist(), fk.tolist()), place=place, pals=[pd(P) for P in pals],
                                 tiles=[tuple(q) for q in np.asarray(tiles, np.int64).reshape(-1, 4).tolist()], runs=runs, rp=rp, left=L != 0, drawn=dr, full=o,
                                 blocks=[(*b, m.tobytes()) for b, m in zip(bl.tolist(), mk)] if kind >= 6 else [], bpals=[pd(P) for P in bp], pairs=prs, kind=kind)
        out[name] = np.stack([o >> 16 & 255, o >> 8 & 255, o & 255, o >> 24], -1).astype(np.uint8)
    assert r.o == len(body)
    return out


def layers_of(blob):
    """The layer records of a recipe, in its order."""
    r = Rd(zlib.decompress(blob[18 + struct.unpack_from("<H", blob, 16)[0]:])); r.raw(r.get("B")[0]); r.raw(r.get("B")[0]); r.get("II")
    return [r.get("IBBBBI") for _ in range(r.get("H")[0])]


def known_parts(blob, pkg, d, files, P):
    """{path: parts} of the pictures of stage folder d that are exactly what an older recipe rebuilds (P: this run's layer records)."""
    if not blob or blob[:4] != b"CPR2" or os.environ.get("CPS2_FRESH"): return {}
    raw = {}; out = {}
    try:
        rebuild(blob, pkg, raw_out=raw); num = {tuple(int(v) for v in p): i for i, p in enumerate(P)}; mi = [num[tuple(p)] for p in layers_of(blob)]
    except (AssertionError, KeyError, IndexError, struct.error, zlib.error): return {}
    for f in files:
        if f not in raw: continue
        r = raw[f]; im = np.array(Image.open(os.path.join(d, f)).convert("RGBA")); q = im.astype(np.uint32); full = q[..., 3] << 24 | q[..., 0] << 16 | q[..., 1] << 8 | q[..., 2]
        if full.shape != r["full"].shape or (full != r["full"]).any(): continue
        r["place"] = [(mi[p[0]], *p[1:]) for p in r["place"]]; r["runs"] = [(mi[p[0]], *p[1:]) for p in r["runs"]]
        r["rp"] = {(si, mi[li], pen): v for (si, li, pen), v in r["rp"].items()}; dr = r.pop("drawn"); nz = full != 0; r["full"] = full
        r.update(rgba=im, rom=int((dr & ~r["left"]).sum()), opaque=int(nz.sum()), fill=int((~dr & nz & ~r["left"]).sum()), hidden=int((r["left"] & (im[..., 3] == 0)).sum()))
        out[os.path.join(d, f)] = r
    return out


# ---------------------------------------------------------------- stages
def stage_files(d):
    """What makeinstaller.ps1 ships of a stage folder (its filter, as it was for these folders)."""
    txt = open(os.path.join(d, "stage.json"), "rb").read()
    if txt[:3] == b"\xef\xbb\xbf": txt = txt[3:]
    txt = txt.decode("utf-8", "replace"); names = set(); todo = [json.loads(txt)]
    while todo:      # (every string of stage.json)
        o = todo.pop()
        if isinstance(o, dict): todo += o.values()
        elif isinstance(o, list): todo += o
        elif isinstance(o, str): names.add(o.replace("\\", "/").split("/")[-1].lower())
    out = []
    for f in sorted(os.listdir(d)):
        if not os.path.isfile(os.path.join(d, f)) or os.path.splitext(f)[1].lower() not in (".json", ".png", ".obj", ".wav"): continue
        if re.search("bak|before", f, re.I) and f not in txt: continue
        if re.match(r"(?i)^layer-mx.*\.png$", f) and f not in txt: continue
        if re.match(r"(?i)^thumb.*\.png$", f): continue   # (2026-12-19: the selector pictures are drawn by the installer, thumbinstall.h)
        if f.lower().endswith(".png") and f.lower() not in names: continue   # (2026-12-24: old build leftovers no layer shows)
        out.append(f)
    return out


def cells_of(d, f):
    """The cells (x, y, w, h) of an animation sheet in play order, when stage.json lists their boxes."""
    with open(os.path.join(d, "stage.json"), encoding="utf-8-sig") as h: js = json.loads(h.read())
    for l in js.get("layers", []):
        b = l.get("boxes")
        if str(l.get("image", "")).lower() == f.lower() and b and l.get("frames", 0) >= 3:
            o = [i for i in l.get("order", range(len(b))) if i < len(b)]; return [tuple(int(v) for v in b[i][:4]) for i in dict.fromkeys(o)]
    return []


def stage_key(d, files, crc):
    h = hashlib.sha1(open(os.path.abspath(__file__), "rb").read()); h.update(b"%d %d" % (INDEX_VER, crc))
    for m in ("cps2decode.py", "cps2decode_data.py", "cps2mask.py"): h.update(open(os.path.join(HERE, m), "rb").read())
    for f in files: h.update(f.encode()); h.update(open(os.path.join(d, f), "rb").read())
    return h.hexdigest()


def same(want, got):
    if isinstance(got, np.ndarray): return want.shape == got.shape and (want == got).all()
    return want == got


def make_recipes(jobs, game, arc, rom, cache, pool_n=4, old=None):
    """jobs: [(stage folder, out.recipe)] of one game; old: {stage folder: its previous recipe} -> {stage folder: ok}."""
    pkg = package(game, arc, rom); crc = zlib.crc32(pkg)
    files = {d: stage_files(d) for d, _ in jobs}
    pics = [os.path.join(d, f) for d, _ in jobs for f in files[d] if f.lower().endswith(".png") and not f.lower().startswith("thumb")]
    pics.sort(key=lambda p: -os.path.getsize(p))
    dec = {}; ps, G = parts(pkg)     # kind 5: a decoder that gives exactly the file (else the picture stays kind 4)
    for p in pics:
        k = cps2decode.find(os.path.basename(os.path.dirname(p)), os.path.basename(p))
        if k is None: continue
        im = np.array(Image.open(p).convert("RGBA")); h_, w_ = im.shape[:2]; o = cps2decode.render(k[0], k[1], ps, G, w_, h_)
        if same(im, np.stack([o >> 16 & 255, o >> 8 & 255, o & 255, o >> 24], -1).astype(np.uint8)): dec[p] = (k[0], k[1], im)
        else: print("  decoder %d doesn't give %s exactly: kind 4" % (k[0], p), flush=True)
    tmp =tempfile.mkdtemp(prefix="cps2idx-", dir=cache); ip = os.path.join(tmp, rom)   # (about 30 s to make, 330 MB: not kept)
    try:
        build_index(pkg, rom, ip)
        P = np.load(ip + ".npz")["P"]
        known = {}
        for d, _ in jobs: known.update(known_parts((old or {}).get(d), pkg, d, files[d], P))
        fresh = [p for p in pics if p not in known and p not in dec]; print("  %s: %d pictures, %d known from the older recipes, %d to search" % (rom, len(pics), len(known), len(fresh)), flush=True)
        with mp.Pool(pool_n, _init, (ip,)) as pool:
            res = dict(known); res.update(zip(fresh, pool.map(analyse, fresh, chunksize=1)))
            # pass 2: what is left may sit at a layer offset another picture of the stage was found at (lights, glints, frames)
            offs = {}
            for p_, r_ in res.items():
                for mi, dy, dx, good, _ in r_["place"]:
                    k_ = (os.path.dirname(p_), (int(mi), int(dy), int(dx))); offs[k_] = offs.get(k_, 0) + int(good.sum())
            again = []
            for p_, r_ in res.items():
                if p_ in known or not r_["left"].any(): continue
                own = {(int(mi), int(dy), int(dx)) for mi, dy, dx, _, _ in r_["place"]}
                ex = sorted(((n_, k_[1]) for k_, n_ in offs.items() if k_[0] == os.path.dirname(p_) and k_[1] not in own), reverse=True)[:40]
                if ex: again.append((p_, [k_ for _, k_ in ex]))
            for (p_, _), r2 in zip(again, pool.map(analyse, again, chunksize=1)):
                if r2["left"].sum() < res[p_]["left"].sum(): res[p_] = r2
            # pass 3 (2026-12-24): masked blocks, with every palette the stage's pictures were found with (cps2mask.py)
            sp = {}
            for d, _ in jobs:
                sp[d] = cps2mask.whole([Q for f in files[d] for r_ in [res.get(os.path.join(d, f))] if r_ for Q in cps2mask.palettes(r_) if len(Q) >= 4])
            last = sorted((p_ for p_, r_ in res.items() if r_.get("kind", 4) == 4 and p_ not in dec and (r_["left"] & (r_["full"] != 0)).any()), key=lambda p_: -int(res[p_]["left"].sum()))
            for p_, r_ in zip(last, pool.imap(third, ((res[q], sp[os.path.dirname(q)], cells_of(os.path.dirname(q), os.path.basename(q))) for q in last), chunksize=1)): res[p_] = r_
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    ok = {}; log = []
    for d, out in jobs:
        sid = os.path.basename(d); used = sorted({mi for f in files[d] for r in [res.get(os.path.join(d, f))] if r and use_rom(r)
                                                   and os.path.join(d, f) not in dec for mi in [p[0] for p in r["place"]] + [q[0] for q in r["runs"]]})
        lmap = {mi: i for i, mi in enumerate(used)}
        body = s8(arc.encode()) + s8(("bin\\" + rom).encode()) + struct.pack("<II", len(pkg), crc) + struct.pack("<H", len(used))
        body += b"".join(struct.pack("<IBBBBI", *[int(v) for v in P[mi]]) for mi in used) + struct.pack("<I", len(files[d]))
        st = dict(rom_pics=0, own_pics=0, other=0, rom_px=0, px=0, left_px=0, fill_px=0, hid_px=0, dec_pics=0); src = {}; disk = 0
        for f in files[d]:
            p = os.path.join(d, f); raw = open(p, "rb").read(); disk += len(raw); r = res.get(p)
            if p in dec:
                sub, data, im = dec[p]; pb = struct.pack("<HHBI", im.shape[1], im.shape[0], sub, len(data)) + data
                body += struct.pack("<BH", 5, len(f.encode())) + f.encode() + pb; src[f] = im; st["dec_pics"] += 1
                n_ = int((im.view("<u4") != 0).sum()); log.append((sid, f, 5, n_, n_, 0, 0, 0, len(zlib.compress(pb, 9))))
            elif r is not None and use_rom(r):
                pb = picture_bytes(r, lmap); body += struct.pack("<BH", 4, len(f.encode())) + f.encode() + pb; src[f] = r["rgba"]
                if kind_of(r) > 4: body = body[:-3 - len(f.encode()) - len(pb)] + struct.pack("<BH", kind_of(r), len(f.encode())) + f.encode() + pb
                st["rom_pics"] += 1; st["rom_px"] += r["rom"]; st["px"] += r["opaque"]; st["left_px"] += int(r["left"].sum())
                st["fill_px"] += r["fill"]; st["hid_px"] += r["hidden"]
                log.append((sid, f, 4, r["opaque"], r["rom"], r["fill"], int(r["left"].sum()), r["hidden"], len(zlib.compress(pb, 9))))
            else:
                body += struct.pack("<BH", 0, len(f.encode())) + f.encode() + struct.pack("<I", len(raw)) + raw; src[f] = raw
                st["own_pics" if f.lower().endswith(".png") else "other"] += 1
                if f.lower().endswith(".png"): log.append((sid, f, 0, -1, 0, 0, 0, 0, len(raw)))
        js = json.loads(open(os.path.join(d, "stage.json"), encoding="utf-8-sig").read())
        name = str(js.get("name", sid)).encode()
        blob = b"CPR2" + struct.pack("<IQ", len(body), disk) + s16(name) + zlib.compress(body, 9)
        got = rebuild(blob, pkg)
        bad = [f for f in files[d] if f not in got or not same(src[f], got[f])]
        print("%-28s %6d KB -> %5d KB  ROM pictures %3d (%.1f%% of their pixels from the ROM; fill %d px, left %d px, %d hidden), decoded %d, stored pictures %d, other files %d" % (
            sid, disk // 1024, len(blob) // 1024, st["rom_pics"], 100 * st["rom_px"] / max(1, st["px"]), st["fill_px"], st["left_px"], st["hid_px"],
            st["dec_pics"], st["own_pics"], st["other"]), flush=True)
        if bad: print("  NOT the same after a rebuild:", bad[:10]); ok[d] = False; continue
        open(out, "wb").write(blob); ok[d] = (crc, files[d])
    with open(os.path.join(os.path.dirname(os.path.abspath(jobs[0][1])), "cps2-pictures.tsv"), "a") as fo:   # (per picture: stage, file, kind, px, ROM px, fill px, leftover px, of them alpha 0, bytes)
        for row in log: fo.write("\t".join(map(str, row)) + "\n")
    return ok


def use_rom(r):
    return r["rom"] > 0 or r["fill"] > 0


def make_all(custom, out, game=GAME):
    os.makedirs(out, exist_ok=True); good = True
    for pre, (arc, rom) in PREFIX.items():
        stages = [os.path.join(custom, n) for n in sorted(os.listdir(custom)) if n.startswith(pre + "-") and not n.endswith("-test")
                  and os.path.exists(os.path.join(custom, n, "stage.json"))]
        if not stages: continue
        crc = zlib.crc32(package(game, arc, rom)); jobs = []; old = {}
        for d in stages:
            n = os.path.basename(d); key, rp = os.path.join(out, n + ".key"), os.path.join(out, n + ".recipe")
            k = stage_key(d, stage_files(d), crc)
            if os.path.exists(key) and os.path.exists(rp) and open(key).read() == k: print("%-28s unchanged" % n); continue
            if os.path.exists(rp): old[d] = open(rp, "rb").read(); os.remove(rp)
            if os.path.exists(key): os.remove(key)
            jobs.append((d, rp))
        if not jobs: continue
        for d, res in make_recipes(jobs, game, arc, rom, out, old=old).items():
            if res: open(os.path.join(out, os.path.basename(d) + ".key"), "w").write(stage_key(d, res[1], res[0]))
            else: good = False
    return good


def check(d, rebuilt):
    files = stage_files(d); bad = []; same_bytes = 0
    for f in files:
        p = os.path.join(rebuilt, f)
        if not os.path.exists(p): bad.append((f, "missing")); continue
        a, b = open(os.path.join(d, f), "rb").read(), open(p, "rb").read()
        if a == b: same_bytes += 1; continue
        if f.lower().endswith(".png") and same(np.array(Image.open(os.path.join(d, f)).convert("RGBA")), np.array(Image.open(p).convert("RGBA"))): continue
        bad.append((f, "differs"))
    extra = sorted(f for f in set(os.listdir(rebuilt)) - set(files) if not re.match(r"(?i)^thumb.*\.png$", f))   # (thumbs: the installer draws them)
    print("%-28s %3d files, %3d byte for byte, %s%s" % (os.path.basename(d), len(files), same_bytes, "all the same" if not bad else "DIFFERENT: %s" % bad[:8], "  extra: %s" % extra if extra else ""))
    return not bad and not extra


if __name__ == "__main__":
    a = sys.argv
    if len(a) < 4 or a[1] not in ("make", "all", "check"): sys.exit(__doc__)
    if a[1] == "all": ok = make_all(a[2], a[3], *a[4:5])
    elif a[1] == "check": ok = check(a[2], a[3])
    else:
        d = a[2]; arc, rom = game_of(os.path.basename(os.path.normpath(d))); out = os.path.abspath(a[3])
        cache = os.path.dirname(out)
        ok = all(make_recipes([(d, out)], a[4] if len(a) > 4 else GAME, arc, rom, cache, old={d: open(out, "rb").read()} if os.path.exists(out) else None).values())
    sys.exit(0 if ok else 1)

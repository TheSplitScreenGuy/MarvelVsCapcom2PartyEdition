# Offline MvC2 sprite / palette reader (Python port of the editor's CharData, src\editor\index.html).
# Reads the editor cache the DLL writes the first time the game runs: <game>\party_cache\editor\f_XXX.bin
# (character data = file 0xD1 + ch, animations = 0x10C + ch) and tiles.bin (tile order tables).
# Read-only; used by namedpalettes.py for previews and colour-usage counts.
import os, struct
from gamepath import game_dir, backup_dir   # finds the game through Steam (or MVC2_GAME)

GAME = game_dir()
CACHE = os.path.join(GAME, "party_cache", "editor")

NAMES = ["Ryu", "Zangief", "Guile", "Morrigan", "Anakaris", "Strider Hiryu", "Cyclops", "Wolverine", "Psylocke", "Iceman",
    "Rogue", "Captain America", "Spider-Man", "Hulk", "Venom", "Dr. Doom", "Tron Bonne", "Jill", "Hayato", "Ruby Heart",
    "SonSon", "Amingo", "Marrow", "Cable", "Abyss (1)", "Abyss (2)", "Abyss (3)", "Chun-Li", "Mega Man", "Roll",
    "Akuma", "B.B. Hood", "Felicia", "Charlie", "Sakura", "Dan", "Cammy", "Dhalsim", "M. Bison", "Ken",
    "Gambit", "Juggernaut", "Storm", "Sabretooth", "Magneto", "Shuma-Gorath", "War Machine", "Silver Samurai", "Omega Red", "Spiral",
    "Colossus", "Iron Man", "Sentinel", "Blackheart", "Thanos", "Jin", "Captain Commando", "Wolverine (Bone)", "Servbot"]

_tiles = None
def tiles(cache=CACHE):
    global _tiles
    if _tiles is None:
        with open(os.path.join(cache, "tiles.bin"), "rb") as f: _tiles = f.read()
    return _tiles

def twiddle(x, y, size):
    r = 0; b = 0
    while (1 << b) < size:
        r |= ((y >> b) & 1) << (2 * b) | ((x >> b) & 1) << (2 * b + 1); b += 1
    return r

def lz(src, si, out_len):
    o = bytearray(out_len); di = 0; flags = 0; bit = 0; end = len(src)
    while di < out_len and si < end:
        if bit == 0:
            flags = src[si]; si += 1; bit = 0x80
            if si >= end: break
        b = src[si]; si += 1
        if (flags & bit) == 0:
            o[di] = b; di += 1
        else:
            p = max(0, di - ((b >> 4) + 1)); n = b & 0xF
            o[di] = o[p]; di += 1; p += 1
            while True:
                if di >= out_len: break
                o[di] = o[p]; di += 1; p += 1
                if n == 0: break
                n -= 1
        bit >>= 1
    return o

class Char:
    def __init__(self, ch, cache=CACHE):
        self.id = ch
        with open(os.path.join(cache, "f_%03X.bin" % (0xD1 + ch)), "rb") as f: self.d = f.read()
        with open(os.path.join(cache, "f_%03X.bin" % (0x10C + ch)), "rb") as f: self.a = f.read()
        self.gfx_tbl, self.frm_tbl, self.pal_tbl = struct.unpack_from("<III", self.d, 0)
        self._gfx = {}
        self.T = tiles(cache)

    def u32(self, o): return struct.unpack_from("<I", self.d, o)[0] if o + 4 <= len(self.d) else 0
    def u16(self, o): return struct.unpack_from("<H", self.d, o)[0] if o + 2 <= len(self.d) else 0
    def au32(self, o): return struct.unpack_from("<I", self.a, o)[0] if 0 <= o and o + 4 <= len(self.a) else 0xFFFFFFFF

    def palette(self, p):   # absolute palette index -> 16 ARGB4444 words
        o = self.pal_tbl + p * 32
        return [self.u16(o + c * 2) for c in range(16)]

    def set_palettes(self, s):   # built-in colour set s (0..5) -> 8 palettes
        return [self.palette(s * 8 + i) for i in range(8)]

    def gfx(self, gi):
        if gi in self._gfx: return self._gfx[gi]
        r = None
        rec = self.gfx_tbl + self.u32(self.gfx_tbl + gi * 4)
        if rec + 4 <= len(self.d):
            uw, uh, pw, ph = (self.d[rec] * 8, self.d[rec + 1] * 8, self.d[rec + 2] * 8, self.d[rec + 3] * 8)
            nbytes = pw * ph // 2
            if 0 < nbytes <= 0x40000:
                buf = lz(self.d, rec + 4, nbytes)
                if ph < pw:
                    T = 32 if ph >= 32 else ph; rows = ph // T; k = rows if ph >= 32 else 1
                else:
                    T = 32 if pw >= 32 else pw; rows = ph // T; k = 8 + (pw // T if pw >= 32 else 1)
                order = self.T[k * 512: k * 512 + 512]
                idx = bytearray(pw * (ph + 2))
                tb = T * T // 2; nt = nbytes // tb
                tw = [[twiddle(x, y, T) for x in range(T)] for y in range(T)]
                for t in range(min(nt, 256)):
                    tx, ty = order[t * 2], order[t * 2 + 1]
                    base = t * tb
                    for y in range(T):
                        syup = (rows - ty) * T - y
                        if syup < 0 or syup > ph + 1: continue
                        row = tw[y]
                        for x in range(T):
                            i = row[x]; b = buf[base + (i >> 1)]
                            c = b >> 4 if i & 1 else b & 0xF
                            if not c: continue
                            sx = tx * T + x
                            if sx >= pw: continue
                            idx[syup * pw + sx] = c
                r = (uw, uh, pw, ph, idx)
        self._gfx[gi] = r
        return r

    def draw_frame(self, frame, w, h, ox, oy):
        """Index buffer (bytes per pixel = part palette << 4 | colour, as a list of ints)."""
        buf = [0] * (w * h)
        fr = self.frm_tbl + self.u32(self.frm_tbl + frame * 4)
        if fr + 2 > len(self.d): return buf
        count = self.u16(fr)
        if count > 200: return buf
        cx = cy = 0
        for k in range(count):
            pp = fr + 2 + k * 8
            if pp + 8 > len(self.d): break
            qx, qy, fl, gi = struct.unpack_from("<hhHH", self.d, pp)
            cx -= qx; cy -= qy
            g = self.gfx(gi)
            if not g: continue
            uw, uh, pw, ph, idx = g
            pal = (fl >> 4) & 0x3F; mx = fl & 0x8000; my = fl & 0x4000
            for syup in range(ph + 2):
                rowo = syup * pw
                for sx0 in range(pw):
                    c = idx[rowo + sx0]
                    if not c: continue
                    sx = uw - 1 - sx0 if mx else sx0
                    sy = ph - syup + 1 if my else syup
                    dx = ox + cx + sx; dy = oy + cy + sy
                    if 0 <= dx < w and 0 <= dy < h and not buf[dy * w + dx]:
                        buf[dy * w + dx] = (pal << 4) | c
        return buf

    def anims(self):
        set_ofs = 0x200 if self.id == 0x34 else 0x100
        L = len(self.a); groups = []; min_g = 1 << 60
        for g in range(256):
            o = set_ofs + g * 4
            if o >= min_g: break
            v = self.au32(o)
            if v == 0xFFFFFFFF or v >= L or v < set_ofs: break
            groups.append(v); min_g = min(min_g, v)
        out = []
        for gidx, start in enumerate(groups):
            end = min([v for v in groups if v > start], default=1 << 60)
            min_script = 1 << 60
            for an in range(512):
                o = start + an * 4
                if o >= end: break
                so = self.au32(o)
                if so == 0xFFFFFFFF or so >= L or so == 0: break
                min_script = min(min_script, so)
                if o >= min_script: break
                steps = []; seen = set(); p = so
                for _ in range(200):
                    if p + 20 > L or p in seen: break
                    seen.add(p)
                    dur, fl = self.a[p + 2], self.a[p + 3]
                    frame = struct.unpack_from("<I", self.a, p + 4)[0] & 0x7FFF
                    if dur: steps.append((frame, dur))
                    p += 20
                    if fl & 0x80:
                        j = self.au32(p)
                        if j == 0xFFFFFFFF or j >= L or not j or j in seen: break
                        p = j
                if steps: out.append((gidx, an, steps))
        return out

def argb_rgb(v):
    return (((v >> 8) & 15) * 17, ((v >> 4) & 15) * 17, (v & 15) * 17)

def render_rgba(char, buf, w, h, pals):
    """buf from draw_frame -> RGBA bytes; part palette p < 8 uses pals[p], others the built-in extra palettes."""
    out = bytearray(w * h * 4)
    lut = {}
    for i, v in enumerate(buf):
        if not v: continue
        if v not in lut:
            p, c = v >> 4, v & 15
            src = pals[p] if p < 8 else char.palette(40 + p)
            lut[v] = argb_rgb(src[c])
        r, g, b = lut[v]
        out[i * 4:i * 4 + 4] = bytes((r, g, b, 255))
    return bytes(out)

"""Derived pictures of the stage recipes (MVR1 kind 6, fix 5, 2026-12-20): gap pictures that were collaged from the
stage's own texture sheets are rebuilt from the player's game data the way their scripts made them (src\\tools\\
clocktowergaps\\ct_build.py, carnivalgaps\\cg_light.py / cg_build.py, swampgaps\\sg_build.py), with Pillow's and numpy's steps done
by pilport / detmath, which src\\installer\\mvr1derive.h mirrors step for step. What is ours (positions, shapes, random
numbers, drawn marks) is stored; a correction (target - computed, mod 256) makes the result the very file installed.
  record: u8 family, u32 n + params, u32 n + zlib(correction, h x w x 4) (n = 0: none)"""
import io, math, struct, zlib
import numpy as np
from PIL import Image, ImageDraw
import pilport as P
import detmath as D

# ------------------------------------------------------------------------------------------------- byte streams
class W:
    def __init__(s): s.b = bytearray()
    def put(s, f, *v): s.b += struct.pack("<" + f, *v); return s
    def arr(s, a, t): a = np.ascontiguousarray(a, t); s.b += a.tobytes(); return s
    def blob(s, b): s.put("I", len(b)); s.b += b; return s


class R:
    def __init__(s, b, o=0): s.b, s.o = b, o
    def get(s, f):
        v = struct.unpack_from("<" + f, s.b, s.o); s.o += struct.calcsize("<" + f); return v if len(v) > 1 else v[0]
    def arr(s, t, n):
        v = np.frombuffer(s.b, t, n, s.o); s.o += v.nbytes; return v
    def blob(s):
        n = s.get("I"); v = s.b[s.o:s.o + n]; s.o += n; return v


# ------------------------------------------------------------------------------------------------- inputs: game textures
def put_tex(w, rec):
    """rec: a kind-1 picture record (stagerecipe.picture_record bytes)"""
    w.blob(rec)


def get_tex(r, td, decode):
    rec = R(r.blob())
    off, tw, th, fmt, op, y0, y1 = rec.get("IHHBBHH")
    px = np.frombuffer(decode(td, {"w": tw, "h": th, "fmt": fmt, "off": off}), np.uint8).reshape(th, tw, 4).copy()
    if op == 1: px[..., 3] = 255
    elif op in (2, 3): px = px[y0:y1][::1 if op == 2 else -1]
    elif op == 4: px[..., 3] = rec.arr("u1", tw * th).reshape(th, tw)
    return px


def smooth(a, b, x):
    t = np.clip((x - a) / (b - a), 0, 1)
    return t * t * (3 - 2 * t)


def rgb_of(a):
    return np.ascontiguousarray(a[..., :3])


def with_alpha(rgb, al=None):
    al = np.full(rgb.shape[:2], 255, np.uint8) if al is None else al
    return np.concatenate([rgb, al[..., None]], -1).astype(np.uint8)


# ------------------------------------------------------------------------------------------------- 1 town (ct_build houses)
def run_town(r, td, dec):
    a, b = get_tex(r, td, dec), get_tex(r, td, dec)
    haze = np.array(r.get("3B"), np.uint8)
    LV = r.get("B")
    at = np.zeros((512 * LV, 1024, 3), np.uint8)
    for lv in range(LV):
        for n, t in enumerate((a, b)):
            im = P.resize(rgb_of(t), 512, 512, "lanczos")
            at[512 * lv:512 * lv + 512, 512 * n:512 * n + 512] = P.blend(im, np.broadcast_to(haze, im.shape), .05 + .15 * lv)
    return with_alpha(at)


# ------------------------------------------------------------------------------------------------- enlarge (ct_build)
def enlarge(a, k, soft):
    """a: float64 HxWx3 colours, k: bool HxW (True = clear) -> RGBA uint8, 4 x as big"""
    H, Wd = k.shape
    S = 4
    col, m = a.astype(float).copy(), (~k).astype(float)
    for _ in range(6):
        n, q = np.zeros_like(col), np.zeros_like(m)
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                n += np.roll(col * m[..., None], (dy, dx), (0, 1)); q += np.roll(m, (dy, dx), (0, 1))
        new = (m == 0) & (q > 0)
        col[new] = n[new] / q[new, None]; m[new] = 1
    C = P.resize(col.clip(0, 255).astype(np.uint8), Wd * S, H * S, "bicubic" if soft > 2 else "lanczos")
    A = P.gaussian_blur(P.resize(((~k) * 255).astype(np.uint8), Wd * S, H * S, "bicubic"), soft)
    A = A.astype(float) / 255
    return with_alpha(C, (smooth(.35, .75, A) * 255).astype(np.uint8))


def run_castle(r, td, dec):
    t = get_tex(r, td, dec)
    lim = r.get("B")
    a = t.astype(float)
    return enlarge(a[..., :3], a[..., 3] < lim, 2.6)


# ------------------------------------------------------------------------------------------------- 3 strip (ct_build)
def tile(r, td, dec):
    snow = r.get("B")
    t = get_tex(r, td, dec)[::-1]          # (FLIP_TOP_BOTTOM)
    x0, y0, x1, y1 = r.get("4H")
    if snow:
        a = t[y0:y1, x0:x1].astype(float)
        return enlarge(a[..., :3], a[..., 3] <= 100, 1.2)
    a = rgb_of(t)[y0:y1, x0:x1].astype(int)
    H, Wd = a.shape[:2]
    rr, g, b = a[..., 0], a[..., 1], a[..., 2]
    ref = a[0, 2]
    sky = (np.abs(a - ref).sum(2) < 60) | ((b > 195) & (b - rr > 48) & (b >= g))
    water = (b > 180) & (b - rr > 80)
    ok = sky | water
    k = np.zeros((H, Wd), bool)        # (the flood fill from the edges)
    st = [(y, x) for x in range(Wd) for y in (0, H - 1)] + [(y, x) for y in range(H) for x in (0, Wd - 1)]
    while st:
        y, x = st.pop()
        if 0 <= y < H and 0 <= x < Wd and not k[y, x] and ok[y, x]:
            k[y, x] = True
            st += [(y + 1, x), (y - 1, x), (y, x + 1), (y, x - 1)]
    return enlarge(a, k, 1.2)


def run_strip(r, td, dec):
    T = tile(r, td, dec)
    th, tw = T.shape[:2]
    Wd, H, end = r.get("3I")
    haze = np.array(r.get("3B"), float)
    hc = r.get("3B")
    top = r.arr("<u2", Wd)
    hill = (np.arange(H)[:, None] >= top[None, :]).astype(np.uint8) * 255
    hill = P.gaussian_blur(hill, 1.5)
    img = np.zeros((H, Wd, 4), np.uint8); img[..., :3] = haze.astype(np.uint8)
    hp = np.zeros((H, Wd, 4), np.uint8); hp[..., :3] = hc; hp[..., 3] = hill
    img = P.alpha_composite(img, hp)
    for _ in range(r.get("B")):
        px, flip, cut, nw, nh = r.get("iBHHH")
        t = T[:, ::-1] if flip else T
        t = t[:, cut:]
        t = P.resize_rgba(np.ascontiguousarray(t), nw, nh, "lanczos")
        c = np.zeros((H, Wd, 4), np.uint8)
        y = H - nh
        xa, xb = max(px, 0), min(px + nw, Wd)
        ya, yb = max(y, 0), min(y + nh, H)
        if xa < xb and ya < yb: c[ya:yb, xa:xb] = t[ya - y:yb - y, xa - px:xb - px]
        img = P.alpha_composite(img, c)
    a = img.astype(float)
    xs = np.arange(Wd)
    hz = (.14 + .62 * (1 - smooth(0, end * 1.02, xs))) * np.sqrt(1 - smooth(end * .93, end * 1.12, xs))
    a[..., :3] += (haze - a[..., :3]) * hz[None, :, None]
    yy = np.arange(H)[:, None] / H
    low = smooth(.80, 1., yy) * (1 - smooth(end * .9, end * 1.1, xs))[None]
    a[..., 3] *= 1 - low
    a[..., 3] *= smooth(0, 60, xs)[None]
    a[..., 3] *= np.clip(np.arange(H)[:, None] / 3., 0, 1)
    return a.clip(0, 255).astype(np.uint8)


# ------------------------------------------------------------------------------------------------- 4 gate (ct_build)
def overlay(a, ov):
    """drawn marks (ours): where ov's alpha is 255, its colour"""
    m = ov[..., 3] == 255
    a = a.copy(); a[m] = ov[..., :3][m]
    return a


def run_gate(r, td, dec):
    b = rgb_of(get_tex(r, td, dec))
    bx, by = r.get("2H")
    Wd, H = r.get("2I")
    snow = r.get("B")
    L0, y1, S, cx, hw, foot, spring, tor, gk = r.get("9d")
    n64 = r.arr("u1", 64 * 64).reshape(64, 64)
    ov1 = np.frombuffer(zlib.decompress(r.blob()), np.uint8).reshape(H, Wd, 4)
    ov2 = np.frombuffer(zlib.decompress(r.blob()), np.uint8).reshape(H, Wd, 4)
    br = P.resize(np.ascontiguousarray(b[by:by + 113, bx:bx + 141]), 141 * 3, 113 * 3, "lanczos")
    wall = np.zeros((H, Wd, 3), np.uint8)
    for y in range(-60, H, br.shape[0]):
        for x in range(0, Wd, br.shape[1]):
            ya, yb, xb = max(y, 0), min(y + br.shape[0], H), min(x + br.shape[1], Wd)
            if ya < yb: wall[ya:yb, x:xb] = br[ya - y:yb - y, :xb - x]
    a = wall.astype(float)
    X, Y = np.meshgrid((np.arange(Wd) + .5) / S + L0, y1 - (np.arange(H) + .5) / S)
    rr = D.hypot(X - cx, np.maximum(Y - spring, 0))
    def inside(m): return (np.where(Y > spring, rr, np.abs(X - cx)) < hw + m) & (Y > foot - 60)
    fr = inside(34) & ~inside(0)
    ang = D.atan2(Y - spring, X - cx)
    seg = np.where(Y > spring, ang / (np.pi / 11), (Y - foot) / 46)
    fs = np.abs(seg - np.rint(seg))
    edge = np.where(Y > spring, rr, np.abs(X - cx)) - hw
    noise = P.resize(n64, Wd, H, "bicubic").astype(float) / 255
    tone = .80 + .16 * D.sin(np.rint(seg) * 2.4) * .5 + .22 * (noise - .5)
    tone *= 1 - .55 * (1 - smooth(.02, .09, fs)) - .5 * (1 - smooth(0, 6, np.minimum(edge, 34 - edge)))
    tone += .16 * smooth(22, 32, edge) * (1 - smooth(30, 34, edge))
    stone = np.array((205, 188, 140.)) if not snow else np.array((190, 180, 150.))
    a[fr] = (stone * tone[..., None])[fr]
    ins = inside(0)
    u = np.clip(np.where(Y > spring, rr, np.abs(X - cx)) / hw, 0, 1)
    depth = smooth(.30, 1., u)
    br2 = np.roll(wall.astype(float), 37, 1)
    pas = br2 * (.10 + .26 * (depth * depth)[..., None]) * np.array((1.05, .95, .82))
    for q, (r2, sp2, lit) in enumerate(((76, 262, .62), (49, 240, 1.05))):
        e = np.where(Y > sp2, D.hypot(X - cx, Y - sp2), np.abs(X - cx))
        ring, hole = (e < r2 + 9 - 2 * q) & (Y > 138 - 10 * (1 - q)), (e < r2) & (Y > 138 - 10 * (1 - q))
        pas[ring] = (np.array((104, 86, 58.)) * (.75 + .35 * (noise[..., None] - .5)))[ring]
        g1, g2 = (X - cx) / 60., (Y - 175) / 70.
        t2 = br2 * np.array((1.0, .74, .46)) * (.20 + lit * .55 * D.exp(-(g1 * g1) - g2 * g2)[..., None])
        pas[hole] = t2[hole]
    fl = Y < 138 - 30 * (u - .4).clip(0)
    pas[fl] = (np.array((60, 52, 40.)) * (.5 + .5 * depth[..., None]))[fl]
    if not snow:
        cp = fl & (np.abs(X - cx) < 80); pas[cp] = np.array((92, 26, 30.))
        ed = cp & (np.abs(np.abs(X - cx) - 70) < 4); pas[ed] = np.array((150, 116, 40.))
    a[ins] = pas[ins]
    a *= gk
    sh = (1 - .50 * smooth(300, 560, Y)) * (1 - .45 * (1 - smooth(-289, -289 + 120, X))) * (1 - .25 * (1 - smooth(100, 170, Y)))
    a *= sh[..., None]
    a = overlay(a.clip(0, 255).astype(np.uint8), ov1).astype(float)
    for tx in (cx - tor, cx + tor):
        rq = D.hypot(X - tx, (Y - 330) * .9) / 80
        k = D.exp(-(rq * rq))[..., None]
        a = np.where(ins[..., None], a, a * (1 + k * np.array((1.35, .85, .35))))
    return with_alpha(overlay(a.clip(0, 255).astype(np.uint8), ov2))


# ------------------------------------------------------------------------------------------------- 5 bulbs (cg_light)
def gauss1(a, k, axis):
    """cg_light's ndimage.gaussian_filter along one axis: float32 a, float64 weights k, 'symmetric' padding"""
    r = (len(k) - 1) // 2
    n = a.shape[axis]
    idx = np.arange(-r, n + r)
    idx = np.where(idx < 0, -idx - 1, np.where(idx >= n, 2 * n - 1 - idx, idx))
    while (idx < 0).any() or (idx >= n).any():   # (wider than the picture: keep mirroring)
        idx = np.where(idx < 0, -idx - 1, np.where(idx >= n, 2 * n - 1 - idx, idx))
    b = np.take(a, idx, axis=axis)
    o = np.zeros_like(a)
    for j, w in enumerate(k):
        o += np.float64(w) * np.take(b, range(j, j + n), axis=axis)
    return o


def gauss2(a, k):
    return gauss1(gauss1(a, k, 0), k, 1)


def run_bulbs(r, td, dec):
    t = get_tex(r, td, dec)
    grp, n = r.get("bB")
    skips = [r.get("4H") for _ in range(r.get("B"))]
    K = {}
    for s in (7, 2.2, 5, 3):
        K[s] = r.arr("<f8", r.get("H"))
    q = rgb_of(t).astype(np.float32) / 255
    l = q.max(-1) * np.float32(.5) + q.mean(-1) * np.float32(.5)
    core = (l > np.float32(.58)) & (l - gauss2(l, K[7]) > np.float32(.085))
    for x0, y0, x1, y1 in skips: core[y0:y1, x0:x1] = False
    H, Wd = core.shape
    lab = np.zeros(core.shape, np.int64); k = 0       # (4-connected parts, numbered in reading order)
    for y, x in zip(*np.nonzero(core)):
        if lab[y, x]: continue
        k += 1; lab[y, x] = k; st = [(y, x)]
        while st:
            a, b = st.pop()
            for c, e in ((a + 1, b), (a - 1, b), (a, b + 1), (a, b - 1)):
                if 0 <= c < H and 0 <= e < Wd and core[c, e] and not lab[c, e]: lab[c, e] = k; st.append((c, e))
    cnt = np.bincount(lab.ravel(), minlength=k + 1)
    Y, X = np.indices(lab.shape)
    nn = np.maximum(cnt, 1)
    cy = np.bincount(lab.ravel(), Y.ravel(), k + 1) / nn
    cx = np.bincount(lab.ravel(), X.ravel(), k + 1) / nn
    ok = [i for i in range(k) if 4 <= cnt[i + 1] <= 130]
    ok.sort(key=lambda i: (round(cy[i + 1] / 14), cx[i + 1]))
    gr = np.zeros(k + 1, int) - 1
    for j, i in enumerate(ok): gr[i + 1] = j % n
    g = gr[lab]
    m = ((g >= 0) if grp < 0 else (g == grp)).astype(np.float32)
    a = np.clip(m * np.float32(.9) + gauss2(m, K[2.2]) * np.float32(1.0) + gauss2(m, K[5]) * np.float32(.8), 0, 1)
    num = gauss2(q * m[..., None], K[3])
    col = num / np.maximum(gauss2(m, K[3]), np.float32(1e-3))[..., None]
    col = np.clip(col * np.float32(1.1), 0, 1)
    a = a * (a > np.float32(.04))
    v = np.clip(np.concatenate([col, a[..., None]], -1), 0, 1) * np.float32(255) + np.float32(.5)
    return v.astype(np.uint8)


# ------------------------------------------------------------------------------------------------- helpers: numpy's own
F32 = np.float32


def pw_sum(a):
    """numpy's pairwise float32 sum of a 1-D float32 array (np.add.reduce, as mean() uses it)"""
    n = len(a)
    if n < 8:
        r = F32(-0.0)
        for v in a: r = F32(r + v)
        return r
    if n <= 128:
        r = [F32(v) for v in a[:8]]
        i = 8
        while i < n - (n % 8):
            for j in range(8): r[j] = F32(r[j] + a[i + j])
            i += 8
        res = F32(F32(F32(r[0] + r[1]) + F32(r[2] + r[3])) + F32(F32(r[4] + r[5]) + F32(r[6] + r[7])))
        while i < n: res = F32(res + a[i]); i += 1
        return res
    n2 = n // 2; n2 -= n2 % 8
    return F32(pw_sum(a[:n2]) + pw_sum(a[n2:]))


def mean3(c):
    """c.mean(-1, keepdims=True) of float32 HxWx3"""
    return ((c[..., 0:1] + c[..., 1:2]) + c[..., 2:3]) / F32(3)


class MT:
    """np.random.RandomState(seed).rand (MT19937, init_genrand)"""
    def __init__(s, seed):
        s.mt = [0] * 624; s.mt[0] = seed & 0xffffffff
        for i in range(1, 624): s.mt[i] = (1812433253 * (s.mt[i - 1] ^ (s.mt[i - 1] >> 30)) + i) & 0xffffffff
        s.i = 624

    def u32(s):
        if s.i >= 624:
            mt = s.mt
            for k in range(624):
                y = (mt[k] & 0x80000000) | (mt[(k + 1) % 624] & 0x7fffffff)
                mt[k] = mt[(k + 397) % 624] ^ (y >> 1) ^ (0x9908b0df if y & 1 else 0)
            s.i = 0
        y = s.mt[s.i]; s.i += 1
        y ^= y >> 11; y ^= (y << 7) & 0x9d2c5680; y ^= (y << 15) & 0xefc60000; y ^= y >> 18
        return y

    def rand(s, h, w):
        out = np.empty(h * w)
        for k in range(h * w):
            a, b = s.u32() >> 5, s.u32() >> 6
            out[k] = (a * 67108864.0 + b) / 9007199254740992.0
        return out.reshape(h, w)


def noise(h, w, cell, seed, octs=3):
    """sg_build.noise"""
    rng = MT(seed)
    out = np.zeros((h, w), np.float32)
    a = 1.0
    for k in range(octs):
        c = max(2, cell / 2 ** k)
        g = rng.rand(int(h / c) + 3, int(w / c) + 3).astype(np.float32)
        out += F32(a) * P.resize(g, w, h, "bicubic")
        a *= .5
    return (out - out.min()) / (out.max() - out.min())


def paste_mask(dst, src, mask, x, y):
    """Image.paste(src, (x, y), mask): an 'L' mask over 8-bit channels (Paste.c BLEND)"""
    h, w = src.shape[:2]
    d = dst[y:y + h, x:x + w].astype(np.int64)
    m = mask.astype(np.int64)[..., None] if dst.ndim == 3 else mask.astype(np.int64)
    t = d * (255 - m) + src.astype(np.int64) * m + 128
    dst[y:y + h, x:x + w] = (((t >> 8) + t) >> 8).astype(np.uint8)


# ------------------------------------------------------------------------------------------------- 6 cliff shade (sg_build shaded_card)
def run_shade(r, td, dec):
    t = get_tex(r, td, dec)
    x0, y0, x1, y1 = r.get("4H")
    card = r.arr("<f4", 3)
    c = rgb_of(t)[y0:y1, x0:x1].astype(np.float32) / F32(255)
    l = mean3(c)
    l2 = np.where(l < F32(.28), l * F32(.98), F32(.2744) + (l - F32(.28)) * F32(.62))
    c = c * l2 / np.maximum(l, F32(1e-3))
    g = mean3(c)
    c = np.clip((g + (c - g) * F32(1.12)) * card, 0, 1)
    return with_alpha((c * F32(255)).astype(np.uint8))


# ------------------------------------------------------------------------------------------------- 7 water, right (sg_build water_right)
def smooth32(x, a, b):
    t = np.clip((x - F32(a)) / F32(b - a), F32(0), F32(1))
    return t * t * (F32(3) - F32(2) * t)


def run_water(r, td, dec):
    t = get_tex(r, td, dec)
    med = F32(r.get("f"))
    W, H = 1500, 306
    tile = P.resize(rgb_of(t), 64 * 24, 64 * 2, "bicubic").astype(np.float32) / F32(255)
    st = np.concatenate([tile, tile[::-1], tile], 0)[:H, :W]
    v = np.linspace(0, 1, H, dtype=np.float32)[:, None, None]
    u = np.linspace(0, 1, W, dtype=np.float32)[None, :]
    deep = np.array([.25, .55, .48]); mid = np.array([.50, .72, .64]); far = np.array([.80, .89, .81])
    col = far + (mid - far) * smooth32(v, .02, .34) + (deep - mid) * smooth32(v, .28, .62)
    l = mean3(st)
    rm = np.array([pw_sum(l[y, :, 0]) for y in range(H)], np.float32)[:, None, None] / F32(W)
    l = rm * F32(.7) + l * F32(.3)
    col = col + (l - med) * (F32(.2) + F32(.9) * smooth32(v, .15, .6))
    n = noise(H, W, 300, 12)[..., None]
    col = col * (F32(.94) + F32(.12) * n)
    a = smooth32(u, .03, .40) * np.ones((H, 1), np.float32)
    im = np.concatenate([np.clip(col, 0, 1), a[..., None].astype(np.float64)], -1)
    return (im * 255).astype(np.uint8)


# ------------------------------------------------------------------------------------------------- 8 carousel drum (cg_build carousel)
def run_drum(r, td, dec):
    t = rgb_of(get_tex(r, td, dec))
    q62 = r.get("d")
    bc = r.arr("<f4", 3)
    shade = r.arr("<f4", 512)
    bm = np.frombuffer(zlib.decompress(r.blob()), np.uint8).reshape(640, 512)
    W, H = 512, 640
    field = P.resize(np.ascontiguousarray(t[190:330, 365:435]), W, H, "bicubic")
    pn = P.gaussian_blur(field, 6)
    f = P.resize(np.ascontiguousarray(t[66:182, 296:500]), W, 190, "lanczos")
    a = f.astype(np.float32)
    mk = np.clip((a.max(-1) - F32(26)) * F32(6), 0, 255).astype(np.uint8)
    paste_mask(pn, f, mk, 0, 0)
    paste_mask(pn, f[::-1], mk[::-1], 0, H - 190)
    orn = np.ascontiguousarray(t[58:118, 226:277][::-1])
    oa = mean3(orn.astype(np.float32))[..., 0]
    orr = P.resize(orn, 214, 252, "lanczos")
    om = np.clip((oa.astype(np.float64) - q62) * 7, 0, 255).astype(np.uint8)
    om = P.gaussian_blur(P.resize(om, 214, 252, "lanczos"), 1.5)
    paste_mask(pn, orr, om, (W - 214) // 2, (H - 252) // 2)
    q = pn.astype(np.float32) / F32(255)
    q *= shade[None, :, None]
    h = P.gaussian_blur(bm, 13).astype(np.float32)[..., None] / F32(255)
    co = P.gaussian_blur(bm, 2).astype(np.float32)[..., None] / F32(255)
    q = q + bc * h * F32(.8)
    q = q * (F32(1) - co) + (bc * F32(.4) + F32(.6)) * co
    return with_alpha((np.clip(q, 0, 1) * F32(255)).astype(np.uint8))


# ------------------------------------------------------------------------------------------------- 9 misty hill (sg_build hill)
def interp(x, xp, fp):
    """np.interp (float64)"""
    out = np.empty_like(x)
    for i, v in enumerate(x):
        if v <= xp[0]: out[i] = fp[0]; continue
        if v >= xp[-1]: out[i] = fp[-1]; continue
        j = int(np.searchsorted(xp, v, side="right")) - 1
        out[i] = fp[j] if v == xp[j] else (fp[j + 1] - fp[j]) / (xp[j + 1] - xp[j]) * (v - xp[j]) + fp[j]
    return out


def run_hill(r, td, dec):
    tx = get_tex(r, td, dec).astype(np.float32) / F32(255)
    xa, xs, y0, y1, stretch = r.arr("<f8", 5)
    nt = r.get("H")
    tris = r.arr("<f8", nt * 12).reshape(nt, 12)
    nc = r.get("B")
    curve = r.arr("<f8", nc * 2).reshape(nc, 2) if nc else None
    k = 4
    Wd, H = int((xs - xa) * k), int((y1 - y0) * k)
    col, cov = np.zeros((H, Wd, 3), np.float32), np.zeros((H, Wd), bool)
    X, Y = np.meshgrid((np.arange(Wd) + .5) / k + xa, (np.arange(H) + .5) / k + y0)
    for tr in tris:
        ax, ay, bx, by, cx, cy = tr[:6]
        uv = tr[6:].reshape(3, 2)
        ar = (bx - ax) * (cy - ay) - (cx - ax) * (by - ay)
        if abs(ar) < 1e-6: continue
        b1 = ((X - ax) * (cy - ay) - (cx - ax) * (Y - ay)) / ar
        b2 = ((bx - ax) * (Y - ay) - (X - ax) * (by - ay)) / ar
        m = (b1 >= -1e-4) & (b2 >= -1e-4) & (b1 + b2 <= 1.0001)
        q = uv[0] + b1[m][:, None] * (uv[1] - uv[0]) + b2[m][:, None] * (uv[2] - uv[0])
        fx, fy = q[:, 0] * 512 - .5, np.minimum(q[:, 1], .985) * 512 - .5
        ix, iy = np.floor(fx).astype(int), np.floor(fy).astype(int)
        fx, fy = (fx - ix)[:, None], (fy - iy)[:, None]
        s4 = [tx[(iy + j).clip(0, 511), (ix + i).clip(0, 511), :3] for j in (0, 1) for i in (0, 1)]
        col[m] = (s4[0] * (1 - fx) + s4[1] * fx) * (1 - fy) + (s4[2] * (1 - fx) + s4[3] * fx) * fy
        cov |= m
    im = np.concatenate([col, cov[..., None].astype(np.float32)], -1)
    L_ = (im * F32(255)).astype(np.uint8)
    R_ = P.resize_rgba(np.ascontiguousarray(L_[:, ::-1]), int(Wd * stretch), H, "bicubic")
    full = np.concatenate([L_, R_], 1)
    q = full.astype(np.float32) / F32(255)
    al = P.gaussian_blur(np.ascontiguousarray(full[..., 3]), 2 * k).astype(np.float32) / F32(255)
    al = smooth32(al, .45, 1.0)
    w2 = q.shape[1]
    sx = (np.arange(w2) + .5) / k + xa
    if curve is not None:
        nz = noise(H, w2, 30 * k, 5)
        top = interp(sx, curve[:, 0], curve[:, 1])
        yy = (np.arange(H) + .5)[:, None] / k + y0
        al = al * smooth(-4, 10, yy - top[None] + (nz - F32(.5)) * F32(16))
        al *= smooth(xa, xa + 60, sx)[None] * (1 - smooth(sx[-1] - 130, sx[-1], sx))[None]
    q = np.concatenate([q[..., :3], al[..., None]], -1)
    out = (np.clip(q, 0, 1) * (F32(255) if q.dtype == np.float32 else 255.0)).astype(np.uint8)
    pad = np.zeros((out.shape[0] + 16, out.shape[1] + 16, 4), np.uint8); pad[..., :3] = (190, 208, 184)
    pad[8:-8, 8:-8] = out
    return P.resize_rgba(pad, pad.shape[1] // 2, pad.shape[0] // 2, "lanczos")


# ------------------------------------------------------------------------------------------------- 10 cave plate (sg_build Plate)
CS = 2   # sg_build.S: plate pixels per wide-view pixel


def cave_piece(sheet, x0, y0, x1, y1, mask, seed, el, er, cw):
    """sg_build Sheets.piece: the sheet's bit inside our outline, worn edges, black gaps empty, upright -> RGBA"""
    k = 6
    rgb = P.resize(np.ascontiguousarray(sheet[y0:y1, x0:x1]), (x1 - x0) * k, (y1 - y0) * k, "bicubic")
    H, Wd = mask.shape
    a = P.gaussian_blur(mask, 2.2 * k).astype(np.float32) / F32(255)
    a += (noise(H, Wd, 9 * k, seed) - F32(.5)) * F32(.55) * (F32(1) - np.abs(a * F32(2) - F32(1)))
    a = np.clip((a - F32(.5)) / F32(.07) + F32(.5), 0, 1)
    if el or er:
        u = np.linspace(0, 1, Wd, dtype=np.float32)[None, :] + (noise(H, Wd, 26 * k, 77) - F32(.5)) * F32(.26)
        if el: a *= np.clip((u - F32(.13)) / F32(.012), 0, 1)
        if er: a *= np.clip((F32(.87) - u) / F32(.012), 0, 1)
    if cw:
        v = np.linspace(0, 1, H, dtype=np.float32)[:, None] + (noise(H, Wd, 16 * k, 91) - F32(.5)) * F32(.30)
        a *= smooth32(v, .06, .30) * (F32(1) - smooth32(v, .72, .95))
    dark = P.gaussian_blur(P.to_l(rgb), k * .7).astype(np.float32)
    a *= np.clip((dark - F32(7)) / F32(9), 0, 1)
    return np.concatenate([rgb, (a * F32(255)).astype(np.uint8)[..., None]], -1)[::-1].copy()


def cave_grade(kind, X, Y, c, warm, fog, mist):
    """the plates' own grade functions (sg_build roof / roof_lip / left_wall / inner_wall / back_wall .g)"""
    warm = np.array(warm, np.float32)
    fog = np.array(fog)
    h, w = c.shape[:2]
    if kind == 1:
        n = noise(h, w, 260, 5)
        v = (F32(.95) - F32(.30) * smooth32(Y, 60, 235)) * (F32(.78) + F32(.42) * n)
        v = v * (F32(.72) + F32(.28) * smooth32(X, 120, 420))
        c = c * v[..., None]
        c = c * warm
        return c * F32(1 - mist * .16) + fog * mist * .16
    if kind == 2:
        n = noise(h, w, 200, 9)
        c = c * ((F32(.82) + F32(.34) * n) * (F32(1) - F32(.35) * smooth32(Y, 150, 200)) * (F32(.8) + F32(.2) * smooth32(X, 200, 420)))[..., None]
        c = c * warm
        return c * F32(1 - mist * .12) + fog * mist * .12
    if kind == 3:
        n = noise(h, w, 220, 15)
        v = (F32(.80) + F32(.35) * n) * (F32(.66) + F32(.34) * smooth32(X, -40, 190)) * (F32(1) - F32(.25) * smooth32(Y, 250, 330) * (F32(1) - smooth32(Y, 340, 420)))
        return c * v[..., None] * warm
    if kind == 4:
        c = c * (F32(.70) + F32(.40) * smooth32(X, 270, 400))[..., None] * warm
        f = (F32(.20) + F32(.25) * smooth32(Y, 480, 600))[..., None] * F32(mist)
        return c * (F32(1) - f) + fog * f
    if kind == 5:
        v = F32(.70) + F32(.30) * smooth32(Y, 230, 420)
        c = c * v[..., None]
        f = (F32(.12) + F32(.22) * smooth32(Y, 330, 440))[..., None] * F32(mist)
        return c * (F32(1) - f) + fog * f
    raise ValueError(kind)


def cave_finish(img):
    """sg_build Plate.finish: colours spread under the clear parts"""
    q = img.astype(np.float32)
    a = q[..., 3:] / F32(255)
    acc, wt = q[..., :3] * a, a.copy()
    for rad in (2, 6, 18, 54):
        pm = np.stack([P.gaussian_blur(np.clip(acc[..., i], 0, 255).astype(np.uint8), rad) for i in range(3)], -1).astype(np.float32)
        w = P.gaussian_blur(np.clip(a[..., 0] * F32(255), 0, 255).astype(np.uint8), rad).astype(np.float32)[..., None] / F32(255)
        m = (wt < F32(.02)) & (w > F32(.05))
        q[..., :3] = np.where(m, pm / np.maximum(w, F32(1e-4)), q[..., :3])
        wt = np.where(m, F32(1), wt)
    return np.clip(q, 0, 255).astype(np.uint8)


CAVE_SNAP = None   # (a list: each step's picture, for tests)


_AFS = {}


def afs_file(entry, crc):
    """another file of the player's MvC2 data (game_50.arc), checked against the crc it was made from"""
    if entry not in _AFS:
        import mvc2rom
        _AFS[entry] = mvc2rom.Rom().file(entry)
    b = _AFS[entry]
    if zlib.crc32(b) != crc: raise ValueError("the game's stage data (AFS entry 0x%X) isn't the version this was made for" % entry)
    return b


def cave_sheet(r, td, dec):
    """u8 0: a texture of this stage; 1: u16 AFS entry, u32 crc, a texture there, u8 x 256 x 3 brightness -> colour
    (sg_build Sheets: the evening's slabs are the day stage's C12 in the evening's colours)"""
    if r.get("B") == 0: return rgb_of(get_tex(r, td, dec))
    entry, crc = r.get("HI")
    t = rgb_of(get_tex(r, afs_file(entry, crc), dec))
    lut = r.arr("u1", 768).reshape(256, 3)
    return lut[mean3(t.astype(np.float32))[..., 0].astype(int)]


def run_cave(r, td, dec):
    sheets = [cave_sheet(r, td, dec) for _ in range(r.get("B"))]
    pows = [(r.get("d"), r.arr("<f4", 256)) for _ in range(r.get("B"))]
    pieces = []
    for _ in range(r.get("B")):
        t, x0, y0, x1, y1 = r.get("B4H")
        mask = np.frombuffer(zlib.decompress(r.blob()), np.uint8).reshape((y1 - y0) * 6, (x1 - x0) * 6)
        seed, el, er, cw = r.get("H3B")
        pieces.append((t, x0, y0, x1, y1, mask, seed, el, er, cw))
    cache = {}
    Wd, H, maxw = r.get("3H")
    img = np.zeros((H, Wd, 4), np.uint8)
    for _ in range(r.get("H")):
        op = r.get("B")
        if op == 1:     # fill: a dark body behind the stamps
            m = np.frombuffer(zlib.decompress(r.blob()), np.uint8).reshape(H, Wd)
            col = np.array(r.arr("<f8", 3), np.float32)
            n = noise(H, Wd, 60, r.get("H"))[..., None]
            c = col * (F32(.6) + F32(.8) * n)
            img = P.alpha_composite(img, np.concatenate([np.clip(c, 0, 1) * F32(255), m[..., None]], -1).astype(np.uint8))
        elif op == 2:   # a stamp of a piece
            pi, up, flip, w, h, rot = r.get("3B2HB")
            if pi not in cache: cache[pi] = cave_piece(sheets[pieces[pi][0]], *pieces[pi][1:])
            src = cache[pi]
            if up: src = src[::-1]
            if flip: src = src[:, ::-1]
            rr = P.resize_rgba(np.ascontiguousarray(src), w, h, "lanczos")
            if rot:
                m = list(r.arr("<f8", 6)); nw, nh = r.get("2H")
                rr = P.rotate_rgba(rr, m, nw, nh)
            pw_i = r.get("B")
            sat, bright = r.get("2d")
            tint = np.array(r.arr("<f8", 3), np.float32)
            shadow = r.get("d")
            px, py, sdy = r.get("3i")
            a = rr.astype(np.float32) / F32(255)
            c = a[..., :3] if pw_i == 255 else pows[pw_i][1][rr[..., :3]]
            g = mean3(c)
            c = np.clip((g + (c - g) * F32(sat)) * F32(bright) * tint, 0, 1)
            rr = (np.concatenate([c, a[..., 3:]], -1) * F32(255)).astype(np.uint8)
            if shadow:
                m = np.zeros((H, Wd), np.uint8)
                P.paste(m, rr[..., 3], px, py + sdy)
                m = P.gaussian_blur(m, 7 * CS)
                q = img.astype(np.float32)
                q[..., :3] *= F32(1) - F32(shadow) * (m.astype(np.float32) / F32(255))[..., None]
                img = q.astype(np.uint8)
            t = np.zeros_like(img)
            P.paste(t, rr, px, py)
            img = P.alpha_composite(img, t)
        elif op == 3:   # the plate's grade
            kind = r.get("B")
            x0, y0 = r.get("2i")
            warm, fog = r.arr("<f8", 3), r.arr("<f8", 3)
            mist = r.get("d")
            q = img.astype(np.float32) / F32(255)
            Y, X = np.mgrid[0:H, 0:Wd].astype(np.float32) / F32(CS)
            q[..., :3] = np.clip(cave_grade(kind, X + F32(x0), Y + F32(y0), q[..., :3], tuple(warm), tuple(fog), mist), 0, 1)
            img = (q * F32(255)).astype(np.uint8)
        elif op == 4:   # near_edge: fades into the old cliff on its left
            x0 = r.get("i")
            q = img.astype(np.float32)
            X = np.arange(Wd) / CS + x0
            n = noise(H, Wd, 40, 31)
            q[..., 3] *= smooth(150, 205, X[None, :] + (n - F32(.5)) * F32(50))
            img = q.astype(np.uint8)
        else: raise ValueError(op)
        if CAVE_SNAP is not None: CAVE_SNAP.append(img.copy())
    img = cave_finish(img)
    bx0, by0, bx1, by1 = P.bbox(img[..., 3])
    im = P.crop(img, bx0 - 6, by0 - 6, bx1 + 6, by1 + 6)
    k = min(1, maxw / im.shape[1], maxw / im.shape[0])
    if k < 1: im = P.resize_rgba(im, int(im.shape[1] * k), int(im.shape[0] * k), "lanczos")
    return im


# ------------------------------------------------------------------------------------------------- 11 carnival plate (cg_build)
def parse_obj(text):
    """sg_view.load_obj of OBJ text -> V, C, T (v = 1 - vt), F (n, 3, 2)"""
    Vv, C, T, F = [], [], [], []
    for l in text.splitlines():
        p = l.split()
        if not p: continue
        if p[0] == 'v':
            Vv.append([float(a) for a in p[1:4]])
            C.append([float(a) for a in p[4:7]] if len(p) >= 7 else [1, 1, 1])
        elif p[0] == 'vt': T.append([float(p[1]), 1 - float(p[2])])
        elif p[0] == 'f':
            c = [tuple(int(a) - 1 for a in q.split('/')[:2]) for q in p[1:]]
            for t in range(1, len(c) - 1): F.append([c[0], c[t], c[t + 1]])
    return np.array(Vv), np.array(C), np.array(T), np.array(F, int).reshape(-1, 3, 2)


def comps(Vv, F):
    """sg_view.comps: loose parts joined by position -> a part number per triangle"""
    _, ix = np.unique(np.round(Vv, 1), axis=0, return_inverse=True)
    ix = ix.ravel()
    par = np.arange(ix.max() + 1)

    def f(a):
        while par[a] != a:
            par[a] = par[par[a]]
            a = par[a]
        return a
    for t in F[:, :, 0]:
        a, b, c = (f(ix[q]) for q in t)
        par[b] = a
        par[f(c)] = a
    r = np.array([f(ix[t[0]]) for t in F[:, :, 0]])
    return np.unique(r, return_inverse=True)[1].ravel()


def proj(cam, Pp, Wd, H):
    """sg_view.proj; cam = (p00, p11, m9, y, x)"""
    p00, p11, m9, cy, cx = cam
    w = 812 - Pp[..., 2]
    return np.stack([((Pp[..., 0] - cx) * p00 / w + 1) / 2 * Wd, (1 - ((Pp[..., 1] - cy) * p11 - w * m9) / w) / 2 * H, w], -1)


def raster(img, zb, Pp, C, T, F, tx, alpha, near=5):
    """cg_view.raster with the points already on the screen (both cg_build callers replace proj); not additive, opacity 1.
    (b @ T: numpy's matmul - on this machine plain sums for one pixel, else fused multiply-adds; mvr1derive.h does that.)"""
    H, Wd = zb.shape
    th, tw = tx.shape[:2]
    for t in F:
        p = Pp[t[:, 0]]
        if (p[:, 2] < near).any(): continue
        x0, x1 = max(0, int(np.floor(p[:, 0].min()))), min(Wd, int(np.ceil(p[:, 0].max())) + 1)
        y0, y1 = max(0, int(np.floor(p[:, 1].min()))), min(H, int(np.ceil(p[:, 1].max())) + 1)
        if x0 >= x1 or y0 >= y1: continue
        X, Y = np.meshgrid(np.arange(x0, x1) + .5, np.arange(y0, y1) + .5)
        (ax, ay), (bx, by), (dx, dy) = p[:, :2]
        ar = (bx - ax) * (dy - ay) - (dx - ax) * (by - ay)
        if abs(ar) < 1e-6: continue
        b1 = ((X - ax) * (dy - ay) - (dx - ax) * (Y - ay)) / ar
        b2 = ((bx - ax) * (Y - ay) - (X - ax) * (by - ay)) / ar
        b0 = 1 - b1 - b2
        m = (b0 >= 0) & (b1 >= 0) & (b2 >= 0)
        if not m.any(): continue
        b = np.stack([b0[m], b1[m], b2[m]], 1) / p[:, 2]
        w = 1 / b.sum(1)
        yy, xx = np.nonzero(m)
        yy += y0
        xx += x0
        ok = w < zb[yy, xx]
        if not ok.any(): continue
        b, w, yy, xx = b[ok] * w[ok, None], w[ok], yy[ok], xx[ok]
        uv, col = b @ T[t[:, 1]], b @ C[t[:, 0]]
        fx, fy = uv[:, 0] * tw - .5, uv[:, 1] * th - .5
        ix, iy = np.floor(fx).astype(int), np.floor(fy).astype(int)
        fx, fy = (fx - ix)[:, None], (fy - iy)[:, None]
        g = lambda j, k: tx[(iy + j) % th, (ix + k) % tw]
        s = (g(0, 0) * (1 - fx) + g(0, 1) * fx) * (1 - fy) + (g(1, 0) * (1 - fx) + g(1, 1) * fx) * fy
        a = s[:, 3] * 1.0
        kp = a > .03
        yy, xx, a, w = yy[kp], xx[kp], a[kp, None], w[kp]
        rgb = s[kp, :3] * col[kp]
        img[yy, xx] = img[yy, xx] * (1 - a) + rgb * a
        zb[yy, xx] = w
        alpha[yy, xx] = 1 - (1 - alpha[yy, xx]) * (1 - a[:, 0])


def carn_sprite(model, tx, cam, k, hpx):
    """cg_build.sprite: one loose part of the stage's model alone, hpx pixels high -> premultiplied RGBA float32"""
    Vv, C, T, F = model
    tri = F[comps(Vv, F) == k]
    Pa = proj(cam, Vv[np.unique(tri[:, :, 0])], 1600, 900)
    a, b = Pa[:, :2].min(0), Pa[:, :2].max(0)
    s = hpx / (b[1] - a[1]) * 1.5
    Wd, H = int(np.ceil((b[0] - a[0]) * s)) + 4, int(np.ceil((b[1] - a[1]) * s)) + 4
    P3 = proj(cam, Vv, 1600, 900)
    Pp = np.stack([(P3[:, 0] - a[0]) * s + 2, (P3[:, 1] - a[1]) * s + 2, P3[:, 2]], -1)
    img, al, zb = np.zeros((H, Wd, 3), np.float32), np.zeros((H, Wd), np.float32), np.full((H, Wd), np.inf, np.float32)
    raster(img, zb, Pp, C, T, tri, tx, al)
    im = (np.clip(np.concatenate([img, (al > .5)[..., None]], -1), 0, 1) * 255).astype(np.uint8)
    q = im.astype(np.float32)
    q[..., :3] *= q[..., 3:] / 255
    return P.resize_rgba(q.astype(np.uint8), int(Wd / 1.5), int(H / 1.5), "lanczos").astype(np.float32) / 255


def carn_tent(mesh, tx, scale):
    """cg_build.fence_fair draw(): our tent with the stage's sheet, cut to its outline, scale x S pixels high"""
    Vv, C, T, F = mesh
    Wd, H = 480 * 2, 420 * 2
    Pp = np.stack([Wd / 2 + Vv[:, 0] * 4, H - 20 - Vv[:, 1] * 4 + Vv[:, 2] * .34, 900 - Vv[:, 2]], -1)
    img, al, zb = np.zeros((H, Wd, 3), np.float32), np.zeros((H, Wd), np.float32), np.full((H, Wd), np.inf, np.float32)
    raster(img, zb, Pp, C, T, F, tx, al)
    ys, xs = np.nonzero(al > .5)
    q = np.concatenate([img, (al > .5)[..., None]], -1)[ys.min():ys.max() + 1, xs.min():xs.max() + 1]
    q[..., :3] *= q[..., 3:]
    k = scale * CS / q.shape[0]
    im = (np.clip(q, 0, 1) * 255).astype(np.uint8)
    return P.resize_rgba(im, int(q.shape[1] * k), int(scale * CS), "lanczos").astype(np.float32) / 255


class CarnPlate:
    """cg_build.Plate: premultiplied float32 over wide-view pixels"""
    def __init__(s, x0, y0, x1, y1):
        s.x0, s.y0 = x0, y0
        s.H, s.W = int((y1 - y0) * CS), int((x1 - x0) * CS)
        s.q = np.zeros((s.H, s.W, 4), np.float32)
        Y, X = np.mgrid[0:s.H, 0:s.W].astype(np.float32)
        s.X, s.Y = (X + F32(.5)) / F32(CS) + F32(x0), (Y + F32(.5)) / F32(CS) + F32(y0)

    def over(s, rgb, a):
        a = np.asarray(a, np.float32)[..., None]
        s.q = np.concatenate([np.asarray(rgb, np.float32) * a, a], -1) + s.q * (F32(1) - a)

    def stamp(s, sp, cx, base, flip, haze, hcol, bright, foot):
        sp = sp[:, ::-1] if flip else sp
        h, w = sp.shape[:2]
        x, y = int((cx - s.x0) * CS - w / 2), int((base - s.y0) * CS - h)
        sx0, sy0 = max(0, -x), max(0, -y)
        sx1, sy1 = min(w, s.W - x), min(h, s.H - y)
        if sx1 <= sx0 or sy1 <= sy0: return
        p = sp[sy0:sy1, sx0:sx1]
        v = np.linspace(0, 1, h, dtype=np.float32)[sy0:sy1, None]
        f = np.clip(F32(haze) + F32(foot) * smooth32(v, .35, 1), 0, 1)[..., None]
        rgb = p[..., :3] * F32(bright) * (F32(1) - f) + np.asarray(hcol, np.float32) * f * p[..., 3:]
        d = s.q[y + sy0:y + sy1, x + sx0:x + sx1]
        d[:] = np.concatenate([rgb, p[..., 3:]], -1) + d * (F32(1) - p[..., 3:])

    def write(s, maxw):
        a = s.q[..., 3:]
        rgb = np.where(a > F32(.004), s.q[..., :3] / np.maximum(a, F32(.004)), F32(0))
        acc, wt = rgb * a, a.copy()
        for rad in (2, 8, 32):
            pm = np.stack([P.gaussian_blur(np.clip(acc[..., i] * F32(255), 0, 255).astype(np.uint8), rad) for i in range(3)], -1).astype(np.float32) / F32(255)
            w = P.gaussian_blur(np.clip(a[..., 0] * F32(255), 0, 255).astype(np.uint8), rad).astype(np.float32)[..., None] / F32(255)
            m = (wt < F32(.02)) & (w > F32(.02))
            rgb, wt = np.where(m, pm / np.maximum(w, F32(.01)), rgb), np.where(m, F32(1), wt)
        im = (np.clip(np.concatenate([rgb, a], -1), 0, 1) * F32(255) + F32(.5)).astype(np.uint8)
        k = min(1, maxw / im.shape[1], maxw / im.shape[0])
        if k < 1: im = P.resize_rgba(im, int(im.shape[1] * k), int(im.shape[0] * k), "lanczos")
        return im


def run_carn(r, td, dec, files=None):
    txs = [get_tex(r, td, dec).astype(np.float32) / F32(255) for _ in range(r.get("B"))]
    mname = bytes(r.blob()).decode()
    cam = tuple(r.arr("<f8", 5))
    model = parse_obj(files[mname].decode()) if mname else None
    x0, y0, x1, y1 = r.get("4i")
    maxw = r.get("H")
    p = CarnPlate(x0, y0, x1, y1)

    def stamp_args():
        cx, base = r.get("2d"); flip = r.get("B"); haze = r.get("d"); hcol = r.arr("<f4", 3); bright, foot = r.get("2d")
        return cx, base, flip, haze, hcol, bright, foot
    for _ in range(r.get("H")):
        op = r.get("B")
        if op == 1:     # hills
            hy0, amp = r.get("2d"); seed = r.get("H"); col = r.arr("<f4", 3); a = r.get("d"); haze = r.arr("<f4", 3)
            n = noise(8, p.W, 420, seed, 4)[4]
            top = F32(hy0) - (n - F32(.5)) * F32(2) * F32(amp)
            m = smooth32(p.Y - top[None], -1.2, 1.2) * F32(a)
            t = smooth32(p.Y - top[None], 0, 70)[..., None]
            p.over(col * (F32(1) - t) + haze * t, m)
        elif op == 2:   # one of the stage's buildings
            ti, k = r.get("BH"); hpx = r.get("d")
            p.stamp(carn_sprite(model, txs[ti], cam, k, hpx), *stamp_args())
        elif op == 3:   # our tent with the stage's sheet
            nv = r.get("I"); Vv = r.arr("<f8", nv * 3).reshape(nv, 3); C = r.arr("<f8", nv * 3).reshape(nv, 3); T = r.arr("<f8", nv * 2).reshape(nv, 2)
            nf = r.get("I"); F = np.repeat(r.arr("<i4", nf * 3).astype(int).reshape(nf, 3, 1), 2, 2)
            ti = r.get("B"); scale = r.get("d")
            p.stamp(carn_tent((Vv, C, T, F), txs[ti], scale), *stamp_args())
        elif op == 4:   # a string of bulbs (our wire and bulbs)
            wire = np.frombuffer(zlib.decompress(r.blob()), np.uint8).reshape(p.H, p.W)
            mk = np.frombuffer(zlib.decompress(r.blob()), np.uint8).reshape(p.H, p.W)
            glow = r.get("d"); col = r.arr("<f4", 3)
            p.over(np.array([.16, .06, .16]), wire.astype(np.float32) / F32(255))
            h = P.gaussian_blur(mk, glow).astype(np.float32) / F32(255)
            c = P.gaussian_blur(mk, .5).astype(np.float32) / F32(255)
            p.q[..., :3] += col * (h * F32(1.1))[..., None]
            p.q[..., 3] = np.maximum(p.q[..., 3], np.clip(h * F32(1.1), 0, 1))
            p.over(col * F32(.5) + F32(.5), c)
        elif op == 5:   # haze along the ground
            haze, low = r.arr("<f4", 3), r.arr("<f4", 3)
            a = smooth32(p.Y, 500, 600) * F32(.55) * (F32(.7) + F32(.6) * noise(p.H, p.W, 240, 8))
            p.over(haze * F32(.8) + low * F32(.2), np.clip(a, 0, F32(.8)) * (p.q[..., 3] > F32(.5)))
        else: raise ValueError(op)
    return p.write(maxw)


# ------------------------------------------------------------------------------------------------- 12 softened ground (desert_ground_lod.py)
def run_soft(r, td, dec):
    """the desert's far ground: the game's sand averaged down as light (gamma 2.2) in blocks, its detail pulled towards the mean colour"""
    t = get_tex(r, td, dec)
    w, h = r.get("2H")
    keep = r.get("d")
    H, Wd = t.shape[:2]
    a = D.pow(rgb_of(t).astype(np.float64) / 255.0, 2.2)
    n = float(H * Wd)
    mean = np.array([np.cumsum(a[..., k].ravel())[-1] for k in range(3)]) / n   # (cumsum: added one by one, in raster order)
    bh, bw = H // h, Wd // w
    s = np.zeros((h, w, 3))
    for dy in range(bh):
        for dx in range(bw): s = s + a[dy::bh, dx::bw]
    s = s / float(bh * bw)
    o = D.pow(np.clip(mean + (s - mean) * keep, 0.0, 1.0), 1 / 2.2) * 255.0
    return with_alpha(np.clip(o + 0.5, 0, 255).astype(np.uint8))


def run_softrep(r, td, dec):
    """14: family 12's picture, repeated kx times across and ky times down (desert_fast.py: fewer cuts in the game)"""
    a = run_soft(r, td, dec)
    kx, ky = r.get("2H")
    return np.tile(a, (ky, kx, 1))


# ------------------------------------------------------------------------------------------------- 13 normal map (the editor's csGenMap)
def run_normal(r, td, dec):
    """the normal map the editor makes from a colour texture (index.html csGenMap): brightness = height, softened, its slopes"""
    t = get_tex(r, td, dec).astype(np.float64)
    strength = r.get("d")
    H, Wd = t.shape[:2]
    h = ((0.3 * t[..., 0] + 0.59 * t[..., 1] + 0.11 * t[..., 2]) / 255 * (t[..., 3] / 255)).astype(np.float32)
    rad = max(1, (max(Wd, H) + 256) // 512)
    ix = lambda n, k: np.clip(np.arange(n) + k, 0, n - 1)
    for _ in range(2):
        for ax in (1, 0):
            s = np.zeros((H, Wd))
            for k in range(-rad, rad + 1): s = s + np.take(h, ix(h.shape[ax], k), ax).astype(np.float64)
            h = (s / (2 * rad + 1)).astype(np.float32)
    lo, hi = min(1.0, float(h.min())), max(0.0, float(h.max()))
    h = ((h.astype(np.float64) - lo) / max(1e-4, hi - lo)).astype(np.float32).astype(np.float64)
    nx = -(h[:, ix(Wd, 1)] - h[:, ix(Wd, -1)]) * 4 * strength
    ny = (h[ix(H, 1)] - h[ix(H, -1)]) * 4 * strength
    l = np.sqrt(nx * nx + ny * ny + 1.0)
    return with_alpha(np.stack([np.floor((v * 0.5 + 0.5) * 255 + 0.5) for v in (nx / l, ny / l, 1.0 / l)], -1).astype(np.uint8))


FAMILIES = {1: run_town, 2: run_castle, 3: run_strip, 4: run_gate, 5: run_bulbs, 6: run_shade, 7: run_water, 8: run_drum, 9: run_hill,
            10: run_cave, 11: run_carn, 12: run_soft, 13: run_normal, 14: run_softrep}
NEEDS_FILES = {11}   # (families that read a model the recipe rebuilt before them)


def run(blob, td, dec, files=None):
    """files: what the recipe rebuilt before this picture (models some families read)"""
    r = R(blob)
    fam = r.get("B")
    pr = R(r.blob())
    out = FAMILIES[fam](pr, td, dec, files) if fam in NEEDS_FILES else FAMILIES[fam](pr, td, dec)
    assert pr.o == len(pr.b), (fam, pr.o, len(pr.b))
    if out.shape[2] == 3: out = with_alpha(out)
    cor = r.blob()
    if cor:
        c = np.frombuffer(zlib.decompress(cor), np.uint8).reshape(out.shape)
        out = (out.astype(np.uint16) + c).astype(np.uint8)
    assert r.o == len(r.b)
    return out


def record(fam, params, computed, target):
    """kind-6 record bytes + (correction array or None)"""
    c = (target.astype(np.int16) - computed.astype(np.int16)).astype(np.uint8)   # (mod 256)
    w = W().put("B", fam).blob(bytes(params))
    if c.any(): w.blob(zlib.compress(c.tobytes(), 9))
    else: w.put("I", 0)
    return bytes(w.b), (c if c.any() else None)


# ================================================================================================= make (Python only)
def _tex_rec(path, texs):
    import stagerecipe as SR
    rec = SR.picture_record(np.array(Image.open(path).convert("RGBA")), texs)
    assert rec, path
    return rec


CLOCK = {'decoded-clock-tower': dict(suf='_o', haze=(150, 189, 244), gate=.62),
         'decoded-clock-tower-snow': dict(suf='', haze=(126, 129, 128), gate=.66)}


def make_town(d, sid, texs):
    cfg = CLOCK[sid]
    w = W()
    for c in ('C14', 'C15'): put_tex(w, _tex_rec(f"{d}/{c}{cfg['suf']}.png", texs))
    return w.put("3B", *cfg['haze']).put("B", 5).b


def make_castle(d, sid, texs):
    return W().blob(_tex_rec(f"{d}/C12.png", texs)).put("B", 90).b


def make_strip(d, sid, texs):
    cfg = CLOCK[sid]
    w = W()
    snow = not cfg['suf']
    w.put("B", snow)
    src = f"{d}/C16.png" if snow else f"{d}/C15{cfg['suf']}.png"
    put_tex(w, _tex_rec(src, texs))
    im = Image.open(src)
    iw, ih = im.size
    box = (int(.01 * iw), int(ih * .63), int(.722 * iw), int(ih * .992)) if snow else (int(.285 * iw), 1, int(.985 * iw), int(.365 * ih))
    w.put("4H", *box)
    tw, th = (box[2] - box[0]) * 4, (box[3] - box[1]) * 4
    x0, x1 = -21500., -3333.
    k = tw / 5040.
    Wd, H = int((x1 - x0) * k), th
    end = Wd - tw
    w.put("3I", Wd, H, end).put("3B", *cfg['haze'])
    hc = (126, 160, 176) if cfg['suf'] else (176, 182, 184)
    w.put("3B", *hc)
    xs = np.arange(Wd)
    hill = Image.new('L', (Wd, H), 0); hd = ImageDraw.Draw(hill)
    ht = .44 * H + .07 * H * np.sin(xs / 173.) + .045 * H * np.sin(xs / 61. + 1) + .012 * H * np.sin(xs / 13.) + .01 * H * np.sin(xs / 7.3 + 2)
    ht += .16 * H * (1 - smooth(0, Wd * .75, xs))
    for x in xs: hd.line((x, ht[x], x, H), fill=255)
    hm = np.asarray(hill)
    top = np.where(hm.any(0), hm.argmax(0), H).astype(np.uint16)
    assert ((np.arange(H)[:, None] >= top[None, :]) == (hm > 0)).all()   # (each column: filled from top down)
    w.arr(top, "<u2")
    cp = [(-170, .50, 0, 0), (110, .56, 1, .0), (430, .64, 0, .12), (760, .74, 1, .0), (1200, .86, 0, .16), (Wd - tw, 1, 0, 0)]
    w.put("B", len(cp))
    for x, s, flip, cut in cp:
        cw = tw - int(cut * tw) if cut else tw
        w.put("iBHHH", int(x * end / 1770.) if s < 1 else x, flip, int(cut * tw) if cut else 0, int(cw * s), int(th * s))
    return w.b


def make_gate(d, sid, texs):
    """(the marks drawn with ImageDraw are kept as two layers: the portcullis, then the torches)"""
    cfg = CLOCK[sid]
    snow = not cfg['suf']
    src = f"{d}/C1A{cfg['suf']}.png"
    w = W()
    put_tex(w, _tex_rec(src, texs))
    iw, ih = Image.open(src).size
    w.put("2H", int(.01 * iw), int(.004 * ih))
    L0, L1, y0, y1 = -330., 900., -420., 640.
    S = 1.5
    Wd, H = int((L1 - L0) * S), int((y1 - y0) * S)
    WALL_S = 735.
    cx = (243 + WALL_S) / 2 - 531.8
    hw, foot, spring = 116., 108., 292.
    tor = ((WALL_S - 243) / 2 + hw + 34) / 2
    w.put("2I", Wd, H).put("B", snow).put("9d", L0, y1, S, cx, hw, foot, spring, tor, cfg['gate'])
    n = np.random.RandomState(2).rand(64, 64)
    w.arr((n * 255).astype(np.uint8), "u1")
    px = lambda x, y: ((x - L0) * S, (y1 - y) * S)
    o1 = Image.new('RGBA', (Wd, H), (0, 0, 0, 0)); D1 = ImageDraw.Draw(o1)
    bot = 344
    for x in np.arange(-96, 97, 24):
        top = spring + (max(hw ** 2 - x * x, 0)) ** .5
        if top < bot + 12: continue
        for q, c in ((4.2, (22, 20, 20)), (1.6, (74, 70, 68))): D1.line([px(cx + x - (q < 2), top), px(cx + x - (q < 2), bot)], fill=c, width=int(q * 2 * S / 1.5))
        D1.polygon([px(cx + x - 5, bot), px(cx + x + 5, bot), px(cx + x, bot - 17)], fill=(44, 41, 40))
    for y in (360, 384):
        q = (hw ** 2 - max(y - spring, 0) ** 2) ** .5
        D1.line([px(cx - q, y), px(cx + q, y)], fill=(24, 22, 22), width=9); D1.line([px(cx - q, y + 1.5), px(cx + q, y + 1.5)], fill=(80, 76, 74), width=3)
    o2 = Image.new('RGBA', (Wd, H), (0, 0, 0, 0)); D2 = ImageDraw.Draw(o2)
    for tx in (cx - tor, cx + tor):
        D2.polygon([px(tx - 11, 312), px(tx + 11, 312), px(tx + 4, 262), px(tx - 4, 262)], fill=(46, 34, 24))
        D2.rectangle([*px(tx - 15, 318), *px(tx + 15, 309)], fill=(96, 78, 44))
        for s, c in ((1, (222, 92, 24)), (.68, (250, 160, 44)), (.36, (255, 226, 140))):
            D2.polygon([px(tx + s * q, 318 + s * p) for q, p in ((-12, 0), (-14, 14), (-7, 28), (-8, 38), (0, 56), (5, 38), (9, 30), (14, 14), (11, 0))], fill=c)
    for o in (o1, o2):
        a = np.array(o); assert set(np.unique(a[..., 3])) <= {0, 255}
        w.blob(zlib.compress(a.tobytes(), 9))
    return w.b


BULB_SKIP = {'C11': [(140, 188, 396, 330)], 'C13': [(0, 0, 282, 511), (460, 250, 511, 511)],
             'C12': [(105, 0, 268, 511), (0, 110, 268, 511), (268, 0, 511, 122), (370, 122, 511, 250), (268, 375, 440, 511)]}


def make_bulbs(d, sid, texs, sheet, grp):
    w = W()
    put_tex(w, _tex_rec(f"{d}/{sheet}.png", texs))
    w.put("bB", grp, 3).put("B", len(BULB_SKIP[sheet]))
    for b in BULB_SKIP[sheet]: w.put("4H", *b)
    for q in (7, 2.2, 5, 3):
        r = int(4 * q + .5)
        k = np.exp(-.5 * (np.arange(-r, r + 1) / q) ** 2)
        k /= k.sum()
        w.put("H", len(k)).arr(k, "<f8")
    return w.b


for _s in ('C11', 'C12', 'C13'):
    for _g in ('0', '1', '2', 'all'):
        globals().setdefault('_BULBS', {})[('carnival', f'light_{_s}_{_g}.png')] = (5, (lambda s, g: lambda d, sid, texs: make_bulbs(d, sid, texs, s, g))(_s, -1 if _g == 'all' else int(_g)))

MAKERS = {**_BULBS, ('clock', 'gap_town.png'): (1, make_town), ('clock', 'gap_castle.png'): (2, make_castle), ('clock', 'gap_strip.png'): (3, make_strip),
          ('clock', 'gap_gate.png'): (4, make_gate)}


SWAMP = {'decoded-swamp': dict(card=(.98, .99, .95)), 'decoded-swamp-evening': dict(card=(1, .96, .94))}


def _swamp_tools():
    import os, sys
    here = os.path.dirname(os.path.abspath(__file__))   # (src\tools; MVC2_TOOLS when run from elsewhere)
    for p in [os.path.join(os.environ.get("MVC2_TOOLS", here), "swampgaps")]:
        if p not in sys.path: sys.path.insert(0, p)


def make_shade(d, sid, texs):
    """the wall card's box on C11, worked out as sg_build.shaded_card does from the (rebuilt) model"""
    import os
    _swamp_tools()
    import sg_view as V
    vs, cs, ts, fs = V.load_obj(os.path.join(d, 'C11_one_zero.obj'))
    part = V.comps(vs, fs)
    for n in range(part.max() + 1):
        tri = fs[part == n]
        q = vs[np.unique(tri[:, :, 0])]
        if -1800 < q[:, 0].min() < -1700 and -1250 < q[:, 2].min() < -1200: break
    else: raise ValueError("wall card not found")
    uv = ts[np.unique(tri[:, :, 1])]
    Wd = H = 512
    b = [max(0, int(uv[:, 0].min() * Wd) - 3), max(0, int(uv[:, 1].min() * H) - 3), min(Wd, int(uv[:, 0].max() * Wd) + 4), min(H, int(uv[:, 1].max() * H) + 4)]
    w = W()
    put_tex(w, _tex_rec(f"{d}/C11.png", texs))
    return w.put("4H", *b).arr(np.array(SWAMP[sid]['card'], np.float32), "<f4").b


def make_water(d, sid, texs):
    from PIL import Image as I
    c18 = I.open(f"{d}/C18.png").convert('RGB')
    tile = np.asarray(c18.resize((64 * 24, 64 * 2), I.BICUBIC)).astype(np.float32) / 255
    st = np.concatenate([tile, tile[::-1], tile], 0)[:306, :1500]
    l = st.mean(-1, keepdims=True)
    l = l.mean(1, keepdims=True) * .7 + l * .3
    med = np.median(l)
    assert med.dtype == np.float32
    w = W()
    put_tex(w, _tex_rec(f"{d}/C18.png", texs))
    return w.put("f", float(med)).b


def make_drum(d, sid, texs):
    from PIL import Image as I
    tex = I.open(f"{d}/C13.png").convert('RGB')
    orn = tex.crop((226, 58, 277, 118)).transpose(I.FLIP_TOP_BOTTOM)
    oa = np.asarray(orn).astype(np.float32).mean(-1)
    q = np.quantile(oa, .62)
    assert q.dtype == np.float64 or q.dtype == np.float32
    b = np.asarray(tex.crop((300, 180, 500, 400))).reshape(-1, 3).astype(np.float32) / 255
    bc = b[b.mean(-1) > np.quantile(b.mean(-1), .985)].mean(0)
    assert bc.dtype == np.float32
    u = np.linspace(-1, 1, 512, dtype=np.float32)[None, :, None]
    shade = (1 - .30 * np.abs(u) ** 3).ravel()
    assert shade.dtype == np.float32
    bm = I.new('L', (512, 640), 0)
    g = ImageDraw.Draw(bm)
    for y in range(22, 640, 54):
        for x in (14, 512 - 14):
            g.ellipse((x - 10, y - 10, x + 10, y + 10), fill=255)
    w = W()
    put_tex(w, _tex_rec(f"{d}/C13.png", texs))
    w.put("d", float(q)).arr(bc, "<f4").arr(shade, "<f4").blob(zlib.compress(np.asarray(bm).tobytes(), 9))
    make_drum.qtype = q.dtype
    return w.b


HILLS = {'gap_hill_far.png': (lambda q: q[:, 2].max() < -15000 and 5000 < q[:, 1].max() < 6000, 1050, 1130, 380, 538, 1.15, None),
         'gap_hill_near.png': (lambda q: -12400 < q[:, 2].max() < -12300 and q[:, 1].max() > 2000, 1010, 1205, 468, 566, 1.3,
                               [(1010, 560), (1070, 541), (1130, 526), (1180, 506), (1208, 499), (1245, 504), (1310, 524), (1390, 541), (1465, 556)])}


def make_hill(d, sid, texs, name):
    """the card's triangles where the wide view shows them (sg_build hill: the card is the stage's own model; its corners,
    projected, are stored: 12 doubles a triangle)"""
    import os
    _swamp_tools()
    import sg_view as V
    pick, xa, xs, y0, y1, stretch, curve = HILLS[name]
    vs, cs, ts, fs = V.load_obj(os.path.join(d, 'C12_one_zero_near.obj'))
    part = V.comps(vs, fs)
    n = next(c for c in range(part.max() + 1) if pick(vs[np.unique(fs[part == c][:, :, 0])]))
    Pj = V.proj(V.cam(3.0, 0.0), vs, 1600, 900)
    w = W()
    put_tex(w, _tex_rec(f"{d}/C12.png", texs))
    w.arr(np.array([xa, xs, y0, y1, stretch], float), "<f8")
    tri = fs[part == n]
    w.put("H", len(tri))
    for tr in tri: w.arr(np.concatenate([Pj[tr[:, 0], :2].ravel(), ts[tr[:, 1]].ravel()]), "<f8")
    w.put("B", len(curve) if curve else 0)
    if curve: w.arr(np.array(curve, float), "<f8")
    return w.b


MAKERS.update({('swamp', 'gap_hill_far.png'): (9, lambda d, sid, texs: make_hill(d, sid, texs, 'gap_hill_far.png')),
               ('swamp', 'gap_hill_near.png'): (9, lambda d, sid, texs: make_hill(d, sid, texs, 'gap_hill_near.png'))})
CAVES = {'gap_cave_back.png': ('back_wall', 5), 'gap_cave_inner.png': ('inner_wall', 4), 'gap_cave_roof.png': ('roof', 1),
         'gap_cave_lip.png': ('roof_lip', 2), 'gap_cave_left.png': ('left_wall', 3), 'gap_cave_near.png': ('near_edge', 0)}


def make_cave(d, sid, texs, name):
    """sg_build's plate function run with a plate that only writes down what it is asked to do (our layout: where each
    piece goes, its size / turn / tint, our outlines and the plate's grade) -> family 10 parameters"""
    import inspect
    from PIL import Image as I
    _swamp_tools()
    import sg_build as B
    fn_name, gkind = CAVES[name]
    sheets_used, pieces, pows, ops = [], [], [], []

    def sheet_ix(sh):
        if sh not in sheets_used: sheets_used.append(sh)
        return sheets_used.index(sh)

    def piece_ix(pn):
        for i, p in enumerate(pieces):
            if p[0] == pn: return i
        sh, poly = B.PIECE[pn]
        if sid.endswith('evening') and pn.startswith('slab'): sh = 'day C12'   # (the day stage's sheet: see cave_sheet)
        xs, ys = zip(*poly)
        b = (min(xs), min(ys), max(xs) + 1, max(ys) + 1)
        k = 6
        m = I.new('L', ((b[2] - b[0]) * k, (b[3] - b[1]) * k), 0)
        ImageDraw.Draw(m).polygon([((x - b[0] + .5) * k, (y - b[1] + .5) * k) for x, y in poly], fill=255)
        el, er = B.ENDS.get(pn, (0, 0))
        pieces.append((pn, sheet_ix(sh), b, np.asarray(m).copy(), len(pn) * 37 + ord(pn[0]), el, er, int(pn in ('cliff', 'wall'))))
        return len(pieces) - 1

    def pow_ix(g):
        if g == 1.0: return 255
        for i, (gg, _) in enumerate(pows):
            if gg == g: return i
        pows.append((g, np.power(np.clip(np.arange(256).astype(np.float32) / 255, 0, 1), g)))
        return len(pows) - 1

    class Rec:
        def __init__(s, sh, x0, y0, x1, y1):
            s.x0, s.y0 = x0, y0
            s.W, s.H = int((x1 - x0) * B.S), int((y1 - y0) * B.S)
            s._im = I.new('RGBA', (s.W, s.H), (0, 0, 0, 0))

        @property
        def im(s): return s._im

        @im.setter
        def im(s, v): ops.append(W().put("Bi", 4, s.x0).b)   # (near_edge sets the picture after its fade)

        def stamp(s, pn, cx, cy, sc, sy=None, rot=0, flip=False, bright=1.0, sat=1.0, tint=(1, 1, 1), shadow=.6, gamma=1.0, up=False):
            pi = piece_ix(pn)
            b = pieces[pi][2]
            sw, sh_ = (b[2] - b[0]) * 6, (b[3] - b[1]) * 6
            w, h = max(2, int(sw / 6 * sc * B.S)), max(2, int(sh_ / 6 * (sy or sc) * B.S))
            o = W().put("B3B2HB", 2, pi, int(bool(up)), int(bool(flip)), w, h, int(bool(rot)))
            rw, rh = w, h
            if rot:
                m, rw, rh = P.rotate_matrix(w, h, rot)
                o.arr(np.array(m, float), "<f8").put("2H", rw, rh)
            px, py = int((cx - s.x0) * B.S - rw / 2), int((cy - s.y0) * B.S - rh / 2)
            o.put("B", pow_ix(gamma)).put("2d", sat, bright).arr(np.array(tint, float), "<f8").put("d", shadow or 0.0)
            o.put("3i", px, py, int(9 * B.S))
            ops.append(o.b)

        def fill(s, poly, col, seed=3):
            m = I.new('L', (s.W, s.H), 0)
            ImageDraw.Draw(m).polygon([((x - s.x0) * B.S, (y - s.y0) * B.S) for x, y in poly], fill=255)
            ops.append(W().put("B", 1).blob(zlib.compress(np.asarray(m).tobytes(), 9)).arr(np.array(col, float), "<f8").put("H", seed).b)

        def grade(s, fn):
            assert fn.__qualname__.split('.')[0] == fn_name
            Pp = B.PAL[sid]
            ops.append(W().put("B", 3).put("B", gkind).put("2i", s.x0, s.y0).arr(np.array(Pp['warm'], float), "<f8")
                       .arr(np.array(Pp['fog'], float), "<f8").put("d", Pp['mist']).b)
    real = B.Plate
    B.Plate = Rec
    try:
        p = getattr(B, fn_name)(None, B.PAL[sid])
    except NotImplementedError:
        return None
    finally:
        B.Plate = real
    maxw = inspect.signature(real.write).parameters['maxw'].default
    w = W().put("B", len(sheets_used))
    for sh in sheets_used:
        if sh != 'day C12':
            put_tex(w.put("B", 0), _tex_rec(f"{d}/{sh}.png", texs)); continue
        import json, os, mvc2rom, stagescene as S
        dd = os.path.join(os.path.dirname(os.path.normpath(d)), 'decoded-swamp')
        entry = 0x322 + 2 * json.load(open(os.path.join(dd, 'stage.json'), encoding='utf-8-sig'))['base']
        rom = mvc2rom.Rom()
        dsd, dtd = rom.file(entry - 1), rom.file(entry)
        dtex = [(t, np.frombuffer(S.decode_texture(dtd, t), np.uint8).reshape(t["h"], t["w"], 4)) for t in S.Scene(dsd).textures]
        w.put("B", 1).put("HI", entry, zlib.crc32(dtd))
        put_tex(w, _tex_rec(os.path.join(dd, 'C12.png'), dtex))
        w.arr(B.Sheets(sid).lut.astype(np.uint8), "u1")   # (a brightness -> colour curve, 768 bytes: sg_build's match of the two sheets)
    w.put("B", len(pows))
    for g, t in pows: w.put("d", g).arr(t, "<f4")
    w.put("B", len(pieces))
    for pn, si, b, m, seed, el, er, cw in pieces:
        w.put("B4H", si, *b).blob(zlib.compress(m.tobytes(), 9)).put("H3B", seed, el, er, cw)
    w.put("3H", p.W, p.H, maxw).put("H", len(ops))
    for o in ops: w.b += o
    return w.b


def _carn():
    import os, sys
    here = os.path.dirname(os.path.abspath(__file__))
    for p in ("swampgaps", "carnivalgaps"):
        p = os.path.join(os.environ.get("MVC2_TOOLS", here), p)
        if p not in sys.path: sys.path.insert(0, p)
    import cg_build
    return cg_build


def _carn_head(d, texs, sheets, model, x0, y0, x1, y1):
    B = _carn()
    c = B.CAM
    w = W().put("B", len(sheets))
    for sh in sheets: put_tex(w, _tex_rec(f"{d}/{sh}.png", texs))
    w.blob(model.encode()).arr(np.array([c['p00'], c['p11'], c['m9'], c['y'], c['x']], float), "<f8")
    return w.put("4i", x0, y0, x1, y1).put("H", 2048)


def _stamp_args(w, cx, base, flip, haze, hcol, bright, foot):
    w.put("2d", cx, base).put("B", int(bool(flip))).put("d", haze).arr(np.asarray(hcol, np.float32), "<f4").put("2d", bright, foot)


def make_skyline(d, sid, texs, near):
    """cg_build.skyline (its lists of buildings, as there)"""
    B = _carn()
    P_ = B.PAL[sid]
    hz = np.array(P_['haze'], np.float32)
    mix = lambda n, k: tuple(hz * (1 - k) + np.array(P_[n], np.float32) * k)
    sheets = sorted({B.BUILD[n][2] for n in B.BUILD})
    ops = []
    if not near:
        w = _carn_head(d, texs, sheets, 'C11_one_zero.obj', -80, 130, 1680, 660)
        ops.append(W().put("B", 1).put("2d", 520, 22).put("H", 5).arr(np.asarray(mix('low', .35), np.float32), "<f4").put("d", 1.).arr(hz, "<f4").b)
        lst = (('tower3', 250, 560, 190, 0, .62), ('tower1', 372, 560, 250, 1, .62), ('castle', 1545, 590, 395, 1, .52),
               ('tower2', 1345, 570, 250, 0, .60), ('tower3', 985, 560, 170, 1, .60), ('tower1', 1118, 570, 190, 0, .58))
        hcol, bright, foot = mix('low', .30), 1.15, .35
    else:
        w = _carn_head(d, texs, sheets, 'C11_one_zero.obj', -80, 150, 1680, 660)
        ops.append(W().put("B", 1).put("2d", 566, 14).put("H", 17).arr(np.asarray(mix('dark', .45), np.float32), "<f4").put("d", 1.).arr(hz, "<f4").b)
        lst = (('castle', 92, 606, 372, 0, .24), ('tower4', 262, 606, 215, 1, .30), ('tower2', 1420, 606, 160, 1, .30), ('ghosthouse', 1500, 606, 150, 0, .26),
               ('tower3', 1098, 606, 150, 0, .30), ('ghosthouse', 1150, 606, 92, 1, .34))
        hcol, bright, foot = tuple(hz), 1.12, .40
    for nm, x, base, h, f, z in lst:
        mf, k, sh = B.BUILD[nm]
        assert mf == 'C11_one_zero'
        o = W().put("B", 2).put("BH", sheets.index(sh), k).put("d", h * B.S)
        _stamp_args(o, x, base, f, z, hcol, bright, foot)
        ops.append(o.b)
    if near:
        ops.append(W().put("B", 5).arr(np.array(P_['haze'], np.float32), "<f4").arr(np.array(P_['low'], np.float32), "<f4").b)
    w.put("H", len(ops))
    for o in ops: w.b += o
    return w.b


def make_fence(d, sid, texs):
    """cg_build.fence_fair: the tower, our tent (its mesh stored: ours), our strings of bulbs (their outlines stored)"""
    from PIL import Image as I
    B = _carn()
    P_ = B.PAL[sid]
    x0, y0, x1, y1 = 130, 330, 470, 640
    w = _carn_head(d, texs, ['C11', 'C13'], 'C11_one_zero.obj', x0, y0, x1, y1)
    S_ = B.S
    PW, PH = int((x1 - x0) * S_), int((y1 - y0) * S_)
    hz = tuple(np.array(P_['haze'], np.float32) * .62)
    ops = []
    mf, k, sh = B.BUILD['tower2']
    o = W().put("B", 2).put("BH", 0, k).put("d", 196 * S_); _stamp_args(o, 284, 606, False, .12, hz, 1.1, .25); ops.append(o.b)
    Vv, C, T, F = B.tent(0, 0, 100, 0, 78, 172, 10, .2, key=.75).arr()
    assert (F[:, :, 0] == F[:, :, 1]).all()
    o = W().put("B", 3).put("I", len(Vv)).arr(Vv, "<f8").arr(C, "<f8").arr(T, "<f8").put("I", len(F)).arr(F[:, :, 0], "<i4").put("B", 1).put("d", 152)
    _stamp_args(o, 214, 604, False, .06, hz, 1.1, .18); ops.append(o.b)
    for pts, sag, n, r, glow in ((((186, 452), (300, 436)), 14, 9, 1.6, 5.), (((176, 520), (290, 512)), 9, 9, 1.4, 4)):
        (xa, ya), (xb, yb) = pts
        m = I.new('L', (PW, PH), 0); g = ImageDraw.Draw(m)
        wire = I.new('L', (PW, PH), 0)
        pt = lambda t: ((xa + (xb - xa) * t - x0) * S_, (ya + (yb - ya) * t + sag * 4 * t * (1 - t) - y0) * S_)
        ImageDraw.Draw(wire).line([pt(i / 40) for i in range(41)], fill=170, width=2)
        for i in range(n):
            x, y = pt((i + .5) / n)
            g.ellipse((x - r * S_, y - r * S_, x + r * S_, y + r * S_), fill=255)
        ops.append(W().put("B", 4).blob(zlib.compress(np.asarray(wire).tobytes(), 9)).blob(zlib.compress(np.asarray(m).tobytes(), 9))
                   .put("d", glow * S_ * .5).arr(np.array(P_['bulb'], np.float32), "<f4").b)
    w.put("H", len(ops))
    for o in ops: w.b += o
    return w.b


MAKERS.update({('carnival', 'gap_skyline_far.png'): (11, lambda d, sid, texs: make_skyline(d, sid, texs, False)),
               ('carnival', 'gap_skyline_near.png'): (11, lambda d, sid, texs: make_skyline(d, sid, texs, True)),
               ('carnival', 'gap_fence_fair.png'): (11, make_fence)})
USES_MODEL = {'gap_skyline_far.png': 'C11_one_zero.obj', 'gap_skyline_near.png': 'C11_one_zero.obj', 'gap_fence_fair.png': 'C11_one_zero.obj'}


for _n in CAVES:
    MAKERS[('swamp', _n)] = (10, (lambda n: lambda d, sid, texs: make_cave(d, sid, texs, n))(_n))
MAKERS.update({('swamp', 'gap_cliff_shade.png'): (6, make_shade), ('swamp', 'gap_water_right.png'): (7, make_water),
               ('carnival', 'gap_carousel_drum.png'): (8, make_drum)})


def make_soft(d, sid, texs, name):
    """(sizes and kept detail: desert_ground_lod.py BANDS)"""
    w_, h_, keep, *rep = SOFT[name]   # (rep: how often it stands across / down in its picture, desert_fast.py BANDS)
    w = put_tex_w(_tex_rec(f"{d}/C17_ground.png", texs)).put("2H", w_, h_).put("d", keep)
    return (w.put("2H", *rep) if rep else w).b


def put_tex_w(rec):
    w = W()
    put_tex(w, rec)
    return w


SOFT = {'C17_ground_far%d.png' % (i + 1): q for i, q in enumerate(((256, 64, 1.0), (128, 32, 1.0), (128, 16, .9, 8, 4), (64, 8, .75, 16, 8), (32, 4, .6, 32, 16), (16, 2, .45, 64, 32), (16, 2, .3, 64, 32), (16, 2, .15, 64, 64)))}
MAKERS.update({('desert', n): (14 if len(SOFT[n]) > 3 else 12, (lambda n: lambda d, sid, texs: make_soft(d, sid, texs, n))(n)) for n in SOFT})
MAKERS[('lava', 'Floor_n_mxfiwjd2.png')] = (13, lambda d, sid, texs: put_tex_w(_tex_rec(f"{d}/C17.png", texs)).put("d", 2.0).b)


def make(d, sid, name, texs, target, td, dec, files=None):
    """-> (record bytes, correction or None) for a derived picture, or None"""
    group = 'clock' if sid in CLOCK else 'carnival' if sid.startswith('decoded-carnival') else 'swamp' if sid.startswith('decoded-swamp') else 'desert' if sid.startswith('decoded-desert') else 'lava' if sid == 'decoded-cave-lava' else None
    m = MAKERS.get((group, name))
    if not m: return None
    fam, fn = m
    params = fn(d, sid, texs)
    if params is None: return None   # (can't be made here: stays stored)
    got = FAMILIES[fam](R(bytes(params)), td, dec, files) if fam in NEEDS_FILES else FAMILIES[fam](R(bytes(params)), td, dec)
    if got.shape[2] == 3: got = with_alpha(got)
    if got.shape != target.shape: raise ValueError("%s: computed %s, file %s" % (name, got.shape, target.shape))
    return record(fam, params, got, target)

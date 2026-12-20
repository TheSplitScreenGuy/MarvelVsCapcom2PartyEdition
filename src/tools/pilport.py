"""Bit-exact numpy versions of the few Pillow operations the stage gap pictures use (fix 5, 2026-12-20). They are the
reference the installer's C++ (src\\installer\\mvr1derive.h) mirrors; tested against Pillow itself (pilport_test.py)."""
import math
import numpy as np

PB = 22   # Resample.c PRECISION_BITS (32 - 8 - 2)


def _bilinear(x):
    x = abs(x)
    return 1.0 - x if x < 1.0 else 0.0


def _bicubic(x):
    a = -0.5
    x = abs(x)
    if x < 1.0: return ((a + 2.0) * x - (a + 3.0)) * x * x + 1
    if x < 2.0: return (((x - 5) * x + 8) * x - 4) * a
    return 0.0


def _sinc(x):
    if x == 0.0: return 1.0
    x = x * math.pi
    return math.sin(x) / x


def _lanczos(x):
    if -3.0 <= x < 3.0: return _sinc(x) * _sinc(x / 3)
    return 0.0


FILTERS = {"bilinear": (_bilinear, 1.0), "bicubic": (_bicubic, 2.0), "lanczos": (_lanczos, 3.0)}


def coeffs(in_size, in0, in1, out_size, flt):
    """Resample.c precompute_coeffs: -> (ksize, bounds [(xmin, n)], kk float64 [out, ksize])"""
    fn, sup = FILTERS[flt]
    scale = filterscale = (in1 - in0) / out_size
    if filterscale < 1.0: filterscale = 1.0
    support = sup * filterscale
    ksize = int(math.ceil(support)) * 2 + 1
    kk = np.zeros((out_size, ksize))
    bounds = []
    for xx in range(out_size):
        center = in0 + (xx + 0.5) * scale
        ww = 0.0
        ss = 1.0 / filterscale
        xmin = int(center - support + 0.5)
        if xmin < 0: xmin = 0
        xmax = int(center + support + 0.5)
        if xmax > in_size: xmax = in_size
        xmax -= xmin
        for x in range(xmax):
            w = fn((x + xmin - center + 0.5) * ss)
            kk[xx, x] = w
            ww += w
        for x in range(xmax):
            if ww != 0.0: kk[xx, x] /= ww
        bounds.append((xmin, xmax))
    return ksize, bounds, kk


def _fixed(kk):
    return np.where(kk < 0, np.trunc(-0.5 + kk * (1 << PB)), np.trunc(0.5 + kk * (1 << PB))).astype(np.int64)


def _pass_u8(a, bounds, kk, axis):
    """one resample pass of a uint8 array along axis (1 = x, 0 = y), fixed point as Resample.c"""
    k = _fixed(kk)
    a = np.moveaxis(a, axis, 0).astype(np.int64)
    out = np.empty((len(bounds),) + a.shape[1:], np.uint8)
    for i, (x0, n) in enumerate(bounds):
        ss = np.full(a.shape[1:], 1 << (PB - 1), np.int64)
        for x in range(n): ss += a[x0 + x] * k[i, x]
        out[i] = np.clip(ss >> PB, 0, 255)
    return np.moveaxis(out, 0, axis)


def _pass_f32(a, bounds, kk, axis):
    a = np.moveaxis(a, axis, 0).astype(np.float64)
    out = np.empty((len(bounds),) + a.shape[1:], np.float32)
    for i, (x0, n) in enumerate(bounds):
        ss = np.zeros(a.shape[1:])
        for x in range(n): ss = ss + a[x0 + x] * kk[i, x]
        out[i] = ss
    return np.moveaxis(out, 0, axis)


def resize(a, w, h, flt, box=None):
    """Image.resize of an 'L' / 'RGB' / 'RGBa' (uint8 HxW[xC]) or 'F' (float32 HxW) picture; no premultiplying here."""
    H, W = a.shape[:2]
    if (H, W) == (h, w) and box in (None, (0, 0, W, H)): return a.copy()
    box = box or (0, 0, W, H)
    need_h = w != W or box[0] or box[2] != w
    need_v = h != H or box[1] or box[3] != h
    kh = coeffs(W, box[0], box[2], w, flt)
    kv = coeffs(H, box[1], box[3], h, flt)
    bh, bv = list(kh[1]), list(kv[1])
    pas = _pass_f32 if a.dtype == np.float32 else _pass_u8
    if not (H - h > 0 and H - h > (W - w) * 2):   # (Resample.c: the vertical pass first when the height shrinks more than twice the width does)
        y_first, y_last = bv[0][0], bv[-1][0] + bv[-1][1]
        if need_h:
            bv = [(y0 - y_first, n) for y0, n in bv]
            a = pas(a[y_first:y_last], bh, kh[2], 1)
        if need_v:
            a = pas(a, bv, kv[2], 0)
    else:
        x_first, x_last = bh[0][0], bh[-1][0] + bh[-1][1]
        if need_v:
            bh = [(x0 - x_first, n) for x0, n in bh]
            a = pas(a[:, x_first:x_last], bv, kv[2], 0)
        if need_h:
            a = pas(a, bh, kh[2], 1)
    return a


# ---- RGBA <-> premultiplied (Convert.c rgbA2rgba / rgba2rgbA)
def premultiply(a):
    a = a.astype(np.int64)
    al = a[..., 3:]
    t = a[..., :3] * al + 128
    return np.concatenate([((t >> 8) + t) >> 8, al], -1).astype(np.uint8)


def unpremultiply(a):
    a = a.astype(np.int64)
    al = a[..., 3:]
    c = np.where((al == 0) | (al == 255), a[..., :3], np.minimum(255, (255 * a[..., :3]) // np.maximum(al, 1)))
    return np.concatenate([c, al], -1).astype(np.uint8)


def resize_rgba(a, w, h, flt):
    if a.shape[:2] == (h, w): return a.copy()   # (Image.resize: same size = a copy)
    return unpremultiply(resize(premultiply(a), w, h, flt))


# ---- BoxBlur.c (GaussianBlur = 3 box blurs each way)
def _blur_radius(radius, passes=3):
    f = np.float32
    radius = f(radius)
    sigma2 = f(radius * radius / f(passes))
    L = f(math.sqrt(12.0 * float(sigma2) + 1.0))
    l = f(math.floor((float(L) - 1.0) / 2.0))
    a = f(f(2) * l + f(1)) * f(l * f(l + f(1)) - f(3) * sigma2)
    a = f(a / f(f(6) * f(sigma2 - f(l + f(1)) * f(l + f(1)))))
    return f(l + a)


def _line_blur(a, radius_f):
    """ImagingHorizontalBoxBlur on every row of a (int64 HxW[xC] array) at once"""
    f = np.float32
    radius = int(radius_f)
    ww = int(f(1 << 24) / f(f(radius_f) * f(2) + f(1)))
    fw = ((1 << 24) - (radius * 2 + 1) * ww) // 2
    W = a.shape[1]
    lastx = W - 1
    edgeA = min(radius + 1, W)
    edgeB = max(W - radius - 1, 0)
    L = lambda i: a[:, i]
    acc = L(0) * (radius + 1)
    for x in range(edgeA - 1): acc = acc + L(x)
    acc = acc + L(lastx) * (radius - edgeA + 1)
    out = np.empty_like(a)

    def step(x, sub, add, l, r):
        nonlocal acc
        acc = acc + L(add) - L(sub)
        bulk = (acc * ww + (L(l) + L(r)) * fw) & 0xFFFFFFFF
        out[:, x] = (bulk + (1 << 23)) >> 24
    if edgeA <= edgeB:
        for x in range(edgeA): step(x, 0, x + radius, 0, x + radius + 1)
        for x in range(edgeA, edgeB): step(x, x - radius - 1, x + radius, x - radius - 1, x + radius + 1)
        for x in range(edgeB, lastx + 1): step(x, x - radius - 1, lastx, x - radius - 1, lastx)
    else:
        for x in range(edgeB): step(x, 0, x + radius, 0, x + radius + 1)
        for x in range(edgeB, edgeA): step(x, 0, lastx, 0, lastx)
        for x in range(edgeA, lastx + 1): step(x, x - radius - 1, lastx, x - radius - 1, lastx)
    return out


def gaussian_blur(a, radius):
    """ImageFilter.GaussianBlur(radius) of a uint8 HxW or HxWxC picture (channels on their own)"""
    r = _blur_radius(radius)
    b = a.astype(np.int64)
    if r != 0:
        for _ in range(3): b = _line_blur(b, r)
        b = np.swapaxes(b, 0, 1)
        for _ in range(3): b = _line_blur(b, r)
        b = np.swapaxes(b, 0, 1)
    return b.astype(np.uint8)


# ---- AlphaComposite.c
def alpha_composite(dst, src):
    d, s = dst.astype(np.int64), src.astype(np.int64)
    sa, da = s[..., 3:], d[..., 3:]
    blend = da * (255 - sa)
    outa255 = sa * 255 + blend
    coef1 = (sa * 255 * 255 * (1 << 7)) // np.maximum(outa255, 1)
    coef2 = 255 * (1 << 7) - coef1
    t = s[..., :3] * coef1 + d[..., :3] * coef2 + (0x80 << 7)
    c = (((t >> 8) + t) >> 8) >> 7
    t = outa255 + 0x80
    al = ((t >> 8) + t) >> 8
    out = np.concatenate([c, al], -1)
    return np.where(sa == 0, d, out).astype(np.uint8)


# ---- Blend.c (Image.blend)
def blend(a, b, alpha):
    f = np.float32
    al = f(alpha)
    x = a.astype(np.int64)
    v = x.astype(np.float32) + al * (b.astype(np.int64) - x).astype(np.float32)
    return v.astype(np.int64).astype(np.uint8)


# ---- Geometry.c: the affine transform with the bicubic filter (Image.rotate(..., BICUBIC, expand=True) of an RGBA
# picture: premultiplied first, as Image.transform does it)
def affine_bicubic(a, w, h, m):
    """a: uint8 HxWxC; m: the 6 affine coefficients (output -> input) -> uint8 h x w x C"""
    H, W = a.shape[:2]
    C = a.shape[2]
    A = a.astype(np.float64)
    ys, xs = np.mgrid[0:h, 0:w]
    xi, yi = xs + 0.5, ys + 0.5
    xin = m[0] * xi + m[1] * yi + m[2]
    yin = m[3] * xi + m[4] * yi + m[5]
    ok = (xin >= 0.0) & (xin < W) & (yin >= 0.0) & (yin < H)
    xin, yin = xin - 0.5, yin - 0.5
    x = np.where(xin < 0.0, np.floor(xin), np.trunc(xin)).astype(np.int64)
    y = np.where(yin < 0.0, np.floor(yin), np.trunc(yin)).astype(np.int64)
    dx, dy = xin - x, yin - y
    x, y = x - 1, y - 1
    cx = [np.clip(x + i, 0, W - 1) for i in range(4)]

    def cub(v1, v2, v3, v4, d):
        p1 = v2
        p2 = -v1 + v3
        p3 = 2 * (v1 - v2) + v3 - v4
        p4 = -v1 + v2 - v3 + v4
        return p1 + d * (p2 + d * (p3 + d * p4))
    out = np.zeros((h, w, C), np.uint8)
    for c in range(C):
        def row(yy):
            yy = np.clip(yy, 0, H - 1)
            return cub(A[yy, cx[0], c], A[yy, cx[1], c], A[yy, cx[2], c], A[yy, cx[3], c], dx)
        v1 = row(y)
        v2 = np.where((y + 1 >= 0) & (y + 1 < H), row(y + 1), v1)
        v3 = np.where((y + 2 >= 0) & (y + 2 < H), row(y + 2), v2)
        v4 = np.where((y + 3 >= 0) & (y + 3 < H), row(y + 3), v3)
        v = cub(v1, v2, v3, v4, dy)
        o = np.where(v <= 0.0, 0, np.where(v >= 255.0, 255, np.trunc(np.clip(v, 0, 255))))
        out[..., c] = np.where(ok, o, 0)
    return out


def rotate_matrix(w, h, angle):
    """Image.rotate's matrix and size with expand=True (no centre / translate) -> (m, nw, nh)"""
    angle = angle % 360.0
    cx, cy = w / 2, h / 2
    angle = -math.radians(angle)
    m = [round(math.cos(angle), 15), round(math.sin(angle), 15), 0.0, round(-math.sin(angle), 15), round(math.cos(angle), 15), 0.0]
    tf = lambda x, y: (m[0] * x + m[1] * y + m[2], m[3] * x + m[4] * y + m[5])
    m[2], m[5] = tf(-cx, -cy)
    m[2] += cx
    m[5] += cy
    xx, yy = zip(*(tf(x, y) for x, y in ((0, 0), (w, 0), (w, h), (0, h))))
    nw = math.ceil(max(xx)) - math.floor(min(xx))
    nh = math.ceil(max(yy)) - math.floor(min(yy))
    m[2], m[5] = tf(-(nw - w) / 2.0, -(nh - h) / 2.0)
    return m, nw, nh


def rotate_rgba(a, m, nw, nh):
    return unpremultiply(affine_bicubic(premultiply(a), nw, nh, m))


# ---- Convert.c rgb2l
def to_l(rgb):
    a = rgb.astype(np.int64)
    return ((a[..., 0] * 19595 + a[..., 1] * 38470 + a[..., 2] * 7471 + 0x8000) >> 16).astype(np.uint8)


def bbox(m):
    """Image.getbbox of an 'L' picture: (x0, y0, x1, y1) of the non-zero pixels"""
    ys, xs = np.nonzero(m)
    return int(xs.min()), int(ys.min()), int(xs.max()) + 1, int(ys.max()) + 1


def paste(dst, src, x, y):
    """Image.paste(src, (x, y)) without a mask: clipped to dst"""
    h, w = src.shape[:2]
    H, W = dst.shape[:2]
    xa, ya, xb, yb = max(x, 0), max(y, 0), min(x + w, W), min(y + h, H)
    if xa < xb and ya < yb: dst[ya:yb, xa:xb] = src[ya - y:yb - y, xa - x:xb - x]


def crop(a, x0, y0, x1, y1):
    """Image.crop: outside the picture = zeros"""
    out = np.zeros((y1 - y0, x1 - x0) + a.shape[2:], a.dtype)
    paste(out, a, -x0, -y0)
    return out

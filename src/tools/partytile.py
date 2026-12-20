"""The Party Edition tile's box art for the game-select carousel (2026-12-19, capcom-audit fix 2).

Before, the 8th tile's texture gSel_Jacket20_BM was a copy of the MvC2 box art (Jacket05). Now it is a picture of
our own: src\\installer\\art\\party_tile.png, a 512 x 512 RGBA PNG (any other size is scaled to 512 x 512). Swap that
file for your own art and build the installer again. The installer adds the tile to the player's own menu.arc
(src\\tools\\menupatch.py). The PNG that ships now is a plain placeholder (user 2026-12-19: "add in a placeholder
image"); `partytile.py --placeholder <png>` draws it again (Noto Sans Black from src\\installer\\fonts, OFL).

  partytile.py <out.tex> [preview.png]     party_tile.png -> 512 x 512, 9 mips, BC7 (MT TEX v0xA3 format 0x36)

TEX header (read from the game's own jackets): "TEX\\0", u32 0x200090A3, u32 mips | w << 6 | h << 19 | 1 << 28,
u32 0x13601 (format 0x36 = BC7), then u64 offset per mip (from the file start), then the mips, biggest first.
BC7: mode 6 only (one subset, RGBA 7 bits + p-bit per endpoint, 4-bit indices); good enough for a menu picture.
Transparent pixels show the menu behind the tile; the game's own jackets have square corners.
"""
import os, struct, sys
import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
FONT = os.path.join(ROOT, 'src', 'installer', 'fonts', 'NotoSans-Black.ttf')
ART = os.path.join(ROOT, 'src', 'installer', 'art', 'party_tile.png')
S = 512


# ---------------------------------------------------------------- the placeholder picture
def placeholder(scale=2):
    """A plain coloured tile with PARTY / EDITION on it: no pictures."""
    W = S * scale
    f = lambda px: int(px * scale)
    img = Image.new('RGBA', (W, W), (58, 30, 110, 255))
    d = ImageDraw.Draw(img)
    d.rectangle([f(14), f(14), W - f(14), W - f(14)], outline=(255, 255, 255, 255), width=f(6))
    for text, cy, size in (('PARTY', 205, 124), ('EDITION', 315, 82)):
        d.text((W / 2, f(cy)), text, font=ImageFont.truetype(FONT, f(size)), fill=(255, 255, 255, 255), anchor='mm')
    return img.resize((S, S), Image.LANCZOS)


def load_art(path=ART):
    im = Image.open(path).convert('RGBA')
    return im if im.size == (S, S) else im.resize((S, S), Image.LANCZOS)

# ---------------------------------------------------------------- BC7 mode 6
W6 = np.array([0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64], np.int32)


def bc7_mode6(rgba):
    """rgba: h x w x 4 uint8 (h, w multiples of 4) -> bytes, blocks in row order."""
    h, w = rgba.shape[:2]
    B = rgba.reshape(h // 4, 4, w // 4, 4, 4).transpose(0, 2, 1, 3, 4).reshape(-1, 16, 4).astype(np.float64)
    n = len(B)
    mean = B.mean(1, keepdims=True); C = B - mean
    cov = np.einsum('nki,nkj->nij', C, C)
    v = np.ones((n, 4)) / 2.0
    for _ in range(12):
        v = np.einsum('nij,nj->ni', cov, v); v /= np.linalg.norm(v, axis=1, keepdims=True) + 1e-12
    t = np.einsum('nki,ni->nk', C, v)
    lo = mean[:, 0] + v * t.min(1)[:, None]; hi = mean[:, 0] + v * t.max(1)[:, None]
    best = None
    for p0 in (0, 1):
        for p1 in (0, 1):
            q0 = np.clip(np.round((lo - p0) / 2), 0, 127).astype(np.int32); q1 = np.clip(np.round((hi - p1) / 2), 0, 127).astype(np.int32)
            e0 = (q0 << 1) | p0; e1 = (q1 << 1) | p1
            pal = ((64 - W6)[None, :, None] * e0[:, None, :] + W6[None, :, None] * e1[:, None, :] + 32) >> 6   # n x 16 x 4
            dist = ((B[:, :, None, :] - pal[:, None, :, :]) ** 2).sum(-1)   # n x 16px x 16
            idx = dist.argmin(-1); err = np.take_along_axis(dist, idx[..., None], -1)[..., 0].sum(1)
            cand = (err, q0, q1, np.full(n, p0), np.full(n, p1), idx)
            if best is None:
                best = cand
            else:
                k = cand[0] < best[0]
                best = tuple(np.where(k[:, None] if a.ndim == 2 else k, a, b) for a, b in zip(cand, best))
    _, q0, q1, p0, p1, idx = best
    sw = idx[:, 0] >= 8   # the anchor index's top bit must be 0: swap the endpoints, flip the indices
    q0, q1 = np.where(sw[:, None], q1, q0), np.where(sw[:, None], q0, q1)
    p0, p1 = np.where(sw, p1, p0), np.where(sw, p0, p1)
    idx = np.where(sw[:, None], 15 - idx, idx)
    out = bytearray()
    for i in range(n):
        bits, pos = 0, 0

        def put(val, nb):
            nonlocal bits, pos
            bits |= (int(val) & ((1 << nb) - 1)) << pos; pos += nb
        put(1 << 6, 7)
        for c in range(4):
            put(q0[i, c], 7); put(q1[i, c], 7)
        put(p0[i], 1); put(p1[i], 1)
        put(idx[i, 0], 3)
        for k in range(1, 16): put(idx[i, k], 4)
        assert pos == 128
        out += bits.to_bytes(16, 'little')
    return bytes(out)


def tex(img):
    mips, level, data = [], img.convert('RGBA'), []
    size = S
    while size >= 2 and len(mips) < 9:
        lv = level if size == S else img.resize((size, size), Image.LANCZOS)
        a = np.array(lv)
        if size < 4:
            a = np.pad(a, ((0, 4 - size), (0, 4 - size), (0, 0)), mode='edge')
        data.append(bc7_mode6(a)); mips.append(size); size //= 2
    hdr = struct.pack('<4sIII', b'TEX\0', 0x200090A3, len(mips) | S << 6 | S << 19 | 1 << 28, 0x13601)
    off = 16 + 8 * len(mips); offs = []
    for b in data: offs.append(off); off += len(b)
    return hdr + struct.pack('<%dQ' % len(offs), *offs) + b''.join(data)


if __name__ == '__main__':
    if sys.argv[1] == '--placeholder':
        os.makedirs(os.path.dirname(os.path.abspath(sys.argv[2])), exist_ok=True)
        placeholder().save(sys.argv[2]); print('written', sys.argv[2]); sys.exit(0)
    im = load_art()
    t = tex(im)
    open(sys.argv[1], 'wb').write(t)
    if len(sys.argv) > 2: im.save(sys.argv[2])
    print('written', sys.argv[1], len(t), 'bytes, from', ART)
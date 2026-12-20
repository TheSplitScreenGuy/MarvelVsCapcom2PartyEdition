# CPS2 stage capture -> layer pictures (X-Men COTA first; see NOTES.md "CPS2 stages").
#   cps2stage.py render   <rom> <gfxram.bin> <outPrefix>          whole 64x64 maps of the 3 layers (one snapshot)
#   cps2stage.py assemble <rom> <rec.npz> <outPrefix> [t0] [t1]   stitch the visible windows of a cps2watch / cotafight
#                                                                 -Record recording into world pictures (per layer)
# gfxram.bin = the 68000's 0x900000-0x92FFFF (video RAM) from the collection's emulator (flat 68000 address space:
# program ROM found in memory -> base; 0x900000 = base + 0x900000). Layout seen in X-Men COTA:
#   0x908000 scroll1 (8x8), 0x90C000 scroll2 (16x16), 0x910000 scroll3 (32x32), 0x914000 palettes
#   (6 pages x 32 x 16 words: sprites, scroll1, scroll2, scroll3, ...). Map entry = u16 code, u16 attr
#   (palette & 0x1F, flip x 0x20, flip y 0x40). Colour 0xBRGB (B = brightness). Pen 15 = transparent.
# Scroll registers: the game's shadow at 0xFF4B80 = s1x s1y s2x s2y s3x s3y (signed); screen pixel (sx, sy) shows
# layer pixel (sx + 64 + x, sy + 16 + y); screen 384 x 224.
# Graphics (cps2gfx.py): 4bpp packed, low nibble = left pixel; all scroll layer tiles start 8 MB in:
#   8x8 = 64 bytes (rows of 8 bytes; even map columns use the left 4 bytes, odd columns the right 4), code + 0x20000
#   16x16 = 128 bytes (rows of 8), code + 0x10000;  32x32 = 512 bytes (rows of 16), code + 0x4000.
import os, struct, sys
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import cps2gfx

# name: (map offset in video RAM from 0x900000, tile size, palette page, tile bank)
LAYERS = {"s1": (0x8000, 8, 1, 0x20000), "s2": (0xC000, 16, 2, 0x10000), "s3": (0x10000, 32, 3, 0x4000)}

def palette(ram, page, off=0x14000):
    w = np.frombuffer(ram, "<u2", 512, off + page * 0x400).astype(np.int32)
    bright = 0x0F + ((w >> 12) << 1)
    r = ((w >> 8) & 15) * 0x11 * bright // 0x2D
    g = ((w >> 4) & 15) * 0x11 * bright // 0x2D
    b = (w & 15) * 0x11 * bright // 0x2D
    rgba = np.stack([r, g, b, np.full_like(r, 255)], -1).clip(0, 255).astype(np.uint8)
    return rgba.reshape(32, 16, 4)

def map_index(size, col, row):
    if size == 16: return (row & 0x0F) + ((col & 0x3F) << 4) + ((row & 0x30) << 6)
    if size == 32: return (row & 0x07) + ((col & 0x3F) << 3) + ((row & 0x38) << 6)
    return (row & 0x1F) + ((col & 0x3F) << 5) + ((row & 0x20) << 6)

def tiles(G, codes, cols, size, bank):
    """Pixel indices for an array of tile codes -> (..., size, size)."""
    if size == 8:
        base = (bank + codes.astype(np.int64)) * 64 + (cols & 1) * 4
        b = G[base[..., None, None] + np.arange(8)[:, None] * 8 + np.arange(4)]
    else:
        rb = size // 2
        base = (bank + codes.astype(np.int64)) * (rb * size)
        b = G[base[..., None, None] + np.arange(size)[:, None] * rb + np.arange(rb)]
    return np.stack([b & 15, b >> 4], -1).reshape(*codes.shape, size, size)

def render_window(G, ram, layer, x0, y0, w, h, pal_ram=None, pal_off=0x14000):
    """Layer pixels for map-space rect (x0, y0, w, h) (wraps) -> RGBA (h, w, 4)."""
    moff, size, page, bank = LAYERS[layer]
    pal = palette(pal_ram if pal_ram is not None else ram, page, pal_off)
    c0, r0 = x0 // size, y0 // size
    nc, nr = (x0 + w - 1) // size - c0 + 1, (y0 + h - 1) // size - r0 + 1
    cols = (np.arange(nc) + c0) & 63
    rows = (np.arange(nr) + r0) & 63
    C, R = np.meshgrid(cols, rows)
    idx = np.vectorize(lambda c, r: map_index(size, c, r))(C, R)
    words = np.frombuffer(ram, "<u2", 0x2000, moff)
    codes, attrs = words[idx * 2], words[idx * 2 + 1]
    t = tiles(G, codes, C, size, bank)
    fx = (attrs & 0x20) != 0; fy = (attrs & 0x40) != 0
    t = np.where(fx[..., None, None], t[..., :, ::-1], t)
    t = np.where(fy[..., None, None], t[..., ::-1, :], t)
    px = pal[(attrs & 0x1F)[..., None, None], t]
    px[t == 15, 3] = 0
    img = px.transpose(0, 2, 1, 3, 4).reshape(nr * size, nc * size, 4)
    ox, oy = x0 - c0 * size, y0 - r0 * size
    return img[oy:oy + h, ox:ox + w]

def render(gfx, ram, layer):
    G = np.frombuffer(gfx, np.uint8)
    n = 64 * LAYERS[layer][1]
    return render_window(G, ram, layer, 0, 0, n, n)

def s16(v): return v - 0x10000 if v >= 0x8000 else v

def assemble(gfx, rec, t0=0.0, t1=1e9, steady=False, data=None):
    """rec: cps2watch npz with rff4b80 (regs), r908000 (0xF000 bytes from 0x908000), r914000 (palettes).
    Returns {layer: (world RGBA, (originX, originY))}: each sample's visible window pasted at its scroll position.
    steady: per layer only the samples whose palette page is the most common one (hit flashes / fades change it), unless
    that leaves under 30 % (a layer with palette animation)."""
    G = np.frombuffer(gfx, np.uint8)
    z = data if data is not None else np.load(rec)   # (data: a dict with the same arrays - e.g. video RAM with marker palettes)
    t = z["t"]; regs = z["rff4b80"].astype(np.int64); vram = z["r908000"]
    sel = [i for i in range(len(t)) if t0 <= t[i] <= t1
           and regs[i, :6].any()]   # (2026-12-10, Avalon: samples before the stage was up - every scroll register 0 - left another screen's tiles)
    out = {}
    all_sel = sel
    for li, layer in enumerate(("s1", "s2", "s3")):
        sel = all_sel
        extra = []   # steady: samples off the usual height (super jumps): they only fill rows the steady ones never saw
        if steady:
            page = LAYERS[layer][2]
            keys = [vram[i][(0xC000 + page * 0x400) // 2:(0xC000 + page * 0x400 + 0x400) // 2].tobytes() for i in sel]
            vals, counts = np.unique(np.array(keys, dtype=object), return_counts=True)
            top = vals[counts.argmax()]
            keep = [i for i, k in zip(sel, keys) if k == top]
            if len(keep) >= 0.3 * len(sel): sel = keep
            yv = np.array([s16(regs[i, li * 2 + 1]) for i in sel])   # and only at the layer's usual height (jumps
            ymode = np.bincount(yv - yv.min()).argmax() + yv.min()     # dip the camera into rows seen once)
            keep = [i for i, v in zip(sel, yv) if v == ymode]
            if len(keep) >= 0.3 * len(sel): extra = [i for i in sel if i not in set(keep)]; sel = keep
        xs = [s16(regs[i, li * 2]) for i in sel]; ys = [s16(regs[i, li * 2 + 1]) for i in sel]
        exs = [s16(regs[i, li * 2]) for i in extra]; eys = [s16(regs[i, li * 2 + 1]) for i in extra]
        ox, oy = min(xs + exs) + 64, min(ys + eys) + 16
        W, H = max(xs + exs) - min(xs + exs) + 384, max(ys + eys) - min(ys + eys) + 224
        world = np.zeros((H, W, 4), np.uint8)
        last = None
        stack = []   # steady: every distinct window, for a per-pixel vote
        for i, x, y in zip(sel, xs, ys):
            key = (x, y, vram[i][(LAYERS[layer][0] - 0x8000) // 2:(LAYERS[layer][0] - 0x8000) // 2 + 0x1000].tobytes())
            if key == last: continue
            last = key
            ram = bytearray(0x8000) + vram[i].tobytes()          # pad so 0x900000-based offsets work (0x908000 = +0x8000)
            win = render_window(G, bytes(ram), layer, (x + 64) & 0xFFFF, (y + 16) & 0xFFFF, 384, 224)   # palettes = 0x914000 inside the same block
            X, Y = x + 64 - ox, y + 16 - oy
            if steady: stack.append((X, Y, win))
            else: world[Y:Y + 224, X:X + 384] = win
        if steady and stack:
            # per pixel the colour most windows agree on (screen-fixed overlays and short flashes lose the vote);
            # transparent counts as a colour too
            P = np.full((len(stack), H, W), 0xFFFFFFFF, np.uint64)
            for n, (X, Y, win) in enumerate(stack):
                v = win.astype(np.uint64)
                packed = np.where(v[..., 3] > 0, (v[..., 0] << 16) | (v[..., 1] << 8) | v[..., 2], 0x1000000)
                P[n, Y:Y + 224, X:X + 384] = packed
            S = np.sort(P, 0)
            n = S.shape[0]
            best = S[0].copy(); bestc = np.zeros((H, W), np.int32); run = np.ones((H, W), np.int32)
            bestc[:] = np.where(S[0] != 0xFFFFFFFF, 1, 0)
            for k in range(1, n):
                same = S[k] == S[k - 1]
                run = np.where(same, run + 1, 1)
                better = (run > bestc) & (S[k] != 0xFFFFFFFF)
                best = np.where(better, S[k], best); bestc = np.where(better, run, bestc)
            opaque = (bestc > 0) & (best != 0x1000000)
            world[..., 0] = (best >> 16) & 255; world[..., 1] = (best >> 8) & 255; world[..., 2] = best & 255
            world[..., 3] = np.where(opaque, 255, 0)
        if steady and extra:
            # rows only the jumps showed (2026-12-09, super jumps in cotacapture.ps1 for the stages' tops): pasted where
            # no steady window reached, later samples over earlier ones (a row just scrolled in may still be stale)
            cover = np.zeros((H, W), bool)
            for X, Y, _ in stack: cover[Y:Y + 224, X:X + 384] = True
            last = None
            for i, x, y in zip(extra, exs, eys):
                key = (x, y, vram[i][(LAYERS[layer][0] - 0x8000) // 2:(LAYERS[layer][0] - 0x8000) // 2 + 0x1000].tobytes())
                if key == last: continue
                last = key
                ram = bytearray(0x8000) + vram[i].tobytes()
                win = render_window(G, bytes(ram), layer, (x + 64) & 0xFFFF, (y + 16) & 0xFFFF, 384, 224)
                X, Y = x + 64 - ox, y + 16 - oy
                sub = world[Y:Y + 224, X:X + 384]; m = (~cover[Y:Y + 224, X:X + 384]) & (win[..., 3] > 0)
                sub[m] = win[m]
        out[layer] = (world, (ox, oy))
    return out

if __name__ == "__main__":
    cmd = sys.argv[1]
    if cmd == "render":
        rom, ramf, outp = sys.argv[2], sys.argv[3], sys.argv[4]
        gfx = cps2gfx.package(rom)[1]
        ram = open(ramf, "rb").read()
        for layer in LAYERS:
            cps2gfx.write_png(f"{outp}_{layer}.png", render(gfx, ram, layer))
        print(outp)
    elif cmd == "assemble":
        rom, rec, outp = sys.argv[2], sys.argv[3], sys.argv[4]
        t0 = float(sys.argv[5]) if len(sys.argv) > 5 else 0.0
        t1 = float(sys.argv[6]) if len(sys.argv) > 6 else 1e9
        res = assemble(cps2gfx.package(rom)[1], rec, t0, t1)
        for layer, (img, org) in res.items():
            cps2gfx.write_png(f"{outp}_{layer}.png", img)
            print(layer, img.shape[1], "x", img.shape[0], "origin", org)

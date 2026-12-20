# CPS2 fighting-game stages straight from the program ROM (no recording) - see NOTES.md "COTA stage data in the ROM".
# (Named for X-Men COTA, where it was worked out; Marvel Super Heroes uses the same scheme.)
#   Stage n (a byte in work RAM) -> per-layer table entries, 16 bytes each: {u32 map, u32 blocks, u32 chunks, u32 ?}
#     map = {u16 start x, u16 start y, u8 w, u8 h, u8 block[w*h] (row-major)} in 256 x 256 px blocks
#     blocks: scroll1 / scroll2 8 x 8 chunk words (128 bytes), scroll3 4 x 4 (32 bytes), row-major
#     chunks: scroll1 4 x 4 tiles (64 bytes), scroll2 / scroll3 2 x 2 tiles (16 bytes); entries {u16 code, u16 attr};
#             COTA column-major, MSH row-major (as each game's copiers write them into video RAM)
#   Palettes: u32 pointer per stage -> 32 x 16 colours (video RAM page 1-3), brightness nibble 0 in the ROM.
#   cotarom.py [--game mshh] render <stage|all> [outdir]  -> <outdir>\st<NN>_s1/s2/s3.png (whole layers)
import os, struct, sys
import numpy as np
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import cps2gfx, cps2dis, cps2stage

GAMES = {
    # COTA: in-game tables (stage = byte A5-$3771; init 0x6E95A, palettes 0x30A6, per-stage update 0x6EB34). The hidden
    # stage viewer (0x5C802, word A5-$5B66) has its own: layers 0xB69F2 / 0xB6AF2 / 0xB6BF2, palettes 0xB6FB2 / 0xBA4B2 / 0xBD8D2
    "xmcotau": dict(layers={"s1": 0xB61F6, "s2": 0xB63FC, "s3": 0xB669E}, pals={"s1": 0x12DEAC, "s2": 0x132FF0, "s3": 0x137F34},
                    stages=12, colmajor=True, video=0x6EE8C),
    # MSH: stage = byte A5-$376D; layer init 0x821E6 (loader 0x8230E: $28 map, $2C blocks, $34 chunks), palettes 0x7A50
    "mshh": dict(layers={"s1": 0x26A190, "s2": 0x26A398, "s3": 0x26A578}, pals={"s1": 0x16F070, "s2": 0x16F0C0, "s3": 0x16F110},
                 stages=12, colmajor=False, video=0x8290C),
    # (2026-12-12) X-Men vs. Street Fighter (US): stage byte A5-$2EED, init 0x6FF8A (layer tables via 0x70134), palettes
    # loader 0x9DAA, video setup 0x700D8 (its fighter priority is a BYTE in the player objects +$46: fbyte)
    "xmvsfu": dict(layers={"s1": 0x1F4630, "s2": 0x1F4868, "s3": 0x1F4A90}, pals={"s1": 0x1018BE, "s2": 0x10190E, "s3": 0x10195E},
                   stages=16, colmajor=False, video=0x708B8, fbyte=True),
    # (2026-12-12) Marvel Super Heroes vs. Street Fighter (US): stage byte A5-$36ED, init 0xA1952, video table 0xA2402 (as XvSF)
    "mshvsfu": dict(layers={"s1": 0x239000, "s2": 0x23924C, "s3": 0x2394FC}, pals={"s1": 0x1D58C4, "s2": 0x1D5914, "s3": 0x1D5964},
                    stages=16, colmajor=False, video=0xA2402, fbyte=True, codebase={"s2": 0x5000, "s3": 0x700}),   # (the tile streamer adds these: 0x37DE)
    # (2026-12-12) Marvel vs. Capcom (US): stage byte A5-$3EED, init 0xCAE0C, video table 0xCBAC0 (MSHvSF layout)
    "mvscu": dict(layers={"s1": 0x2891AE, "s2": 0x289368, "s3": 0x28952A}, pals={"s1": 0x1B028A, "s2": 0x1B02DA, "s3": 0x1B032A},
                  stages=16, colmajor=False, video=0xCBAC0, fbyte=True, codebase={"s2": 0x6800, "s3": 0x900}),   # (measured: runner video RAM vs ROM maps)
}
ROM = "xmcotau"
def set_game(g):
    global ROM, LAYER_TAB, PAL_TAB
    ROM = g; LAYER_TAB = GAMES[g]["layers"]; PAL_TAB = GAMES[g]["pals"]
set_game(ROM)
# tile px, chunk tiles (n x n), block chunks (n x n)
GEOM = {"s1": (8, 4, 8), "s2": (16, 2, 8), "s3": (32, 2, 4)}

def u8(a): return cps2dis.program(ROM)[a]
def u16(a): return cps2dis.data_u16(ROM, a)
def u32(a): return cps2dis.data_u32(ROM, a)

def layer_info(stage, layer):
    e = LAYER_TAB[layer] + stage * 16
    m, blocks, chunks = u32(e), u32(e + 4), u32(e + 8)
    if m == 0: return None
    return dict(map=m, blocks=blocks, chunks=chunks, x0=u16(m), y0=u16(m + 2), w=u8(m + 4), h=u8(m + 5))

def layer_grid(stage, layer):
    """Whole-layer tile grid -> (codes, attrs) arrays (rows, cols), or None."""
    L = layer_info(stage, layer)
    if L is None: return None
    tpx, ct, bc = GEOM[layer]
    bt = ct * bc                       # tiles per block side
    H, W = L["h"] * bt, L["w"] * bt
    P = np.frombuffer(cps2dis.program(ROM), ">u2")
    codes = np.zeros((H, W), np.int64); attrs = np.zeros((H, W), np.int64)
    csize = ct * ct * 4; bsize = bc * bc * 2
    colmajor = GAMES[ROM]["colmajor"]
    for by in range(L["h"]):
        for bx in range(L["w"]):
            b = u8(L["map"] + 6 + by * L["w"] + bx)
            for cy in range(bc):
                for cx in range(bc):
                    ch = u16(L["blocks"] + b * bsize + (cy * bc + cx) * 2)
                    ca = L["chunks"] + ch * csize
                    for tx in range(ct):
                        for ty in range(ct):
                            a = ca + ((tx * ct + ty) if colmajor else (ty * ct + tx)) * 4
                            r, c = by * bt + cy * ct + ty, bx * bt + cx * ct + tx
                            codes[r, c] = P[a // 2]; attrs[r, c] = P[a // 2 + 1]
    return codes, attrs

def layer_order(stage):
    """Per-stage video setup (8 bytes: u16 CPS-B layer control, u16 CPS2 layer priority, ...; COTA 0x6EE8C read at 0x6EA82,
    MSH 0x8290C at 0x822D0) -> (tile layers bottom to top e.g. ["s3", "s1", "s2"], layer control, priority word).
    Layer control bits 6-13 = four 2-bit fields bottom..top (0 sprites, 1-3 scroll1-3); the priority word's nibble n =
    layer n's level against the sprites' own priority (sprite x word bits 13-15)."""
    v = GAMES[ROM]["video"] + stage * 8
    lc, pri = u16(v), u16(v + 2)
    order = [("spr", "s1", "s2", "s3")[(lc >> s) & 3] for s in (6, 8, 10, 12)]
    return [o for o in order if o != "spr"], lc, pri

def sprite_levels(stage):
    """(2026-12-12) CPS2 sprite / layer priority from the same 8-byte entry: word 1 (-> 0x400004) nibble n = scroll n's
    level (1 / 3 / 5 bottom..top), word 2 (-> both player objects +$46, OR'd into their sprites' x word) bits 13-15 = the
    fighters' priority. A sprite is drawn over a layer when its priority > the layer's level (checked against MSH
    recordings: fighters 6, Carnival 4 -> its s3 (5) covers them). -> ({"s1": lvl, ...}, fighters' priority)"""
    v = GAMES[ROM]["video"] + stage * 8
    pri, fw = u16(v + 2), u16(v + 4)
    if GAMES[ROM].get("fbyte"): fw = ((fw & 0xFF) // 2) << 13   # (XvSF: a byte = 2 x the priority, looked up in a word table at 0x1DE46: 0C -> C000)
    return {l: (pri >> (4 * n)) & 15 for n, l in ((1, "s1"), (2, "s2"), (3, "s3"))}, fw >> 13

def palette_words(stage, layer):
    p = u32(PAL_TAB[layer] + stage * 4)
    if p == 0: return None
    # stored with brightness 0; the game sets 0xF (full) when the stage fades in (checked against recordings)
    return np.frombuffer(cps2dis.program(ROM)[p:p + 0x400], ">u2") | 0xF000

def palette(stage, layer, words=None):
    w = palette_words(stage, layer) if words is None else words
    if w is None: return None
    le = w.astype("<u2").tobytes()   # cps2stage.palette reads little-endian words from a RAM image
    page = cps2stage.LAYERS[layer][2]
    return cps2stage.palette(b"\0" * (page * 0x400) + le, page, 0)

_G = {}
def gfx():
    if ROM not in _G: _G[ROM] = np.frombuffer(cps2gfx.package(ROM)[1], np.uint8)
    return _G[ROM]

def render_grid(codes, attrs, layer, pal):
    size, bank = cps2stage.LAYERS[layer][1], cps2stage.LAYERS[layer][3]
    C = np.broadcast_to(np.arange(codes.shape[1]), codes.shape)
    t = cps2stage.tiles(gfx(), codes + GAMES[ROM].get("codebase", {}).get(layer, 0), C, size, bank)
    fx = (attrs & 0x20) != 0; fy = (attrs & 0x40) != 0
    t = np.where(fx[..., None, None], t[..., :, ::-1], t)
    t = np.where(fy[..., None, None], t[..., ::-1, :], t)
    px = pal[(attrs & 0x1F)[..., None, None], t]
    px[t == 15, 3] = 0
    nr, nc = codes.shape
    return px.transpose(0, 2, 1, 3, 4).reshape(nr * size, nc * size, 4)

def render(stage, layer, G=None, pal=None):
    g = layer_grid(stage, layer)
    pal = palette(stage, layer) if pal is None else pal
    if g is None or pal is None: return None
    return render_grid(g[0], g[1], layer, pal)

if __name__ == "__main__":
    args = sys.argv[1:]
    if args[0] == "--game": set_game(args[1]); args = args[2:]
    if args[0] == "render":
        out = args[2] if len(args) > 2 else os.path.join(cps2gfx.ROOT, "dumps", "cps2rom_" + ROM)
        os.makedirs(out, exist_ok=True)
        stages = range(GAMES[ROM]["stages"]) if args[1] == "all" else [int(args[1])]
        for s in stages:
            for layer in ("s1", "s2", "s3"):
                L = layer_info(s, layer)
                if L is None: continue
                img = render(s, layer)
                if img is None: continue
                cps2gfx.write_png(os.path.join(out, "st%02d_%s.png" % (s, layer)), img)
                print("stage %2d %s  %dx%d blocks  start (%d, %d)  -> %dx%d px" % (s, layer, L["w"], L["h"], L["x0"], L["y0"], img.shape[1], img.shape[0]))

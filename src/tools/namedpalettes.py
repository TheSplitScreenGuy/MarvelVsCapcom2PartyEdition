# Named palettes (TheSplitScreenGuy 2026-12-16: "adding maybe 30 tasteful named palettes to each character").
#
# Makes about 30 recoloured skins per character from a library of named colour themes and writes them as
# palette JSON files into <out>\<CH>\<file>.json (the game reads <game>\party_palettes\named\<CH>\, after the
# player's own skins in party_palettes\<CH>\; see docs\named-palettes.md).
#
# How a theme is applied (only the base colour set "LP" is the starting point, base = 0):
#   - palette 0 (the body) is cut into ramps: runs of colours that go from light to dark with a steady hue (the way
#     the game's palettes are laid out). Near-black colours are outlines and stay. Ramps that look like skin
#     (warm hues 0..45, not mixed with reds) stay. The rest are grouped into families by hue (greys together)
#     and ranked by how many pixels use them in a sample of the character's frames.
#   - a theme gives a target colour for family 1, 2, 3 (main, second, accent). Each colour of a family moves to
#     the target's hue and saturation; its lightness is shifted so the family's average lands on the target's
#     while the ramp keeps its light-to-dark order (the shading stays).
#   - small families (< 4% of the costume pixels) beyond the first two keep their colours unless a theme asks.
#   - palettes 1..7: only colours the effect-colour map (src\party\fxdefaults.h) marks as body AND that are equal to
#     a palette-0 colour are changed, the same way; effects (fireballs, beams, flashes) keep the game's colours.
#   - per-character tweaks: OVERRIDES (skin ramps, ramps to keep) and SIGNATURE themes (their own names).
#
#   python namedpalettes.py sheet 00 0C 2A        contact sheets -> dumps\named_palettes\sheet_XX.png
#   python namedpalettes.py families              one sheet with every character's ramps / families (checking)
#   python namedpalettes.py write [<out dir>]     all characters' JSON files (default: dumps\named_palettes\files)
import colorsys, hashlib, json, os, re, sys
from collections import Counter

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mvc2spr

ROOT = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
DUMP = os.path.join(ROOT, "dumps", "named_palettes")
PER_CHAR = 30
CREATED_BASE = 4102444800000   # 2100-01-01: named palettes sort after anything a player saved ("created" ms)

# Characters whose named palettes are "steady" (no palette shimmer / white flashes, skins.h; TheSplitScreenGuy 2026-12-16).
STEADY = {0x09, 0x2F}   # Iceman, Silver Samurai

# Characters that get named palettes: all of them (the Abyss forms 0x18..0x1A since 2026-12-19, TheSplitScreenGuy asked).
CHARS = list(range(0x3B))

# ---------------------------------------------------------------- theme library
# (name, main, second, accent). Colours are the target AVERAGE of a family (its mid tone), not its highlight.
THEMES = [
    ("Midnight Navy",   "#24305e", "#b4b8c4", "#c9a23a"),
    ("Ember Forge",     "#8c2c14", "#34302e", "#e8a030"),
    ("Jade Temple",     "#2e7a5c", "#d8c89c", "#a8322a"),
    ("Arctic Frost",    "#c4dcea", "#4e82ac", "#2a3a5a"),
    ("Desert Dune",     "#bc9864", "#6a4a2c", "#2e6a6a"),
    ("Royal Velvet",    "#5a2c7a", "#d2ae42", "#e0d8c8"),
    ("Obsidian",        "#2c2c34", "#7a1c1c", "#a0a0aa"),
    ("Cherry Blossom",  "#e8a4b8", "#6a3a4c", "#f4ece4"),
    ("Copper Patina",   "#4a9484", "#b0683a", "#2c3a3a"),
    ("Storm Cloud",     "#68707e", "#d0d4dc", "#e2be40"),
    ("Wildfire",        "#d8561c", "#ecc030", "#2c1c1a"),
    ("Deep Sea",        "#1c4a6c", "#3a9c9c", "#dce4dc"),
    ("Forest Ranger",   "#3c5a2c", "#8a6a3c", "#d4c48c"),
    ("Bone and Ash",    "#d0c8b4", "#4c4c4c", "#8a2222"),
    ("Sunset Strip",    "#e0744a", "#6a2c5c", "#f0cc6c"),
    ("Neon Night",      "#2c1e4c", "#2cc8b0", "#e04496"),
    ("Rust Belt",       "#8a4c2c", "#4c4c54", "#c0a070"),
    ("Lavender Haze",   "#a48ec4", "#ece4ec", "#4c3c6c"),
    ("Golden Hour",     "#d4a040", "#7a3c1c", "#f8ecc0"),
    ("Glacier",         "#9cc8dc", "#eaf2f8", "#2c5070"),
    ("Crimson Guard",   "#9a1c2c", "#e2dccc", "#2c2c34"),
    ("Olive Drab",      "#5c6234", "#3a3a2a", "#b0a070"),
    ("Moonstone",       "#bcc0cc", "#4c5a80", "#dce4f8"),
    ("Volcanic",        "#2c2424", "#dc4414", "#eca024"),
    ("Seafoam",         "#7cc4ac", "#ecece0", "#2c6a7a"),
    ("Plum Wine",       "#6a2242", "#bc8a9a", "#2c1c2c"),
    ("Steel Blue",      "#4c6a8a", "#bcc4cc", "#1c2c3c"),
    ("Autumn Leaf",     "#ac522c", "#d4a040", "#4c3222"),
    ("Ghost",           "#e2e2e8", "#9ca4b4", "#6080a0"),
    ("Shadow Ops",      "#34383e", "#5c6a52", "#bcbcac"),
    ("Pharaoh Gold",    "#cca432", "#1e3c8a", "#ece4cc"),
    ("Ivory Silk",      "#e8e0cc", "#bc9c7c", "#6a4c3c"),
    ("Coral Reef",      "#e07062", "#2e9ca4", "#ecdcbc"),
    ("Tundra",          "#8a9a9a", "#dcdcd4", "#4c5a5a"),
    ("Mint Chip",       "#9cd4b4", "#4c3222", "#f0f0ec"),
    ("Thunderhead",     "#3c3c5c", "#dccc4c", "#8a8aa0"),
    ("Burgundy",        "#6a1c26", "#c0a062", "#2c1c1c"),
    ("Peacock",         "#1c6a7a", "#3c2c7a", "#cca042"),
    ("Sandstone",       "#cca47c", "#8a5c3c", "#4c6a8a"),
    ("Cobalt",          "#2452a0", "#dcdce4", "#dca024"),
    ("Emerald",         "#2a8a4c", "#dccc8c", "#1c2c2c"),
    ("Rosewood",        "#8a4c4c", "#d4ac9c", "#3c2c2c"),
    ("Rose Quartz",     "#c8909c", "#e8dcd8", "#6a4a5a"),
    ("Silver Age",      "#a0a4b0", "#3c52a0", "#cc4040"),
    ("Film Noir",       "#3a3a3e", "#d8d8d8", "#7c7c80"),
    ("Gunmetal",        "#545a62", "#2c2e34", "#c8a050"),
    ("Aurora",          "#3cac8c", "#6442a0", "#e0f0f0"),
    ("Terracotta",      "#bc6842", "#e4d4b4", "#4c6a4c"),
    ("Hunter Green",    "#2c4c32", "#c0a070", "#6a2222"),
    ("Champagne",       "#dccca4", "#8a7252", "#f4ece0"),
    ("Twilight",        "#4c3c7a", "#dc8a6a", "#2c2242"),
    ("Wasteland",       "#8a7a5a", "#5c3c2c", "#a0a090"),
    ("Infrared",        "#bc1c1c", "#24242a", "#ececec"),
    ("Ultraviolet",     "#5224a0", "#bca0ec", "#1c1432"),
    ("Dusk Rose",       "#a86a78", "#3c2c3c", "#e8d0c0"),
    ("Charcoal",        "#4c4c50", "#dc7a2c", "#8a8a90"),
    ("Blueprint",       "#2c5ca0", "#e4ecf4", "#7ca4cc"),
    ("Sakura Night",    "#2c2444", "#e8a8c0", "#bcb4cc"),
    ("Honeycomb",       "#dcac2c", "#3c2c1c", "#f4e4a4"),
    ("Slate",           "#5a6470", "#a8b0b8", "#c87850"),
]

# Signature themes per character: their own names (shown first in the character's list).
SIGNATURE = {
    0x00: [("Wanderer",       "#7a6a52", "#3c4a6a"),   # travel-worn gi, dark headband
           ("Dojo Midnight",  "#2a2e48", "#c8c0a8"),
           ("Satsui Shadow",  "#3a2a2e", "#5a1a2a")],
    0x0C: [("Night Patrol",   "#2a2a38", "#7a2430", "#b8bcc8"),
           ("Stealth Suit",   "#2c3440", "#58e0e0", "#dce4ec"),
           ("Web Weaver",     "#e4e4ea", "#24242c", "#a01c22")],
    0x2A: [("Weather Witch",  "#2a2a3a", "#c8a040"),
           ("Desert Wind",    "#c8a070", "#8a4a2a"),
           ("Lightning Rod",  "#e8e0b0", "#4a6ab0")],
}

# Per-character fixes: "skin": palette-0 ramps (first colour index) that are skin; "keep": ramps never touched;
# "notskin": ramps that look like skin but are costume.
OVERRIDES = {
    0x29: {"notskin": [7, 8, 9, 10, 11, 12]},   # Juggernaut: the orange armour (Capcom even makes it grey), not skin
    # The Abyss forms have one colour set (all 6 the same), so every colour looks "fixed": say what may change.
    0x18: {"change": [1, 2, 3, 4, 5, 6, 8, 9, 10, 12, 13, 14, 15], "notskin": [1]},   # armour, blue trim, green glow
    0x19: {"change": [2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14]},                  # the slime body (white shine kept)
    0x1A: {"change": [1, 2, 3, 4, 5, 6, 7, 8, 12, 13, 14, 15]},                       # red body, green drool (teeth kept)
}

# ---------------------------------------------------------------- colour helpers
def to_rgb(v): return (((v >> 8) & 15) / 15.0, ((v >> 4) & 15) / 15.0, (v & 15) / 15.0)
def from_rgb(a, r, g, b):
    q = lambda x: max(0, min(15, int(round(x * 15))))
    return (a & 0xF000) | q(r) << 8 | q(g) << 4 | q(b)
def hls(v):
    r, g, b = to_rgb(v); h, l, s = colorsys.rgb_to_hls(r, g, b); return h * 360, l, s
def chroma(v):
    r, g, b = to_rgb(v); return max(r, g, b) - min(r, g, b)
def hex_hls(hx):
    r, g, b = int(hx[1:3], 16) / 255, int(hx[3:5], 16) / 255, int(hx[5:7], 16) / 255
    h, l, s = colorsys.rgb_to_hls(r, g, b); return h * 360, l, s
def hue_dist(a, b): d = abs(a - b) % 360; return min(d, 360 - d)
def circ_mean(hs, ws):
    import math
    x = sum(math.cos(math.radians(h)) * w for h, w in zip(hs, ws)); y = sum(math.sin(math.radians(h)) * w for h, w in zip(hs, ws))
    return (math.degrees(math.atan2(y, x)) + 360) % 360

# ---------------------------------------------------------------- effect-colour masks
def fx_masks():
    out = {}
    text = open(os.path.join(ROOT, "src", "party", "fxdefaults.h"), encoding="utf-8").read()
    for m in re.finditer(r"\{0x([0-9A-F]{2}), \{([^}]*)\}\}", text):
        out[int(m.group(1), 16)] = [int(x, 16) for x in m.group(2).split(",")]
    user = os.path.join(mvc2spr.GAME, "party_fxcolors.json")
    if os.path.exists(user):
        try:
            for k, v in json.load(open(user)).get("user", {}).items(): out[int(k, 16)] = v
        except Exception: pass
    return out
FX = fx_masks()

# ---------------------------------------------------------------- analysis
_usage = {}
def usage(c):
    """Pixel counts of palette-0 colours over a sample of the character's frames."""
    if c.id in _usage: return _usage[c.id]
    use = Counter(); an = c.anims(); frames = []
    for g, a, steps in an:
        if g in (0, 1, 3, 7, 8, 9, 10, 11, 12, 20, 21): frames.append(steps[0][0])
    for f in frames[::max(1, len(frames) // 24)][:24]:
        buf = c.draw_frame(f, 320, 320, 160, 240)
        use.update(v & 15 for v in buf if v and (v >> 4) == 0)
    _usage[c.id] = use
    return use

def ramps(pal):
    """Cut palette 0 into ramps: list of lists of colour indices (1..15). Outlines (near black) are their own."""
    out = []; cur = []
    prev = None
    for i in range(1, 16):
        v = pal[i]; h, l, s = hls(v); cr = chroma(v)
        if l < 0.1:
            if cur: out.append(cur)
            out.append([i]); cur = []; prev = None; continue
        new = not cur
        if prev is not None:
            ph, pl, pcr = prev
            if l > pl + 0.035: new = True                                    # lightness goes back up
            elif (cr >= 0.2) != (pcr >= 0.2) and not (l > 0.9 or pl > 0.9): new = True   # grey vs colour
            elif cr >= 0.2 and pcr >= 0.2 and hue_dist(h, ph) > 15: new = True
        if new and cur: out.append(cur); cur = []
        cur.append(i); prev = (h, l, cr)
    if cur: out.append(cur)
    return out

def is_skin(pal, r):
    if len(r) < 2: return False
    hs = [hls(pal[i]) for i in r]
    if any(l < 0.1 for h, l, s in hs): return False
    ok = all((5 <= h <= 46 or chroma(pal[i]) < 0.12) for (h, l, s), i in zip(hs, r))
    sat = [i for i in r if chroma(pal[i]) >= 0.15]
    return ok and len(sat) >= 2 and all(6 <= hls(pal[i])[0] <= 40 for i in sat[:-1] or sat)

def fixed_colours(c):
    """Palette-0 colour indices that are the same in all 6 built-in colour sets: Capcom never recolours them
    (skin, eyes, outlines, metal), so the named palettes keep them too."""
    sets = [c.set_palettes(s)[0] for s in range(6)]
    out = set()
    for i in range(1, 16):
        vals = [to_rgb(p[i]) for p in sets]
        if max(max(abs(a - b) for a, b in zip(v, vals[0])) for v in vals) <= 1.5 / 15: out.add(i)
    return out

def analyse(c):
    pal = c.palette(0); use = usage(c); ov = OVERRIDES.get(c.id, {})
    fixed = (fixed_colours(c) | set(ov.get("keep", []))) - set(ov.get("change", []))
    info = []
    for r in ramps(pal):
        # split each ramp into runs of fixed / changing colours
        run = []
        for i in r:
            if run and ((run[-1] in fixed) != (i in fixed)): info.append([run, "keep" if run[-1] in fixed else "fam"]); run = []
            run.append(i)
        if run: info.append([run, "keep" if run[-1] in fixed else "fam"])
    # skin, colour by colour (a warm, not too saturated colour next to another one), then split runs again
    sk = [False] * 16
    for i in range(1, 16):
        h, l, s = hls(pal[i]); cr = chroma(pal[i])
        sk[i] = 6 <= h <= 42 and 0.12 <= cr <= 0.75 and 0.15 <= l <= 0.93
    skin = {i for i in range(1, 16) if sk[i] and ((i > 1 and sk[i - 1]) or (i < 15 and sk[i + 1]))}
    for r in ramps(pal):
        # warm shades at the dark end of a costume ramp (a yellow's shadows) are not skin
        first = next((k for k, i in enumerate(r) if i in skin), None)
        if first and any(chroma(pal[i]) >= 0.2 and hls(pal[i])[1] < 0.85 and i not in skin for i in r[:first]):
            skin -= set(r)
    for i in range(1, 15):   # a pale highlight right before a skin run belongs to it
        h, l, s = hls(pal[i])
        if i + 1 in skin and i not in skin and l >= 0.85 and chroma(pal[i]) <= 0.3: skin.add(i)
    for i in range(2, 16):   # a darker warm shade right after a skin run (Akuma's darkest skin) belongs to it
        if i - 1 in skin and i not in skin and hls(pal[i])[1] < hls(pal[i - 1])[1] and chroma(pal[i]) < 0.6 \
           and hue_dist(hls(pal[i])[0], hls(pal[i - 1])[0]) <= 15: skin.add(i)
    vals = {pal[i] for i in skin}
    skin |= {i for i in range(1, 16) if pal[i] in vals}   # copies of skin colours elsewhere in the palette
    skin = (skin | set(ov.get("skin", []))) - set(ov.get("notskin", []))
    out = []
    for r, kind in info:
        if kind != "fam": out.append([r, kind]); continue
        run = []
        for i in r:
            if run and ((run[-1] in skin) != (i in skin)): out.append([run, "skin" if run[-1] in skin else "fam"]); run = []
            run.append(i)
        if run: out.append([run, "skin" if run[-1] in skin else "fam"])
    info = out
    for e in info:
        if e[1] == "keep" and len(e[0]) == 1 and hls(pal[e[0][0]])[1] < 0.1: e[1] = "line"
    # families: group "fam" ramps by hue (greys together)
    fams = []
    for r, kind in info:
        if kind != "fam": continue
        w = [use[i] + 1 for i in r]
        cr = sum(chroma(pal[i]) * wi for i, wi in zip(r, w)) / sum(w)
        grey = cr < 0.16
        h = circ_mean([hls(pal[i])[0] for i in r], w)
        for f in fams:
            if f["grey"] == grey and (grey or hue_dist(f["h"], h) <= 30):
                f["idx"] += r; f["n"] += sum(use[i] for i in r); break
        else:
            fams.append({"idx": list(r), "grey": grey, "h": h, "n": sum(use[i] for i in r)})
    fams.sort(key=lambda f: -f["n"])
    total = sum(f["n"] for f in fams) or 1
    for f in fams:
        f["share"] = f["n"] / total
        w = [use[i] + 1 for i in f["idx"]]
        f["L"] = sum(hls(pal[i])[1] * wi for i, wi in zip(f["idx"], w)) / sum(w)
        f["S"] = sum(hls(pal[i])[2] * wi for i, wi in zip(f["idx"], w)) / sum(w)
        f["lmin"] = min(hls(pal[i])[1] for i in f["idx"]); f["lmax"] = max(hls(pal[i])[1] for i in f["idx"])
    return pal, info, fams

# ---------------------------------------------------------------- applying a theme
def map_colour(v, f, target):
    th, tl, ts = target
    h, l, s = hls(v)
    if f["grey"]: nh = th; ns = ts * (0.75 + 0.25 * min(1.0, s / 0.15))
    else:
        nh = th + max(-14, min(14, (((h - f["h"] + 180) % 360) - 180) * 0.5))
        ns = min(1.0, ts * (s / f["S"] if f["S"] > 0.05 else 1.0))
    L0 = f["L"]
    if l <= L0: k = min(1.0, (tl - 0.08) / max(1e-3, L0 - f["lmin"])); nl = tl - (L0 - l) * max(0.0, k)
    else: k = min(1.0, (0.96 - tl) / max(1e-3, f["lmax"] - L0)); nl = tl + (l - L0) * max(0.0, k)
    nl = max(0.04, min(0.98, nl))
    r, g, b = colorsys.hls_to_rgb((nh % 360) / 360, nl, max(0.0, min(1.0, ns)))
    return from_rgb(v, r, g, b)

def apply(c, analysis, targets):
    pal0, info, fams = analysis
    pals = c.set_palettes(0)
    new0 = list(pals[0])
    for k, f in enumerate(fams):
        if k >= len(targets) or targets[k] is None: continue
        if k >= 2 and f["share"] < 0.04: continue
        t = hex_hls(targets[k])
        for i in f["idx"]: new0[i] = map_colour(pal0[i], f, t)
    remap = {pal0[i]: new0[i] for i in range(1, 16) if pal0[i] != new0[i]}
    out = [new0]
    masks = FX.get(c.id, [0] + [0xFFFE] * 7)
    for p in range(1, 8):
        row = list(pals[p])
        for i in range(1, 16):
            if (masks[p] >> i) & 1: continue
            if row[i] in remap: row[i] = remap[row[i]]
        out.append(row)
    return out

def too_close(a, b, idx, use, limit):
    """Two palettes look alike: usage-weighted colour distance over the recoloured colours of palette 0."""
    import math
    d = 0; n = 0
    for i in idx:
        ra, ga, ba = to_rgb(a[i]); rb, gb, bb = to_rgb(b[i]); w = use[i] + 1
        d += math.sqrt((ra - rb) ** 2 + (ga - gb) ** 2 + (ba - bb) ** 2) * w; n += w
    return n and d / n < limit

def themes_for(c, analysis):
    """[(name, 8 palettes)] for character c: its signature themes, then library themes in a per-character order,
    skipping ones that look like a built-in colour set or an earlier pick (looser when that leaves too few)."""
    builtins = [c.set_palettes(s)[0] for s in range(6)]
    idx = [i for f in analysis[2] for i in f["idx"]]; use = usage(c)
    cands = [(n, list(t)) for n, *t in SIGNATURE.get(c.id, [])]
    lib = sorted(THEMES, key=lambda t: hashlib.md5(("%02X" % c.id + t[0]).encode()).hexdigest())
    cands += [(n, list(t)) for n, *t in lib]
    made = [(n, apply(c, analysis, t)) for n, t in cands]
    for limit in (0.16, 0.12, 0.08, 0.05, 0.0):
        picked = []
        for name, pals in made:
            if len(picked) >= PER_CHAR: break
            if any(too_close(pals[0], b, idx, use, limit) for b in builtins) or \
               any(too_close(pals[0], p[1][0], idx, use, limit) for p in picked): continue
            picked.append((name, pals))
        if len(picked) >= PER_CHAR: break
    return picked
# ---------------------------------------------------------------- output
def file_name(n): return re.sub(r"[^A-Za-z0-9 _-]", "", n).strip()[:40]

def palette_json(c, k, name, pals):
    return {"kind": "palette", "name": name, "file": file_name(name), "char": c.id, "charName": mvc2spr.NAMES[c.id],
            "base": 0, "created": CREATED_BASE + k, "named": True, **({"steady": True} if c.id in STEADY else {}), "colors": pals}

def write_all(out_dir):
    n = 0
    for ch in CHARS:
        c = mvc2spr.Char(ch); a = analyse(c)
        d = os.path.join(out_dir, "%02X" % ch); os.makedirs(d, exist_ok=True)
        for k, (name, pals) in enumerate(themes_for(c, a)):
            with open(os.path.join(d, file_name(name) + ".json"), "w", encoding="utf-8", newline="\n") as f:
                json.dump(palette_json(c, k, name, pals), f, separators=(",", ":"))
            n += 1
        print("%02X %-18s %d" % (ch, mvc2spr.NAMES[ch], len(os.listdir(d))))
    print(n, "palettes ->", out_dir)

# ---------------------------------------------------------------- previews
def idle_frame(c):
    for g, a, steps in c.anims():
        if g == 0: return steps[0][0]
    return 0

def sprite(c, frame, pals, W=200, H=200):
    from PIL import Image
    buf = c.draw_frame(frame, W, H, W // 2, H - 14)
    return Image.frombytes("RGBA", (W, H), mvc2spr.render_rgba(c, buf, W, H, pals))

def crop_box(c, frame, W=200, H=200):
    buf = c.draw_frame(frame, W, H, W // 2, H - 14)
    xs = [i % W for i, v in enumerate(buf) if v]; ys = [i // W for i, v in enumerate(buf) if v]
    return (max(0, min(xs) - 6), max(0, min(ys) - 6), min(W, max(xs) + 7), min(H, max(ys) + 7)) if xs else (0, 0, W, H)

def sheet(ch, path):
    from PIL import Image, ImageDraw, ImageFont
    c = mvc2spr.Char(ch); a = analyse(c); frame = idle_frame(c)
    items = [("LP (game)", c.set_palettes(0))] + themes_for(c, a)
    box = crop_box(c, frame)
    sw, sh = box[2] - box[0], box[3] - box[1]
    scale = 2 if max(sw, sh) <= 150 else 1
    cw, chh = max(sw * scale, 150) + 10, sh * scale + 30
    cols = 8; rows = (len(items) + cols - 1) // cols
    try: font = ImageFont.truetype("segoeui.ttf", 13); big = ImageFont.truetype("segoeuib.ttf", 20)
    except Exception: font = big = ImageFont.load_default()
    img = Image.new("RGB", (cols * cw + 10, rows * chh + 46), (34, 36, 44))
    d = ImageDraw.Draw(img)
    d.text((10, 10), "%s - %d named palettes (first cell = the game's own LP colours)" % (mvc2spr.NAMES[ch], len(items) - 1), font=big, fill=(240, 240, 240))
    for k, (name, pals) in enumerate(items):
        x = 10 + (k % cols) * cw; y = 46 + (k // cols) * chh
        # checker of two stage-ish backgrounds so readability on light and dark shows
        d.rectangle([x, y, x + cw - 6, y + chh - 24], fill=(92, 104, 122) if (k // cols + k) % 2 else (150, 132, 108))
        sp = sprite(c, frame, pals).crop(box)
        if scale > 1: sp = sp.resize((sw * scale, sh * scale), Image.NEAREST)
        img.paste(sp, (x + (cw - 6 - sp.width) // 2, y + 2), sp)
        d.text((x + 2, y + chh - 22), name, font=font, fill=(255, 220, 130) if k == 0 else (235, 235, 235))
    img.save(path)
    print(path)

def families_sheet(path):
    from PIL import Image, ImageDraw, ImageFont
    font = ImageFont.load_default()
    rowh = 26; img = Image.new("RGB", (900, rowh * len(CHARS) + 10), (30, 30, 36)); d = ImageDraw.Draw(img)
    for n, ch in enumerate(CHARS):
        c = mvc2spr.Char(ch); pal, info, fams = analyse(c); y = 5 + n * rowh
        d.text((5, y + 6), "%02X %s" % (ch, mvc2spr.NAMES[ch]), font=font, fill=(230, 230, 230))
        famof = {}
        for k, f in enumerate(fams):
            for i in f["idx"]: famof[i] = "F%d %d%%" % (k + 1, round(f["share"] * 100))
        for r, kind in info:
            for i in r:
                x = 150 + i * 46
                d.rectangle([x, y, x + 40, y + 12], fill=tuple(int(v * 255) for v in to_rgb(pal[i])))
                lab = famof.get(i, kind)
                d.text((x, y + 13), lab, font=font, fill=(200, 200, 200))
            x0 = 150 + r[0] * 46 - 3
            d.line([x0, y, x0, y + 24], fill=(255, 255, 0))
    img.save(path); print(path)

def overview(chars, path, per=9):
    """Quick check: one row per character, the game's LP colours then the first `per` named palettes."""
    from PIL import Image, ImageDraw, ImageFont
    font = ImageFont.load_default()
    cw, chh = 110, 130
    img = Image.new("RGB", (120 + cw * (per + 1), chh * len(chars)), (34, 36, 44)); d = ImageDraw.Draw(img)
    for n, ch in enumerate(chars):
        c = mvc2spr.Char(ch); a = analyse(c); fr = idle_frame(c); box = crop_box(c, fr)
        items = [("LP", c.set_palettes(0))] + themes_for(c, a)[:per]
        d.text((4, n * chh + 50), "%02X %s" % (ch, mvc2spr.NAMES[ch]), font=font, fill=(230, 230, 230))
        for k, (name, pals) in enumerate(items):
            sp = sprite(c, fr, pals).crop(box); sp.thumbnail((cw - 6, chh - 16))
            x = 120 + k * cw; y = n * chh
            d.rectangle([x, y + 2, x + cw - 4, y + chh - 14], fill=(92, 104, 122) if k % 2 else (150, 132, 108))
            img.paste(sp, (x + (cw - 4 - sp.width) // 2, y + chh - 14 - sp.height), sp)
            d.text((x + 2, y + chh - 12), name[:18], font=font, fill=(230, 230, 230))
    img.save(path); print(path)

if __name__ == "__main__":
    os.makedirs(DUMP, exist_ok=True)
    cmd = sys.argv[1] if len(sys.argv) > 1 else "sheet"
    if cmd == "sheet":
        for a in sys.argv[2:] or ["00"]: sheet(int(a, 16), os.path.join(DUMP, "sheet_%s.png" % a.upper()))
    elif cmd == "families": families_sheet(os.path.join(DUMP, "families.png"))
    elif cmd == "overview":
        for p in range(0, len(CHARS), 14): overview(CHARS[p:p + 14], os.path.join(DUMP, "overview_%d.png" % (p // 14 + 1)))
    elif cmd == "write": write_all(sys.argv[2] if len(sys.argv) > 2 else os.path.join(DUMP, "files"))

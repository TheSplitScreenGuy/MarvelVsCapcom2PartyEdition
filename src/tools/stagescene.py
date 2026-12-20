# MvC2 stage scene decoder (offline). Stage n: AFS 0x321 + 2n = scene, 0x322 + 2n = textures (mvc2rom.py).
#   python stagescene.py 0E [outdir]   -> summary; with outdir: textures as PNG + stage.obj/.mtl
# Format (worked out 2026-12-08 on Cave (Lava), stage 0E; loaded at emulated 0x0CEA0000):
#   header: u32 ptr -> section table, u32 section count, ... ; texture table right after the section table
#   texture table: 16-byte entries {u32 0, u16 w, u16 h, u32 format, u32 address}; address - first address =
#     offset in the texture file (textures back to back); a zero entry ends it. Texture i = game id 0xC10 + i.
#   section: {u32 used (1, or -1 = empty), u32 3, float bsphere[4]} then meshes up to the next section
#   mesh: {u32 pvr[4] (PowerVR polygon header: PCW, ISP/TSP, TSP, texture control), float bsphere[4],
#          u32 tex, u32 ?, float material[9], u32 size, strips...}
#   strip: {u32 flags, u32 count, count x vertex}; vertex (32 bytes): float x, y, z (world space),
#          u32 packed normal, u32 colour, u32 offset colour, float u, v
import os, struct, sys
if __name__ == "__main__":   # (stagemotion imports stagescene: one module, not a second copy with its own globals)
    sys.modules.setdefault("stagescene", sys.modules[__name__])
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

BASE = 0x0CEA0000
PCW = 0x8000001C


class Scene:
    def __init__(self, data):
        self.d = data
        u = self.u
        tab, n = u(0) - BASE, u(4)
        self.sections = [u(tab + 4 * i) - BASE for i in range(n)]
        self.textures = []
        # header word 2 = the texture table: {u16 w, u16 h, u32 format, u32 address, u32 0} entries (2026-12-10: reading
        # it as "right after the section table" only worked where a zero word happened to sit in between - Desert,
        # Glacier, River Raft came out shifted)
        o = u(8) - BASE
        while o + 16 <= len(data):
            wh, fmt, addr, z = struct.unpack_from("<IIII", data, o)
            if wh == 0:
                break
            self.textures.append({"w": wh & 0xFFFF, "h": wh >> 16, "fmt": fmt, "addr": addr, "zero": z})
            o += 16
        a0 = self.textures[0]["addr"] if self.textures else 0
        for t in self.textures:
            t["off"] = t["addr"] - a0
        self.parse()

    def u(self, o):
        return struct.unpack_from("<I", self.d, o)[0]

    def f(self, o):
        return struct.unpack_from("<f", self.d, o)[0]

    def is_ref(self, q, w0, w1):
        # 8-byte reference: w0 tag (seen 0x5FFFFFC0), w1 = negative byte offset to an earlier vertex (32-aligned
        # relative to this entry's end); a vertex's first word is a float x, never shaped like that
        if w1 >= 0 or w1 % 8 or (w0 >> 28) != 0x5:
            return False
        t = q + 8 + w1
        return t >= 0
    def parse(self):
        d = self.d
        ends = sorted(set(self.sections + [len(d)]))
        self.secs = []
        for si, s in enumerate(self.sections):
            end = min(e for e in ends if e > s)
            sec = {"index": si, "off": s, "used": self.u(s), "kind": self.u(s + 4),
                   "bsphere": struct.unpack_from("<4f", d, s + 8), "meshes": [], "end": end}
            self.secs.append(sec)
            if sec["used"] != 1:
                continue
            o = s + 24
            while o + 80 <= end:
                if self.u(o) == 0:          # {0, n}: end of the section's meshes
                    sec["tail"] = (self.u(o + 4),)
                    o += 8
                    break
                m = {"off": o, "pvr": struct.unpack_from("<4I", d, o), "bsphere": struct.unpack_from("<4f", d, o + 16),
                     "tex": self.u(o + 32), "tex2": struct.unpack_from("<i", d, o + 36)[0],
                     "material": struct.unpack_from("<9f", d, o + 40), "size": self.u(o + 76), "strips": []}
                p, stop = o + 80, o + 80 + m["size"]
                if stop > end:
                    m["bad"] = o
                    sec["meshes"].append(m)
                    break
                while p + 8 <= stop:
                    flags, cnt = self.u(p), self.u(p + 4)
                    if cnt == 0 or cnt > 4096:
                        m["bad"] = p
                        break
                    # flags bit 0x08: a triangle list, count = triangles (3 vertices each); else a strip of count
                    items = cnt * 3 if flags & 0x08 else cnt
                    q, vs, refs = p + 8, [], 0
                    for k in range(items):
                        if q + 8 > stop:
                            break
                        w0, w1 = self.u(q), struct.unpack_from("<i", d, q + 4)[0]
                        if self.is_ref(q, w0, w1):
                            vs.append(struct.unpack_from("<3fIIIff", d, q + 8 + w1) + (q + 8 + w1,))
                            q += 8
                            refs += 1
                        else:
                            if q + 32 > stop:
                                break
                            vs.append(struct.unpack_from("<3fIIIff", d, q) + (q,))
                            q += 32
                    if len(vs) != items:
                        m["bad"] = p
                        break
                    m["strips"].append({"flags": flags, "verts": vs, "refs": refs, "list": bool(flags & 0x08)})
                    p = q
                if p != stop and "bad" not in m:
                    m["bad"] = p
                m["end"] = stop
                sec["meshes"].append(m)
                o = stop
                if "bad" in m:
                    break
            sec["parsed_to"] = o


def write_png(path, w, h, rgba):
    import zlib
    raw = b"".join(b"\0" + bytes(rgba[y * w * 4:(y + 1) * w * 4]) for y in range(h))
    def chunk(t, b):
        return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + \
          chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    open(path, "wb").write(png)


def twiddle_index(x, y, ybit_low=True):
    i = 0
    for b in range(11):
        if ybit_low:
            i |= ((y >> b) & 1) << (2 * b) | ((x >> b) & 1) << (2 * b + 1)
        else:
            i |= ((x >> b) & 1) << (2 * b) | ((y >> b) & 1) << (2 * b + 1)
    return i


def decode_texture(tdata, t, twiddled=True, ybit_low=True):
    """-> RGBA bytes (top row first). Format low byte: 1 = RGB565, 2 = ARGB4444 (guess), 0 = ARGB1555 (guess)."""
    import numpy as np
    w, h = t["w"], t["h"]
    px = np.frombuffer(tdata, dtype="<u2", count=w * h, offset=t["off"]).astype(np.uint32)
    if twiddled:
        ys, xs = np.mgrid[0:h, 0:w]
        idx = np.zeros((h, w), dtype=np.int64)
        for b in range(11):
            yb, xb = (ys >> b) & 1, (xs >> b) & 1
            idx |= (yb << (2 * b) | xb << (2 * b + 1)) if ybit_low else (xb << (2 * b) | yb << (2 * b + 1))
        px = px[idx.ravel()]
    fmt = t["fmt"] & 0xFF
    if fmt == 1:
        r = (px >> 11 & 31) * 255 // 31; g = (px >> 5 & 63) * 255 // 63; b = (px & 31) * 255 // 31; a = np.full_like(px, 255)
    elif fmt == 2:
        a = (px >> 12 & 15) * 17; r = (px >> 8 & 15) * 17; g = (px >> 4 & 15) * 17; b = (px & 15) * 17
    else:
        a = np.where(px >> 15 & 1, 255, 0); r = (px >> 10 & 31) * 255 // 31; g = (px >> 5 & 31) * 255 // 31; b = (px & 31) * 255 // 31
    return np.stack([r, g, b, a], axis=-1).astype(np.uint8).tobytes()


def summary(sc):
    print("textures:")
    for i, t in enumerate(sc.textures):
        print("  C%02X  %4d x %-4d fmt %08X  off 0x%06X" % (0x10 + i, t["w"], t["h"], t["fmt"], t["off"]))
    tot_m = tot_s = tot_v = 0
    for s in sc.secs:
        if s["used"] != 1:
            print("section %2d @0x%05X empty (%08X)" % (s["index"], s["off"], s["used"]))
            continue
        nm = len(s["meshes"])
        ns = sum(len(m["strips"]) for m in s["meshes"])
        nv = sum(len(st["verts"]) for m in s["meshes"] for st in m["strips"])
        texs = sorted(set("C%02X" % (0x10 + m["tex"]) if m["tex"] < 0x40 else "%X" % m["tex"] for m in s["meshes"]))
        left = s["end"] - s["parsed_to"]
        bad = [m for m in s["meshes"] if "bad" in m]
        print("section %2d @0x%05X meshes %3d strips %4d verts %5d tex %s%s%s" % (
            s["index"], s["off"], nm, ns, nv, ",".join(texs),
            "  LEFT %d bytes" % left if left else "", "  BAD @0x%X" % bad[0]["bad"] if bad else ""))
        tot_m += nm; tot_s += ns; tot_v += nv
    print("total meshes %d strips %d verts %d" % (tot_m, tot_s, tot_v))


def export(sc, tdata, out, sid):
    os.makedirs(out, exist_ok=True)
    for i, t in enumerate(sc.textures):
        write_png(os.path.join(out, "C%02X.png" % (0x10 + i)), t["w"], t["h"], decode_texture(tdata, t))
    with open(os.path.join(out, "stage.mtl"), "w") as f:
        for i in range(len(sc.textures)):
            f.write("newmtl C%02X\nKd 1 1 1\nmap_Kd C%02X.png\n\n" % (0x10 + i, 0x10 + i))
    vi = 0
    with open(os.path.join(out, "stage.obj"), "w") as f:
        f.write("# MvC2 stage %02X scene (stagescene.py); world units = the game's; v flipped for OBJ\nmtllib stage.mtl\n" % sid)
        for s in sc.secs:
            for mi, m in enumerate(s["meshes"]):
                f.write("g sec%02d_mesh%02d\nusemtl C%02X\n" % (s["index"], mi, 0x10 + m["tex"]))
                for st in m["strips"]:
                    vs = st["verts"]
                    for v in vs:
                        f.write("v %.3f %.3f %.3f\nvt %.5f %.5f\n" % (v[0], v[1], v[2], v[6], 1.0 - v[7]))
                    if st["list"]:
                        tris = [(k, k + 1, k + 2) for k in range(0, len(vs) - 2, 3)]
                    else:
                        tris = [(k, k + 1, k + 2) if k % 2 == 0 else (k + 1, k, k + 2) for k in range(len(vs) - 2)]
                    for a, b, c in tris:
                        f.write("f %d/%d %d/%d %d/%d\n" % (vi + a + 1, vi + a + 1, vi + b + 1, vi + b + 1, vi + c + 1, vi + c + 1))
                    vi += len(vs)


BLEND = ["ZERO", "ONE", "OTHER", "INV_OTHER", "SRC_A", "INV_SRC_A", "DST_A", "INV_DST_A"]


def mesh_tris(m):
    """-> list of (v0, v1, v2) vertex tuples for a mesh (strips alternate winding, lists as-is)."""
    out = []
    for st in m["strips"]:
        vs = st["verts"]
        if st["list"]:
            out += [(vs[k], vs[k + 1], vs[k + 2]) for k in range(0, len(vs) - 2, 3)]
        else:
            out += [(vs[k], vs[k + 1], vs[k + 2]) if k % 2 == 0 else (vs[k + 1], vs[k], vs[k + 2]) for k in range(len(vs) - 2)]
    return out


def ground_tris(sc, g):
    """A flat grid of triangles at height g["y"] over x0..x1 / z0..z1 (cells of g["cell"] units), the texture repeated
    every g["tile"] units, coloured as the file's own vertices of that texture on the flat ground (2026-12-11, Desert:
    the original's ground strips leave holes at the sides that the Hero Clash camera shows)."""
    cols = [v[4] for s in sc.secs for m in s["meshes"] if 0xC10 + m["tex"] == g["tex"] for st in m["strips"] for v in st["verts"]
            if -200 < v[1] < 20]
    avg = [sum((c >> k) & 255 for c in cols) // max(1, len(cols)) for k in (16, 8, 0)]
    col = 0xFF000000 | avg[0] << 16 | avg[1] << 8 | avg[2]
    tile, cell = g.get("tile", 600.0), g.get("cell", 1500.0)
    out = []
    def V(x, z):
        _inst_id[0] += 1
        return (float(x), float(g["y"]), float(z), 0, col, 0, x / tile, z / tile, _inst_id[0])
    x = g["x0"]
    while x < g["x1"]:
        z = g["z0"]
        while z < g["z1"]:
            x2, z2 = min(x + cell, g["x1"]), min(z + cell, g["z1"])
            a, b, c, d = V(x, z), V(x2, z), V(x2, z2), V(x, z2)
            out += [(a, c, b), (a, d, c)]
            z += cell
        x += cell
    print("  wide ground: %d triangles, texture %X, colour #%06X" % (len(out), g["tex"], col & 0xFFFFFF))
    return out


def write_obj(path, tris, sid, tn, blend, flat_y=None):
    """One OBJ vertex per file vertex (offset v[8]), numbered in file order (= the game's vertex walk); -> vertex count."""
    offs = sorted({v[8] for tri in tris for v in tri})
    num = {o: k + 1 for k, o in enumerate(offs)}
    first = {}
    for tri in tris:
        for v in tri:
            first.setdefault(v[8], v)
    with open(path, "w") as f:
        f.write("# MvC2 stage %02X, texture %s, blend %s (stagescene.py)\n" % (sid, tn, blend))
        for o in offs:
            v = first[o]
            c = v[4]
            f.write("v %.3f %.3f %.3f %.4f %.4f %.4f\nvt %.5f %.5f\n" % (
                v[0], v[1] if flat_y is None else flat_y, v[2], (c >> 16 & 255) / 255, (c >> 8 & 255) / 255, (c & 255) / 255, v[6], 1.0 - v[7]))
        # OBJ faces counter-clockwise; the game draws both sides of these (ISP culling off)
        for tri in tris:
            a, b, c = (num[v[8]] for v in tri)
            f.write("f %d/%d %d/%d %d/%d\n" % (a, a, b, b, c, c))
    return len(offs)


_sub_id = [1 << 40]
SKIP = {}   # {section: [mesh indices]} left out of the static layers (set from a stage spec's "skip_meshes")


def subdivide(tris, n):
    """Each triangle as n x n smaller ones (positions / uv interpolated, colour of the first corner; new vertex ids)."""
    out = []
    for a, b, c in tris:
        grid = {}
        def P(i, j):
            if (i, j) not in grid:
                u, w = i / n, j / n
                q = lambda k: a[k] + (b[k] - a[k]) * u + (c[k] - a[k]) * w
                _sub_id[0] += 1
                grid[(i, j)] = (q(0), q(1), q(2), a[3], a[4], a[5], q(6), q(7), _sub_id[0])
            return grid[(i, j)]
        for i in range(n):
            for j in range(n - i):
                out.append((P(i, j), P(i + 1, j), P(i, j + 1)))
                if i + j < n - 1:
                    out.append((P(i + 1, j), P(i + 1, j + 1), P(i, j + 1)))
    return out


def mesh_blend(m):
    """The mesh's blend "SRC/DST"; an opaque one (ONE/ZERO) with the PVR's "ignore texture alpha" bit (TSP bit 19)
    gets "/IA": drawn with an opaque copy of its picture (2026-12-11, Desert: the floor's texture has alpha 0 in its
    top half and the mesas' outlines come from their geometry - our alpha cut showed holes and jagged edges)."""
    tsp = m["pvr"][2]
    b = BLEND[tsp >> 29] + "/" + BLEND[(tsp >> 26) & 7]
    return b + "/IA" if OPAQUE_IGNORED_ALPHA[0] and b == "ONE/ZERO" and tsp >> 19 & 1 else b


OPAQUE_IGNORED_ALPHA = [False]   # set per stage ("ignoreTexAlpha": True in its spec)
SUBDIV_TEX = {}   # {texture: n}: its placed triangles cut n x n (a stage spec's "subdivide")
UV_SCROLL = {}    # {texture: (u, v) repeats a second}: its layers' "uvScrollU" / "uvScrollV" (a stage spec's "uvScroll")


def section_groups(sc, s, local_ok=False):
    """{(tex, blend): tris} of one section (small local-space objects only with local_ok)."""
    out = {}
    for mi, m in enumerate(s["meshes"]):
        if mi in SKIP.get(s["index"], ()):
            continue
        if m["tex2"] != -3 and s["bsphere"][3] < 500 and not local_ok:
            continue   # small local-space objects (bats, splashes) are placed by the game's code
        key = (m["tex"], mesh_blend(m))
        tris = mesh_tris(m)
        if s["index"] == 0 and m["bsphere"][3] > 20000:
            # a sky dome ~50 000 units away (Clock Tower's C1B)
            tris = subdivide(tris, 8)   # (small triangles; pulling it in hid the cloud panels in front of it)
        if m["tex2"] != -3:   # float-normal vertices: no baked colour (the game lights them); white
            tris = [tuple(v[:4] + (0xFFFFFFFF,) + v[5:] for v in tri) for tri in tris]
        out.setdefault(key, []).extend(tris)
    return out


def path_keys(pts, frames_per_point=50, steps=5):
    """Keys along MvC2's stage-object path (FUN_14064d280 + FUN_140644770): a uniform quadratic B-spline over the
    points, index 1 .. n-2, 50 frames a point, then back to 1. Model keys: x / y at the fighters' plane (x / k), z,
    scale 1 / k so the model keeps its world size (k = (812 - z) / 812, PoseMat)."""
    keys = []
    n = len(pts)
    for idx in range(1, n - 1):
        for s in range(steps):
            t = s / steps
            w0, w1, w2 = 0.5 * (1 - t) ** 2, (1 - t) * t + 0.5, 0.5 * t * t
            p = [w0 * pts[idx - 1][q] + w1 * pts[idx][q] + w2 * pts[idx + 1][q] for q in range(3)]
            k = (812.0 - p[2]) / 812.0
            keys.append({"t": round(((idx - 1) * frames_per_point + t * frames_per_point) / 60.0, 4), "x": round(p[0] / k, 2),
                         "y": round(p[1] / k, 2), "z": round(p[2], 2), "scale": round(1.0 / k, 5), "ease": "linear"})
    return keys, (n - 2) * frames_per_point / 60.0


def hold_keys(spots, every_frames, count, seed=7):
    """Hold keys jumping between spots at random (the game: rand() & 7), every_frames apart; -> keys, loop."""
    import random
    rnd = random.Random(seed)
    keys = []
    for i in range(count):
        p = spots[rnd.randrange(len(spots))]
        k = (812.0 - p[2]) / 812.0
        keys.append({"t": round(i * every_frames / 60.0, 4), "x": round(p[0] / k, 2), "y": round(p[1] / k, 2), "z": p[2],
                     "scale": round(1.0 / k, 5), "ease": "hold"})
    return keys, count * every_frames / 60.0


def to_custom_stage(sc, tdata, out, sid, name, sections, objs=None, triggers=None, extra=None):
    """A custom stage (party_stages\\custom\\<id>): the static sections as one model layer per (texture, blend) -
    world-space geometry at depth 0 / scale 1 (the game's own world units), baked vertex colours, unlit, two-sided -
    and objs: [{"section", "poses": [sections], "y": flat height, "layer": {keys of the layer}}] for what the game's
    code moves (their own layers). triggers = the stage's triggers as stage.json has them."""
    import json
    objs = objs or []
    os.makedirs(out, exist_ok=True)
    extra = dict(extra or {})
    SKIP.clear(); SKIP.update(extra.pop("skip_meshes", {}))
    sky = extra.pop("sky", None)
    moved = {o["section"] for o in objs} | {p for o in objs for p in o.get("poses", [])}
    groups = {}
    placed = extra.pop("placed", False)
    grow, gaps = extra.pop("grow", []), extra.pop("gaps", [])
    tweaks = extra.pop("layer_tweaks", {})
    alpha_fade = extra.pop("alphaFade", {})   # {"C15": rows}: the picture's alpha fades in / out over its first and last rows
    no_haze = extra.pop("noHazeTex", ())   # textures drawn without haze (huge near triangles: their far corners' haze bleeds to the camera)
    aurora = extra.pop("aurora", None)   # {"tex", "blend"}: the vertex-animated aurora, looped from a frame burst
    OPAQUE_IGNORED_ALPHA[0] = bool(extra.pop("ignoreTexAlpha", False))
    pulse_flow = extra.pop("pulseFlow", None)   # travelling light along a mesh (pulse_flow_layers)
    nudge_y = extra.pop("objNudgeY", {})   # {model file: dy}: move a written mesh up / down (e.g. out of a floor it z-fights)
    SUBDIV_TEX.clear(); SUBDIV_TEX.update(extra.pop("subdivide", {}))
    UV_SCROLL.clear(); UV_SCROLL.update(extra.pop("uvScroll", {}))
    ground = extra.pop("ground", None)   # {"tex", "y", "x0", "x1", "z0", "z1", "tile", "cell"}: a wide flat ground under the floor (ground_tris)
    motion = extra.pop("motion", None)   # "scenery" / "airship": moving parts from the game's motion logs (stagemotion.py)
    mspecs = []
    if placed and motion:
        import stagemotion
        if motion == "scenery":
            ride, others, mspecs = stagemotion.scenery_motion(sc, sid)
            moved |= ride | others
        elif motion == "airship":
            used, mspecs = stagemotion.airship_motion(sc, sid)
            moved |= used
        elif motion == "carnival":
            used, mspecs = stagemotion.carnival_motion(sc, sid)
            moved |= used
        elif motion == "factory":
            used, mspecs = stagemotion.factory_motion(sc, sid)
            moved |= used
    AURORA_TAKEN.clear()
    if placed and aurora:
        import stagemotion
        mspecs += stagemotion.aurora_specs(sid, aurora["tex"], aurora["blend"])
        AURORA_TAKEN.add(aurora["tex"])
    if placed:
        GROW_ORIGIN.clear()
        groups = placed_groups(sc, sid, set(sections) - moved, grow, gaps)
        if ground:
            groups.setdefault((ground["tex"] - 0xC10, "ONE/ZERO", "ground"), []).extend(ground_tris(sc, ground))
        if motion == "scenery" and RIDE_GROUPS:
            mspecs += stagemotion.ride_specs(RIDE_GROUPS)
        RIDE_MATRIX[0] = None
    else:
        for s in sc.secs:
            if s["index"] in sections and s["index"] not in moved:
                for key, tris in section_groups(sc, s).items():
                    groups.setdefault(key + ("",), []).extend(tris)
    written = set()

    def tex_png(tex):
        if tex >= len(sc.textures):   # untextured meshes (0xFFFFFFFF): a white picture, coloured by the layer's tint
            if "white" not in written:
                write_png(os.path.join(out, "white.png"), 8, 8, bytes([255]) * 256)
                written.add("white")
            return "white"
        tn = "C%02X" % (0x10 + tex)
        if tn not in written:
            t = sc.textures[tex]
            write_png(os.path.join(out, tn + ".png"), t["w"], t["h"], decode_texture(tdata, t))
            written.add(tn)
        return tn

    layers = []
    if placed:   # the custom-stage view clips past z -100 000 (the airship night's sky band reaches -110 000): farther
        # vertices are pulled in along the ray from the game camera (0, 95, 812), so they stay where the screen shows them
        def pull(v):
            if v[2] >= -98000:
                return v
            s = (812.0 + 98000.0) / (812.0 - v[2])
            return (v[0] * s, 95.0 + (v[1] - 95.0) * s, 812.0 + (v[2] - 812.0) * s) + tuple(v[3:])
        groups = {k: [tuple(pull(v) for v in tri) for tri in tris] for k, tris in groups.items()}
    if placed:   # one-sided where the camera can only see one side (2026-12-10: River Raft went over the per-frame model
        # vertex cap with every triangle emitted twice): each triangle turned to face the game camera's positions (x
        # -1500 .. 1500, height 0 .. 600, z 812); seen edge-on / from both sides -> a two-sided "<layer> (both sides)" part.
        # Degenerate strip triangles are dropped. OBJ (a, b, c) faces the camera when counter-clockwise (EmitModel
        # emits a, c, b = the game's winding).
        cams = [(x, y, 812.0) for x in (-1500.0, 0.0, 1500.0) for y in (0.0, 95.0, 600.0)]
        og = {}
        for key, tris in groups.items():
            one, two = [], []
            for tri in tris:
                a, b, c = tri
                ux, uy, uz = b[0] - a[0], b[1] - a[1], b[2] - a[2]
                vx, vy, vz = c[0] - a[0], c[1] - a[1], c[2] - a[2]
                nx, ny, nz = uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx
                nl = (nx * nx + ny * ny + nz * nz) ** 0.5
                if nl < 1e-6:
                    continue
                ds = [(nx * (p[0] - a[0]) + ny * (p[1] - a[1]) + nz * (p[2] - a[2])) / nl for p in cams]
                if all(d > 1.0 for d in ds):
                    one.append(tri)
                elif all(d < -1.0 for d in ds):
                    one.append((a, c, b))
                else:
                    two.append(tri)
            if one:
                og[key + (False,)] = one
            if two:
                og[key + (True,)] = two
        groups = og
    else:
        groups = {k + (True,): v for k, v in groups.items()}
    for (tex, blend, tag, two), tris in sorted(groups.items()):
        tn = tex_png(tex)
        fn = "%s_%s%s%s.obj" % (tn, blend.replace("/", "_").lower(), "_" + tag if tag else "", "_2s" if two and placed else "")
        nv = write_obj(os.path.join(out, fn), tris, sid, tn, blend)
        add = blend.endswith("/ONE")
        what = {"": "", "gap": "gap fill ", "ground": "wide ground "}.get(tag, "moving " if tag.startswith("cap") else "sky ")
        if blend.endswith("/IA"):   # (an opaque copy of the picture: mesh_blend)
            if tn + "_o" not in written:
                from PIL import Image
                im = Image.open(os.path.join(out, tn + ".png")).convert("RGBA"); im.putalpha(255); im.save(os.path.join(out, tn + "_o.png"))
                written.add(tn + "_o")
        L = {"name": "%s %s%s(%d triangles%s)" % (tn, what, "glow " if add else "", len(tris), ", both sides" if two and placed else ""),
             "kind": "model", "model": fn, "image": tn + ".png", "depth": -0.01, "x": 0, "y": 0, "z": 0, "scale": 1, "light": 0,
             "twoSided": two, "additive": add, "visible": True}
        if blend.endswith("/IA"):
            L["image"] = tn + "_o.png"
        if tex + 0xC10 in UV_SCROLL and tag != "ground":
            L["uvScrollU"], L["uvScrollV"] = UV_SCROLL[tex + 0xC10]
        if tag == "ground":   # (the whole picture, opaque: as the floor strips draw it with "ignore texture alpha")
            from PIL import Image
            im = Image.open(os.path.join(out, tn + ".png")).convert("RGBA"); im.putalpha(255)
            im.save(os.path.join(out, tn + "_ground.png"))
            L["image"] = tn + "_ground.png"
        if tag.startswith("grow"):
            g = dict(grow[int(tag[4:].split(".")[0])])
            if g.get("about0"):
                g["origin"] = GROW_ORIGIN.get(tag, (0, 0, 0))
            L.update(grow_fields(g, tris))
        layers.append(L)
        print("  layer %s %-14s %5d triangles %4d vertices%s" % (tn, blend, len(tris), nv, "  additive" if add else ""))
    for n_, m in enumerate(mspecs):   # moving parts (keys / spins, worldPose)
        tn = tex_png(m["tex"])
        fn = "m%02d_%s_%s_%s%s.obj" % (n_, m["label"].split()[0], tn, m["blend"].replace("/", "_").lower(), "_2s" if m["two"] else "")
        nv = write_obj(os.path.join(out, fn), m["tris"], sid, tn, m["blend"])
        if m.get("pose_tris"):   # more shapes (same vertices), blended in turn
            pf = []
            for k, ptris in enumerate(m["pose_tris"]):
                pf.append(fn[:-4] + "_p%02d.obj" % (k + 1))
                write_obj(os.path.join(out, pf[-1]), ptris, sid, tn, m["blend"])
            m["fields"] = dict(m["fields"], poses=pf)
        add = m["blend"].endswith("/ONE")
        L = {"name": "%s moving %s(%d triangles%s, %s)" % (tn, "glow " if add else "", len(m["tris"]), ", both sides" if m["two"] else "", m["label"]),
             "kind": "model", "model": fn, "image": tn + ".png", "depth": -0.01, "x": 0, "y": 0, "z": 0, "scale": 1, "light": 0,
             "twoSided": m["two"], "additive": add, "visible": True}
        if m["blend"].endswith("/IA"):   # (opaque copy: mesh_blend)
            from PIL import Image
            im = Image.open(os.path.join(out, tn + ".png")).convert("RGBA"); im.putalpha(255); im.save(os.path.join(out, tn + "_o.png"))
            L["image"] = tn + "_o.png"
        L.update(m["fields"])
        layers.append(L)
    if mspecs:
        print("  %d moving layers" % len(mspecs))
    for o in objs:
        g = section_groups(sc, sc.secs[o["section"]], local_ok=True)
        if len(g) != 1 and o.get("poses"):
            print("  section %d: %d texture groups with poses, skipped" % (o["section"], len(g)))
            continue
        # one layer per (texture, blend) group: the same pose on each (2026-12-09, Clock Tower's objects use 2-4
        # textures); the 2nd.. are named "<name> #n" and get "<id>-n" ids (children follow the first)
        for gi, ((tex, blend), tris) in enumerate(sorted(g.items())):
            tn = tex_png(tex)
            fn = "s%02d_%s%s.obj" % (o["section"], tn, "_" + blend.replace("/", "_").lower() if len(g) > 1 else "")
            nv = write_obj(os.path.join(out, fn), tris, sid, tn, blend, o.get("y"))
            poses = []
            for p in o.get("poses", []):
                pg = section_groups(sc, sc.secs[p], local_ok=True)
                pf = "s%02d_%s.obj" % (p, tn)
                write_obj(os.path.join(out, pf), next(iter(pg.values())), sid, tn, blend)
                poses.append(pf)
            add = blend.endswith("/ONE")
            L = {"name": "%s (section %d)" % (tn, o["section"]), "kind": "model", "model": fn, "image": tn + ".png", "depth": -0.01,
                 "x": 0, "y": 0, "z": 0, "scale": 1, "light": 0, "twoSided": True, "additive": add, "visible": True}
            if poses:
                L["poses"] = poses
            if blend.endswith("/IA"):   # (an opaque copy of the picture: mesh_blend)
                from PIL import Image
                im = Image.open(os.path.join(out, tn + ".png")).convert("RGBA"); im.putalpha(255); im.save(os.path.join(out, tn + "_o.png"))
                L["image"] = tn + "_o.png"
            L.update(o.get("layer", {}))
            if gi:
                L["name"] = "%s #%d" % (L["name"], gi + 1)
                if "id" in L:
                    L["id"] = "%s-%d" % (L["id"], gi + 1)
            layers.append(L)
        print("  layer %-24s %s %-14s %4d triangles %4d vertices%s" % (L["name"], tn, blend, len(tris), nv, " +%d poses" % len(poses) if poses else ""))
    # per-texture layer tweaks of a stage spec ("layer_tweaks": {"C1B": {fields}}; "C1B sky": only those named so)
    for key, fields in tweaks.items():
        for L in layers:
            if L["image"] == key.split()[0] + ".png" and (len(key.split()) == 1 or key.split()[1] in L["name"]):
                L.update(fields)
    # opaque first, then the glows over them
    layers.sort(key=lambda L: (L["additive"], "gap fill" not in L["name"]))   # (gap copies first: the originals draw over them)
    if sky:   # a texture (rows a..b, flipped if v runs up) as a far repeating picture: the scene's own backdrop
        import numpy as np
        t = sc.textures[sky["tex"]]
        px = np.frombuffer(decode_texture(tdata, t), dtype=np.uint8).reshape(t["h"], t["w"], 4)[sky["rows"][0]:sky["rows"][1]]
        if sky.get("flip"):
            px = px[::-1]
        write_png(os.path.join(out, "sky.png"), px.shape[1], px.shape[0], px.tobytes())
        layers.insert(0, {"name": "Sky", "kind": "pixel", "image": "sky.png", "depth": -30, "x": 0, "y": sky.get("y", -150),
                          "scale": sky.get("scale", 10), "repeat": True, "visible": True, "noHaze": True})
    st = {"name": name, "base": sid, "plays": "heroclash", "bg": "#000000", "music": "", "floor": {"style": "none", "color": "#000000", "image": "", "tile": 384},
          "layers": layers}
    if triggers:
        st["triggers"] = triggers
    st.update(extra or {})
    for tn, rows in alpha_fade.items():   # (soft edges for an overlay whose edge shows: River Raft's canyon shadow)
        from PIL import Image
        import numpy as np
        p = os.path.join(out, tn + ".png")
        if os.path.exists(p):
            im = np.array(Image.open(p).convert("RGBA")).astype(float)
            h = im.shape[0]
            ramp = np.minimum(1.0, np.minimum(np.arange(h) + 0.5, h - 0.5 - np.arange(h)) / rows)
            im[:, :, 3] *= ramp[:, None]
            Image.fromarray(np.clip(im, 0, 255).astype(np.uint8), "RGBA").save(p)
    for L in layers:
        if L.get("image", "")[:3] in no_haze:
            L["noHaze"] = True
    if pulse_flow:
        layers += pulse_flow_layers(out, pulse_flow)
    for fn, dy in nudge_y.items():
        fp = os.path.join(out, fn)
        ls = open(fp).read().split("\n")
        for i, ln in enumerate(ls):
            if ln.startswith("v "):
                w = ln.split(); w[2] = "%g" % (float(w[2]) + dy); ls[i] = " ".join(w)
        open(fp, "w").write("\n".join(ls))
    for L in layers:   # our fighter shadows land on the floor layers (as the editor's per-layer Shadows option)
        if floor_hits(out, L):
            L["shadows"] = True
    with open(os.path.join(out, "stage.json"), "w") as f:
        json.dump(st, f, indent=1)


def floor_hits(out, L):
    """How many flat triangles of a still model layer lie where the fighters stand (|x| < 1500, |z| < 700, y near 0)."""
    import numpy as np
    if L.get("kind") != "model" or L.get("wave") or L.get("uvScrollU") or L.get("uvScrollV") or L.get("keys") or L.get("parent") or L.get("additive"):
        return 0
    if any(L.get(k) for k in ("x", "y", "z")) or L.get("scale", 1) != 1:
        return 0
    V, T = [], []
    for ln in open(os.path.join(out, L["model"])):
        p = ln.split()
        if not p:
            continue
        if p[0] == "v":
            V.append([float(q) for q in p[1:4]])
        elif p[0] == "f":
            ix = [int(q.split("/")[0]) - 1 for q in p[1:]]
            T.extend([V[ix[0]], V[ix[k]], V[ix[k + 1]]] for k in range(1, len(ix) - 1))
    if not T:
        return 0
    T = np.array(T)
    c = T.mean(1)
    n = np.cross(T[:, 1] - T[:, 0], T[:, 2] - T[:, 0])
    n /= np.linalg.norm(n, axis=1, keepdims=True) + 1e-9
    lo, hi = T.min(1), T.max(1)
    ok = (lo[:, 0] < 1500) & (hi[:, 0] > -1500) & (lo[:, 2] < 700) & (hi[:, 2] > -700) & (c[:, 1] > -150) & (c[:, 1] < 120) & (np.abs(n[:, 1]) > 0.85)
    return int(ok.sum())


def cave_lava():
    """Cave (Lava) 0E: its stage objects (setup list at 0xA6E9D0 .. : FUN_14064CCD0 lava, 0x64D040 cracks, 0x64D220
    eyes, 0x64D3E0 bats, 0x64D4E0 splash; 0x64CED0 = a falling drip on the empty sections 3 / 4: nothing to draw)."""
    objs = [
        # lava (FUN_14064cb20): y = 10 sin(frame + 30 n) deg - 53.6, v += 0.0005 a frame
        {"section": 1, "y": -53.6, "layer": {"name": "Lava (wave + scroll)", "wave": 10, "waveT": 6, "waveStep": 30, "uvScrollV": 0.03}},
        # eyes (FUN_14064d0f0): colour 0 until a fighter hits the floor (S+0x32533), then sin 0 -> 1 -> 0 over 180 frames
        {"section": 17, "layer": {"name": "Eyes", "tint": "#000000"}},
    ]
    # glow cracks (FUN_14064cf20): sections 9 / 11 / 13 / 15 (10 / 12 / 14 / 16 = clean copies), counter from (3 - k) x 60,
    # u += 0.001 x counter, colour = 0.25 sin(3.6 deg x counter) + 0.25 (a 100-frame cycle)
    for k in range(4):
        objs.append({"section": 9 + 2 * k, "layer": {"name": "Crack %d (pulse)" % (k + 1), "bright": 0.5, "pulse": 1,
                     "pulseT": round(100 / 60, 4), "pulsePhase": round(((3 - k) * 60 / 100.0) % 1.0, 3), "uvScrollU": 0.06}})
    # bats (FUN_14064d280): wing pose = section 18 + [0 x8, 1 x2, 2 x8][frame % 18]; two paths (0xA777D0 / 0xA778D0)
    paths = [
        [(200, 1500, -2000), (-12, 103, -1530), (530, 820, -1230), (720, 660, -1080), (360, 570, -690), (-140, 440, -380), (20, 360, -250),
         (-480, 550, -60), (-560, 700, -190), (-800, 700, -820), (-980, 900, -1000), (-800, 700, -820), (-560, 700, -190), (-480, 550, -60),
         (20, 360, -250), (-140, 440, -380), (360, 570, -690), (720, 660, -1080), (530, 820, -1230), (-12, 103, -1530), (200, 1500, -2000)],
        [(1200, 500, -1000), (800, 400, -700), (700, 500, -500), (800, 450, -300), (500, 400, -200), (0, 300, -200), (-200, 500, -200),
         (100, 500, -200), (300, 400, -100), (600, 500, -50), (1200, 500, 300), (600, 500, -50), (300, 400, -100), (100, 500, -200),
         (-200, 500, -200), (0, 300, -200), (500, 400, -200), (800, 450, -300), (700, 500, -500), (800, 400, -700), (1200, 500, -1000)],
    ]
    for b, pts in enumerate(paths):
        keys, loop = path_keys(pts)
        objs.append({"section": 18, "poses": [19, 20], "layer": {"name": "Bat %d" % (b + 1), "poseMs": [133, 33, 133],
                     "keys": keys, "loop": round(loop, 4)}})
    # splash (FUN_14064d460): frames section 21 + [0,0,1,1,2,2,3,3], then a random spot of 8 (0xA78020)
    spots = [(-1000, -12, -280), (0, -12, -400), (-1000, 7, -180), (-1000, -5.5, 100), (-200, -10, 100), (600, -4, 130),
             (100, 320, -2000), (-50, 50, -1700)]
    keys, loop = hold_keys(spots, 8, 60)
    objs.append({"section": 21, "poses": [22, 23, 24], "layer": {"name": "Splash", "poseMs": [33, 33, 33, 34], "keys": keys, "loop": round(loop, 4)}})
    triggers = [{"name": "Eyes glow", "when": "knockdown", "value": 3, "every": True,
                 "effects": [{"target": "layer", "layer": "Eyes", "tint": "#ffffff", "in": 1.5, "hold": 0, "out": 1.5}]}]
    return {0, 1, 9, 11, 13, 15, 17}, objs, triggers


def world_key(t, x, y, z, scale=1.0, ease="linear"):
    """A model key for a world-space point (x / y at the fighters' plane, scale 1 / k: PoseMat's k = (812 - z) / 812)."""
    k = (812.0 - z) / 812.0
    return {"t": round(t, 4), "x": round(x / k, 2), "y": round(y / k, 2), "z": round(z, 2), "scale": round(max(0.001, scale / k), 5), "ease": ease}


class GameRand:
    """Stand-in for the game's rand() (FUN_14060fa40): the sequence differs, the spread is the same."""
    def __init__(self, seed):
        import random
        self.r = random.Random(seed)

    def __call__(self):
        return self.r.randrange(0, 0x8000)


def cave_drips(drips=18, rings=3, seed=11, name="Drip"):
    """Cave's falling drip (FUN_14064ced0 / 64cd30; empty sections in Cave (Lava), water drops in Cave 05, which runs
    three of them): spawns at (rand%2000 - 1000, 975 + rand%200, -2240 + rand%2000 - 1000), falls with velocity += -1 a
    frame, scale 0.5; at y <= -63.6 it puts a ring there (FUN_140750c10: section 5, scale x / z 1 -> +0.1 a frame, 120
    frames) and respawns. -> objs (the drip + `rings` ring layers taking turns)."""
    rnd = GameRand(seed)
    dk, rk = [], [[] for _ in range(rings)]
    f = 0
    for d in range(drips):
        x = rnd() % 2000 - 1000 + 0.0; y = 975.0 + rnd() % 200; z = -2240.0 + rnd() % 2000 - 1000
        f += 1   # the spawn frame
        vy, n, pts = 0.0, 0, []
        while y > -63.6:
            pts.append((f + n, y))
            y += vy; vy -= 1.0; n += 1
        land = f + n
        # keys every 6 frames along the fall (linear between them), then the landing; hidden (tiny) while respawning
        for fr, py in pts[::6]:
            dk.append(world_key(fr / 60.0, x, py, z, 0.5))
        dk.append(world_key(land / 60.0, x, -63.6, z, 0.5))
        dk.append(world_key((land + 0.5) / 60.0, x, -63.6, z, 0.001, "hold"))
        r = rk[d % rings]
        r.append(world_key(max(0.0, land - 0.5) / 60.0, x, -63.6, z, 0.001, "hold"))
        r.append(world_key(land / 60.0, x, -63.6, z, 1.0))
        r.append(world_key((land + 120) / 60.0, x, -63.6, z, 13.0, "hold"))
        r.append(world_key((land + 120.5) / 60.0, x, -63.6, z, 0.001, "hold"))
        f = land
    loop = (f + 1) / 60.0
    objs = [{"section": 3, "layer": {"name": name, "tint": "#5a7880", "keys": dk, "loop": round(loop, 4)}}]
    for i, r in enumerate(rk):
        objs.append({"section": 5, "layer": {"name": "%s ring %d" % (name, i + 1), "keys": r, "loop": round(loop, 4)}})
    return objs


def cave_water():
    """Cave 05. Stage objects (FUN_140620200): fn array 0xA6EC20[stage] (Cave and Cave (Lava) share 0xA6E9D0), run
    in the order of the index list 0xA6ECB0[stage] (-1 ends; null entries skipped). Cave: [0,1,1,1,3,4,5,6] = water
    (section 1, the lava's wave + scroll code), THREE drips, glints 9-15, eyes 17, bats, splash. Fog 0xA6ED40 + 12 n:
    Cave #22224B (Cave (Lava) #201010) - the open areas' colour, used as bg."""
    secs, objs, triggers = cave_lava()
    for o in objs:
        L = o["layer"]
        if L["name"].startswith("Lava"):
            L["name"] = "Water (wave + scroll)"
        elif L["name"].startswith("Crack"):
            L["name"] = L["name"].replace("Crack", "Glint")
    for k in range(3):
        objs += cave_drips(seed=11 + k, name="Drip %d" % (k + 1))
    # ignoreTexAlpha (2026-12-11 review): the rock meshes have the PVR ignore-alpha bit; drawn with alpha the pillars had holes
    return secs | {3, 5}, objs, triggers, {"bg": "#22224b", "gfx": {"kit": "cave"}, "ignoreTexAlpha": True,
                                     # amount 0.35 (was 0.7: washed the monster face / back wall purple; 2026-12-11 review)
                                     "haze": {"color": "#22224b", "amount": 0.35, "from": -1, "to": -30}}


def pulse_flow_layers(out, spec):
    """A brightness pulse travelling along meshes (2026-12-11, Training's grid: user idea): additive copies of written
    meshes, cut into bands of "band" units along s = ax*x + ay*y + az*z + b (each part's "s"), each band a layer with the
    engine's sine "pulse" one "T" long and a phase that falls with s, so crests "wave" units apart move towards higher s.
    The copies sit 3 units towards the camera (no depth fight with the mesh under them); repeated faces are kept once."""
    import math
    cam = (0.0, 95.0, 812.0)
    band, wave, T = spec.get("band", 100), spec.get("wave", 1500), spec.get("T", 1.5)
    res = []
    for part in spec["parts"]:
        ls = open(os.path.join(out, part["model"])).read().split("\n")
        V, VT, F = [], [], []
        for ln in ls:
            w = ln.split()
            if not w: continue
            if w[0] == "v": V.append([float(x) for x in w[1:7]])
            elif w[0] == "vt": VT.append([float(x) for x in w[1:3]])
            elif w[0] == "f": F.append([tuple(int(i) - 1 for i in q.split("/")) for q in w[1:4]])
        ax, ay, az, b = part["s"]
        sv = lambda p: ax * p[0] + ay * p[1] + az * p[2] + b
        tris, seen = [], set()
        for f in F:
            P = [V[i] + VT[j] for i, j in f]   # x y z r g b u v
            key = frozenset(tuple(round(x, 1) for x in p[:3]) for p in P)
            if key in seen: continue   # (a both-sides file repeats its faces: one copy, else the light doubles)
            seen.add(key); tris.append(P)
        if not tris: continue
        smin = min(sv(p) for P in tris for p in P); smax = max(sv(p) for P in tris for p in P)
        lo = math.floor(smin / band) * band
        name = part.get("name", part["model"])
        k = 0
        while lo < smax:
            hi = lo + band
            out_tris = []
            for P in tris:   # clip the triangle to lo <= s <= hi (Sutherland-Hodgman, all attributes interpolated)
                poly = P
                for lim, sign in ((lo, 1), (hi, -1)):
                    np_ = []
                    for i in range(len(poly)):
                        a_, c_ = poly[i], poly[(i + 1) % len(poly)]
                        da, dc = sign * (sv(a_) - lim), sign * (sv(c_) - lim)
                        if da >= 0: np_.append(a_)
                        if (da >= 0) != (dc >= 0):
                            u = da / (da - dc); np_.append([a_[q] + u * (c_[q] - a_[q]) for q in range(8)])
                    poly = np_
                    if len(poly) < 3: break
                for i in range(1, len(poly) - 1):
                    out_tris.append((poly[0], poly[i], poly[i + 1]))
            if out_tris:
                fn = "pulse_%s_%02d.obj" % (os.path.splitext(part["model"])[0], k)
                with open(os.path.join(out, fn), "w") as f:
                    f.write("# pulse band %d of %s (stagescene.py pulse_flow_layers)\n" % (k, part["model"]))
                    n = 0
                    for tri in out_tris:
                        for p in tri:
                            d = [cam[q] - p[q] for q in range(3)]; ln = math.sqrt(sum(x * x for x in d)) or 1
                            f.write("v %.3f %.3f %.3f %.4f %.4f %.4f\nvt %.5f %.5f\n" % (p[0] + 3 * d[0] / ln, p[1] + 3 * d[1] / ln, p[2] + 3 * d[2] / ln,
                                                                                    p[3], p[4], p[5], p[6], p[7]))
                        f.write("f %d/%d %d/%d %d/%d\n" % (n + 1, n + 1, n + 2, n + 2, n + 3, n + 3)); n += 3
                mid = (lo + hi) / 2
                res.append({"name": "%s pulse %02d" % (name, k + 1), "kind": "model", "model": fn, "image": part["image"],
                            "depth": -0.01, "x": 0, "y": 0, "z": 0, "scale": 1, "light": 0, "twoSided": True, "additive": True,
                            "visible": True, "opacity": spec.get("opacity", 0.8), "pulse": 1, "pulseT": T, "pulsePow": spec.get("pow", 1),
                            "pulsePhase": round((-mid / wave) % 1.0, 4)})
                k += 1
            lo = hi
        print("  pulse flow %-24s %d bands" % (name, k))
    return res


def rot_mat(yaw, pitch, roll):
    """customstage.cpp RotMat: R = Ry * Rx * Rz (degrees)."""
    import math
    d = math.pi / 180
    cy, sy, cp, sp, cr, sr = math.cos(yaw * d), math.sin(yaw * d), math.cos(pitch * d), math.sin(pitch * d), math.cos(roll * d), math.sin(roll * d)
    Rz = [[cr, -sr, 0], [sr, cr, 0], [0, 0, 1]]; Rx = [[1, 0, 0], [0, cp, -sp], [0, sp, cp]]; Ry = [[cy, 0, sy], [0, 1, 0], [-sy, 0, cy]]
    mm = lambda A, B: [[sum(A[i][k] * B[k][j] for k in range(3)) for j in range(3)] for i in range(3)]
    return mm(Ry, mm(Rx, Rz))


def spline_keys(K, segs, steps=8, ease="linear", t0=0.0):
    """MvC2's keyed stage-object path (FUN_14064bed0 / 64c580 / 64c970): keys K = [x, y, z, rx, ry, rz, frame]; segment s
    lasts K[s+1].frame - K[s].frame frames and blends K[s], K[s+1], K[s+2] with the quadratic B-spline (FUN_140644770).
    Rotations are degrees (x = pitch, y = yaw, z = roll). -> model keys (world_key placement), end time."""
    keys, t = [], t0
    for s in segs:
        dur = K[s + 1][6] - K[s][6]
        for i in range(steps):
            u = i / steps
            w = (0.5 * (1 - u) ** 2, (1 - u) * u + 0.5, 0.5 * u * u)
            p = [w[0] * K[s][q] + w[1] * K[s + 1][q] + w[2] * K[s + 2][q] for q in range(6)]
            k = world_key(t + u * dur / 60.0, p[0], p[1], p[2], 1.0, ease)
            k.update({"pitch": round(p[3], 3), "yaw": round(p[4], 3), "roll": round(p[5], 3)})
            keys.append(k)
        t += dur / 60.0
    s = segs[-1]
    p = [0.5 * K[s + 1][q] + 0.5 * K[s + 2][q] for q in range(6)]   # u = 1
    k = world_key(t, p[0], p[1], p[2], 1.0, ease)
    k.update({"pitch": round(p[3], 3), "yaw": round(p[4], 3), "roll": round(p[5], 3)})
    keys.append(k)
    return keys, t


def static_pose(x, y, z, **rot):
    """Layer fields placing a local-space model at a world point (no keys)."""
    k = world_key(0, x, y, z)
    L = {"x": k["x"], "y": k["y"], "z": k["z"], "scale": k["scale"]}
    L.update(rot)
    return L


def swamp(sid):
    """Swamp 04 / Swamp (Evening) 0D: fn array 0xA6E960 (shared), index lists 0xA6EAD8 (04: 0..7) / 0xA6EBD0 (0D: 1,4,6,7,8).
      0 FUN_14064bd00  section 1, a water wheel at (-920, 80, -620), yaw 255, pitch += 1 deg a frame
      1 FUN_14064be70  section 2 (3 = clean copy): u += counter x 0.01 (04, wraps 100) / 0.002 (0D, wraps 500)
      2 FUN_14064c1f0  section 4, a boat keyed once along 0xA77438 (segments 0..3, then it stops beached); child section
                       32 at (-390, 950, 160) shears x -= t/400 x y x 0.2 over 400 frames once the boat reaches segment 2
      3 FUN_14064c300  flipbook sections 5 / 6 / 7, five frames each
      4 FUN_14064c550  on a knockdown three rocks (sections 9 / 16 / 23) fall from 0xA77650 (+ rand 0..329 x), accel
                       -1 / -0.7 / -0.5, a splash (10-15 / 17-22 / 24-29) where they pass y -85
      5 FUN_14064c790  section 8, a boat looping 0xA776B8 segment 1 (3000 frames); child section 30 (31 clean) u scroll 0.01
      6 FUN_14064c910  section 34 (35 clean): u += counter x 0.001 (wraps 1000)
      7 FUN_14064cac0  section 36 looping 0xA77728 segment 1 (6000 frames)
      8 FUN_140650df0  0D: sections 37 / 38 drifting x over 6000 frames (0x97F148 start, 0x97F160 distance)"""
    ev = sid == 0x0D
    objs, statics = [], {0}
    if not ev:
        objs.append({"section": 1, "layer": dict(name="Water wheel", spinX=60, **static_pose(-920, 80, -620, yaw=round(46422 * 360 / 65536, 2)))})
    # (the wheel's section is world-flagged but local: placed by its object)
    objs.append({"section": 2, "layer": {"name": "Water flow", "uvScrollU": 0.12 if ev else 0.6}})
    objs.append({"section": 34, "layer": {"name": "Water flow 2", "uvScrollU": 0.06}})
    if not ev:
        # the beaching boat (once from the match start)
        K = [[-1695, 0, -920, 80, -620, 0, 0], [2250, 27, -6000, 0, 30, 0, 200], [1375, 27, -4230, 0, 10, 0, 400],
             [500, 27, -2460, 0, 0, 0, 600], [200, 40, -2150, -5, 0, 0, 800], [340, -34, -2150, -5, 0, -11.5, 1000],
             [400, -49, -2150, 0, 0, -20, 1200]]
        keys, end = spline_keys(K, [0, 1, 2, 3])
        objs.append({"section": 4, "layer": {"name": "Boat (arrives)", "id": "boat1", "once": True, "keys": keys}})
        # its mast (section 32): at rest on the boat's first key, then the shear as a roll over 400 frames from segment 2
        k0 = keys[0]
        kk = (812.0 - k0["z"]) / 812.0
        R = rot_mat(k0["yaw"], k0["pitch"], k0["roll"])
        o = (-390, 950, 160)
        wx, wy, wz = (k0["x"] * kk + sum(R[0][j] * o[j] for j in range(3)), k0["y"] * kk + sum(R[1][j] * o[j] for j in range(3)),
                      k0["z"] + sum(R[2][j] * o[j] for j in range(3)))
        base = static_pose(wx, wy, wz, yaw=k0["yaw"], pitch=k0["pitch"], roll=k0["roll"])
        start = 400 / 60.0
        mk = [dict(base, t=0, ease="hold"), dict(base, t=round(start, 4), ease="linear"),
              dict(base, t=round(start + 400 / 60.0, 4), roll=round(k0["roll"] + 11.3, 3), ease="hold")]
        for m in mk:
            m.pop("scale", None)
        objs.append({"section": 32, "layer": dict(name="Boat mast (falls)", parent="boat1", once=True, keys=mk, **base)})
        objs.append({"section": 5, "poses": [6, 7], "layer": {"name": "Sparkle flipbook", "poseMs": [83, 83, 83]}})
        # the crossing boat (loop), its wake scrolling with it
        K = [[0, 0, 0, 0, 0, 0, 0], [13000, -103, 5765, 0, 0, 0, 3000], [5800, -103, 510, 0, 0, 0, 6000],
             [-1400, -103, -4745, 0, 0, 0, 9000], [-8600, -103, -10000, 0, 0, 0, 0]]
        keys, end = spline_keys(K, [1], steps=10)
        objs.append({"section": 8, "layer": {"name": "Boat (crossing)", "id": "boat2", "keys": keys, "loop": round(end + 0.01, 4)}})
        w0 = keys[0]
        objs.append({"section": 30, "layer": {"name": "Boat wake", "parent": "boat2", "uvScrollU": 0.6, "x": w0["x"], "y": w0["y"], "z": w0["z"], "scale": w0["scale"]}})
        K = [[-8600, -103, -10000, 0, 0, 0, 0], [12000, 125, -9240, 0, 0, 0, 6000], [0, 125, -9240, 0, 0, 0, 12000],
             [-12000, 125, -9240, 0, 0, 0, 0]]
        keys, end = spline_keys(K, [1], steps=4)
        objs.append({"section": 36, "layer": {"name": "Far boat", "keys": keys, "loop": round(end + 0.01, 4)}})
    else:
        # clouds: x from start to start + distance over 6000 frames, then back
        for i, (sx, sy, sz, dist) in enumerate([(319.0, 25.7, -943.0, 4224.24), (-1668.1, 13.36, -600.7, 2868.1)]):
            objs.append({"section": 37 + i, "layer": {"name": "Cloud %d" % (i + 1), "keys": [
                {"t": 0, "x": sx, "y": sy, "z": sz, "ease": "linear"}, {"t": 100.0, "x": sx + dist, "y": sy, "z": sz, "ease": "linear"}],
                "loop": 100.01}})
    # rocks falling on a knockdown (stage start too: a once layer plays from the match start)
    rocks = [((-1420, 2130, -1380), -370, -1.0, 9, 10), ((-1360, 1920, -1430), -150, -0.7, 16, 17), ((-1500, 1800, -1420), -360, -0.5, 23, 24)]
    trig_fx = []
    for i, ((x, y0, z), yend, acc, sec, splash) in enumerate(rocks):
        x += 165   # (rand() % 330: the middle)
        keys, y, v, f, hit = [], float(y0), 0.0, 0, None
        keys.append(world_key(0, x, y, z, 1.0))
        while y > yend:
            y += v; v += acc; f += 1
            if hit is None and y <= -85:
                hit = f
            if f % 6 == 0:
                keys.append(world_key(f / 60.0, x, y, z, 1.0))
        keys.append(world_key(f / 60.0, x, yend, z, 1.0))
        keys.append(world_key((f + 0.5) / 60.0, x, yend, z, 0.001, "hold"))
        keys.append(world_key((f + 1) / 60.0, x, yend, z, 0.001, "hold"))
        objs.append({"section": sec, "layer": {"name": "Rock %d (knockdown)" % (i + 1), "once": True, "keys": keys}})
        sk = [world_key(0, x, -85, z, 0.001, "hold"), world_key(hit / 60.0, x, -85, z, 1.0, "hold"),
              world_key((hit + 18) / 60.0, x, -85, z, 0.001, "hold"), world_key((hit + 19) / 60.0, x, -85, z, 0.001, "hold")]
        objs.append({"section": splash, "poses": list(range(splash + 1, splash + 6)),
                     "layer": {"name": "Rock %d splash" % (i + 1), "once": True, "poseMs": 50, "keys": sk}})
        trig_fx += [{"target": "layer", "layer": "Rock %d*" % (i + 1), "play": True}]
    triggers = [{"name": "Rocks fall", "when": "knockdown", "value": 3, "every": True, "effects": trig_fx}]
    fog = "#ffffd8" if not ev else "#000000"
    extra = {"bg": fog}
    if ev:
        extra["gfx"] = {"kit": "petals"}   # atmos.cpp's cherry blossoms (0x0D)
    return statics, objs, triggers, extra


def swing_keys(x, y, z, yaw, period, amp, phase=0.0, offset=0.0, step=5):
    """Keys for a local model at a world point swinging pitch = offset + amp x sin(phase + 360 t / period) (degrees;
    period in frames). -> (keys, loop seconds)."""
    import math
    keys = []
    for f in range(0, period + 1, step):
        k = world_key(f / 60.0, x, y, z)
        k.update({"yaw": yaw, "pitch": round(offset + amp * math.sin(math.radians(phase + 360.0 * f / period)), 3)})
        keys.append(k)
    return keys, round(period / 60.0 + 1e-4, 4)


def clock_tower(sid):
    """Clock Tower 06 / Clock Tower (Snow) 0F: fn array 0xA6EA18 (shared), index lists 0xA6EB28 (06: 0,1,2,4) /
    0xA6EC00 (0F: 2,4,5). Angles: game +0x5C / 60 / 64 = pitch / yaw / roll.
      0 FUN_14064d780  gears: sections 1 / 2 at 0xA78080, yaw 303, pitch += 0.5 / 0.25 deg a frame; pendulums: section 3
                       at 0xA780A0 (yaw 36) pitch 45 sin(s), s += 2 deg a frame (the second from 180), each with a child
                       section 7 swinging 20 sin(s'), s' += 3; section 6 at (-354, -120, -2450) yaw 126, pitch
                       45 sin(s) - 90, s += 1
      1 FUN_14064daa0  section 5 flown linearly over 6000 frames (0xA78100 curves: x -6000 -> 2675, y 3000, z -12200 ->
                       4826) then deleted, yaw 117; child section 11 (untextured)
      2 FUN_14064dc70  clock hands: sections 9 / 10 at 0xA78130, yaw 122.8, pitch = minutes x 6 / (h % 12 x 60 + m) / 2
                       from the console clock (PTR_DAT_140acd3a0 + 0x7ac / 0x7a8)
      4 FUN_14064e340  section 4 (clock face) at (1524, 785, -951) yaw 285, with a waving sign (FUN_140750e30: section
                       21 = section 22's vertices waved) at (1313, 1197, -730) yaw 315; once a match, a knockdown near it
                       swaps it for section 8 and throws 9 pieces (FUN_14064e3c0 / 64dd80: sections 12 + i, piece i
                       waits 6 i frames then flies 50 frames from 0xA78170 (0-3) or the sign (4-8) to 0xA781D0, rotations
                       0xA781A0 -> 0xA78240, falling with a = 2 dy / 2500)
      5 FUN_1406511c0  0F snow sheets: sections 23 / 24 at 0x97F170, x = x0 + 100 sin(360 s / T), y = y0 + s dy / T,
                       T = 400 / 600 frames, dy -1354.9 / -2250.9"""
    snow = sid == 0x0F
    objs, statics = [], {0}
    if not snow:
        for i, (pos, rate) in enumerate([((-296, 75, -3157), 30), ((-465, -90, -2745), 15)]):
            objs.append({"section": 1 + i, "layer": dict(name="Gear %d" % (i + 1), spinX=rate, **static_pose(*pos, yaw=303.0))})
        for i, pos in enumerate([(1260, 1100, -4110), (2650, 1100, -5070)]):
            keys, loop = swing_keys(*pos, yaw=36.0, period=180, amp=45, phase=180.0 * i)
            objs.append({"section": 3, "layer": {"name": "Pendulum %d" % (i + 1), "id": "pend%d" % (i + 1), "keys": keys, "loop": loop}})
            keys, loop = swing_keys(*pos, yaw=36.0, period=120, amp=20)
            objs.append({"section": 7, "layer": {"name": "Pendulum %d bob" % (i + 1), "parent": "pend%d" % (i + 1), "keys": keys, "loop": loop}})
        keys, loop = swing_keys(-354, -120, -2450, yaw=126.0, period=360, amp=45, offset=-90)
        objs.append({"section": 6, "layer": {"name": "Swinging weight", "keys": keys, "loop": loop}})
        # section 5 flies past (once, from the match start); keys every 2 s while it is behind the camera plane
        keys = []
        for f in range(0, 6001, 120):
            x = -6000 + 8675 * f / 6000.0; z = -12200 + 17026 * f / 6000.0
            if z > 0:
                keys.append(dict(keys[-1], t=round(f / 60.0, 4), scale=0.001, ease="hold"))
                break
            k = world_key(f / 60.0, x, 3000, z); k["yaw"] = 117.0
            keys.append(k)
        objs.append({"section": 5, "layer": {"name": "Flyover", "id": "fly", "once": True, "keys": keys}})
    hands = [((578, 657, -2640), "minute"), ((559, 657, -2670), "hour")]
    for i, (pos, ck) in enumerate(hands):
        objs.append({"section": 9 + i, "layer": dict(name="Clock %s hand" % ck, clock=ck, **static_pose(*pos, yaw=122.8))})
    # the clock face and its sign; broken on the first knockdown of a round
    objs.append({"section": 4, "layer": dict(name="Clock face", **static_pose(1524, 785, -951, yaw=285.0))})
    objs.append({"section": 8, "layer": dict(name="Broken clock face", opacity=0, **static_pose(1524, 785, -951, yaw=285.0))})
    objs.append({"section": 21, "layer": dict(name="Clock sign", **static_pose(1313, 1197, -730, yaw=315.0))})
    starts = [(1299, 1066, -950), (1305, 1012, -892), (1332, 955, -839), (1363, 898, -789)] + [(1313, 1197, -730)] * 5
    srot = [(0, -82.1, 0), (0, -51.7, 0), (0, -45, 0), (0, -45, 0)] + [(0, -45, 0)] * 5
    ends = [(945, 36, -960), (846, 22, -794), (1084, 36, -730), (1152, 22, -561), (964, -125, -667), (1524, 318, -951),
            (1524, 395, -931), None, (1405, 498, -897)]
    erot = [(181.16, -82.1, 0), (0, -51.7, 0), (188.04, -45, 0), (99.78, -44.17, -16.23), (-38.9, -69, -54.9), (0, -45, 0),
            (11.45, -45, 0), None, (123.1, -45, 0)]
    fx = [{"target": "layer", "layer": "Clock face*", "opacity": 0, "in": 0, "hold": -1},
          {"target": "layer", "layer": "Clock sign*", "opacity": 0, "in": 0, "hold": -1},
          {"target": "layer", "layer": "Broken clock face*", "opacity": 1, "in": 0, "hold": -1}]
    for i in range(9):
        if ends[i] is None:
            continue   # (piece 7: section 19 is empty - a dust effect only)
        (x0, y0, z0), (x1, y1, z1) = starts[i], ends[i]
        keys = []
        pt = lambda f, x, y, z, r, s=1.0, e="linear": dict(world_key(f / 60.0, x, y, z, s, e), pitch=r[0], yaw=r[1], roll=r[2])
        keys.append(pt(0, x0, y0, z0, srot[i], e="hold"))
        d = 6 * i
        for f in range(0, 51, 5):
            u = f / 50.0
            r = tuple(round(srot[i][q] + (erot[i][q] - srot[i][q]) * u, 3) for q in range(3))
            keys.append(pt(d + f, x0 + (x1 - x0) * u, y0 + (y1 - y0) * u * u, z0 + (z1 - z0) * u, r))
        keys.append(pt(d + 51, x1, y1, z1, erot[i], e="hold"))
        objs.append({"section": 12 + i, "layer": {"name": "Clock piece %d" % (i + 1), "once": True, "opacity": 0, "keys": keys}})
    fx += [{"target": "layer", "layer": "Clock piece*", "play": True},
           {"target": "layer", "layer": "Clock piece*", "opacity": 1, "in": 0, "hold": -1}]
    # (a knockdown 30 s into the fight: the game wants one right by the tower, which our triggers can't tell; with
    # six fighters the first knockdown comes within seconds)
    triggers = [{"name": "Fight on", "when": "start", "value": 30, "effects": []},
                {"name": "Clock breaks", "when": "knockdown", "need": "Fight on", "effects": fx}]
    if snow:
        for i, ((x0, y0, z0), T, dy) in enumerate([((-165.3, 836.0, -903.0), 400, -1354.9), ((-194.0, 343.5, -870.0), 600, -2250.9)]):
            import math
            keys = [dict(world_key(f / 60.0, x0 + 100 * math.sin(2 * math.pi * f / T), y0 + f * dy / T, z0)) for f in range(0, T + 1, 10)]
            objs.append({"section": 23 + i, "layer": {"name": "Snow %d" % (i + 1), "keys": keys, "loop": round(T / 60.0 + 1e-4, 4)}})
    # the sky: the scene's backdrop (section 0 mesh 14, texture C1B v 0.18 .. 1, 66 000 x 45 000 units at z -49 300) is
    # cut to a rectangle in the custom-stage view (2026-12-09: smaller triangles or pulling it in did not help) -> left
    # out, and the same picture (flipped: v runs up) as a far repeating picture layer instead
    extra = {"bg": "#808080" if snow else "#8f8fcf", "skip_meshes": {0: [14]},
             "sky": {"tex": 11, "rows": (47, 256), "flip": True, "scale": 4, "y": -420}}
    if not snow:   # (2026-12-11 review: the walls' alpha holes let the castle / shadows behind show through; 0F is hand-edited)
        extra["ignoreTexAlpha"] = True
        # the far castle (mesh 2, C12, z -8228) is hidden behind the sky in the original; our sky picture doesn't
        # write depth, so it drew over it
        extra["skip_meshes"] = {0: [14, 2]}
    return statics, objs, triggers, extra


# Per stage: () -> (sections, objs, triggers[, stage.json extras]), from its stage-object code
def static_sections(sid, drop=(), keep_local=()):
    """First pass for a stage without a hand-made spec (2026-12-10): every used section, minus byte-identical copies
    (the game's double buffers for code-animated geometry) and `drop`. Small local-space objects stay out (they are
    placed by stage code) unless listed in keep_local."""
    import mvc2rom
    sc = Scene(mvc2rom.Rom().file(0x321 + 2 * sid))
    seen, secs = set(), set()
    for s in sc.secs:
        if s["used"] != 1 or s["index"] in drop:
            continue
        body = bytes(sc.d[s["off"] + 24:s["parsed_to"]])
        if body in seen:
            continue
        seen.add(body)
        secs.add(s["index"])
    return secs


def capture_models(sid, path=None):
    """The in-game frame capture (Shift+F8, shadow.cpp DumpGeo: logs\\stage_XX_verts.csv, a 1 vs 1 Training frame):
    -> {model number: 4x3 matrix (row vectors: world = [x y z 1] @ M)} fitted from the local -> world vertex pairs,
    and {(tex, rounded local first vertex): [model numbers]} for each drawn prim."""
    import csv, numpy as np
    path = path or os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "logs", "stage_%02X_verts.csv" % sid)
    pts, prims = {}, {}
    with open(path) as f:
        for r in csv.DictReader(f):
            m = int(r["model"])
            pts.setdefault(m, []).append(([float(r["lx"]), float(r["ly"]), float(r["lz"]), 1.0], [float(r["wx"]), float(r["wy"]), float(r["wz"])]))
            if r["v"] == "0":
                key = (int(r["tex"], 16) & 0xFFFF, round(float(r["lx"]), 1), round(float(r["ly"]), 1), round(float(r["lz"]), 1))
                prims.setdefault(key, set()).add(m)
    mats = {}
    for m, pl in pts.items():
        A = np.array([p[0] for p in pl]); W = np.array([p[1] for p in pl])
        X, *_ = np.linalg.lstsq(A, W, rcond=None)
        mats[m] = X
    return mats, prims


def is_identity(X):
    import numpy as np
    return np.allclose(X, np.vstack([np.eye(3), np.zeros(3)]), atol=1e-3)


def placements(sc, sid):
    """{section index: [4x3 matrices it was drawn with in the capture]} (identity = world space as in the file)."""
    mats, prims = capture_models(sid)
    MATCHED.clear()
    out, taken = {}, set()
    for s in sc.secs:
        if s["used"] != 1:
            continue
        found = set()
        for m in s["meshes"]:
            tex = 0xC10 + m["tex"] if m["tex"] < 0x40 else 0xFFFF
            for st in m["strips"]:
                v = st["verts"][0]
                key = (tex, round(v[0], 1), round(v[1], 1), round(v[2], 1))
                found |= prims.get(key, set())
                if key in prims:
                    MATCHED.add(key)
        sig = tuple((m["tex"], len(m["strips"])) for m in s["meshes"])
        if found and (frozenset(found), sig) in taken:
            continue   # the same draws as an earlier section of the same shape (the game's double buffers)
        taken.add((frozenset(found), sig))
        if found:
            uniq = []
            for mn in sorted(found):
                X = mats[mn]
                if not any(abs(X - U).max() < 0.5 for U in uniq):
                    uniq.append(X)
            out[s["index"]] = uniq
    return out


_inst_id = [1 << 44]
GROW_ORIGIN = {}   # grow tag -> the world position of its prims' model origin (about0 rules)


def xform_tri(tri, X):
    """A triangle's vertex tuples moved by a 4x3 placement matrix (normals left: these layers are unlit); new ids."""
    out = []
    for v in tri:
        x = v[0] * X[0][0] + v[1] * X[1][0] + v[2] * X[2][0] + X[3][0]
        y = v[0] * X[0][1] + v[1] * X[1][1] + v[2] * X[2][1] + X[3][1]
        z = v[0] * X[0][2] + v[1] * X[1][2] + v[2] * X[2][2] + X[3][2]
        _inst_id[0] += 1
        out.append((float(x), float(y), float(z)) + tuple(v[3:8]) + (_inst_id[0],))
    return out


def strip_tris(st):
    vs = st["verts"]
    if st["list"]:
        return [(vs[k], vs[k + 1], vs[k + 2]) for k in range(0, len(vs) - 2, 3)]
    return [(vs[k], vs[k + 1], vs[k + 2]) if k % 2 == 0 else (vs[k + 1], vs[k], vs[k + 2]) for k in range(len(vs) - 2)]


def placed_groups(sc, sid, sections, grow=(), gaps=()):
    """The generic stages (2026-12-10): each section where the game drew it in the capture (placements; a section
    drawn several times = several copies; never drawn = left out), one prim (strip) at a time so that the Hero Clash
    rules of atmos.cpp can be matched as the game matches its prims:
      grow: [{"tex", "zBelow", "k", "x", "y", ...}] = kSkyRules (and the airship's skyFix) -> their own layers with
            zoomGrow fields (first vertex z < zBelow, texture 0xCnn / 0xFFFF);
      gaps: [{"tex", "zMaxBelow", "zMaxAbove", "flat", "dx", "dy", "dz", "mirror", "xm", "cxMin", "cxMax", "sy"}] =
            kGapRules -> extra copies (always there: a static stage has no 'zoomed out only').
    -> {(tex, blend, tag): tris}; tag "" | "grow<i>" | "gap"."""
    place = placements(sc, sid)
    groups, dropped = {}, []
    for s in sc.secs:
        i = s["index"]
        if i not in sections:
            continue
        if i not in place:
            dropped.append(i)
            continue
        for X in place[i]:
            ident = is_identity(X)
            for mi, m in enumerate(s["meshes"]):
                if mi in SKIP.get(i, ()):
                    continue
                blend = mesh_blend(m)
                gtex = 0xC10 + m["tex"] if m["tex"] < 0x40 else 0xFFFF
                for st in m["strips"]:
                    tris = strip_tris(st)
                    if m["tex2"] != -3:
                        tris = [tuple(v[:4] + (0xFFFFFFFF,) + v[5:] for v in tri) for tri in tris]
                    if not ident:
                        tris = [xform_tri(t, X) for t in tris]
                    if not tris:
                        continue
                    if SUBDIV_TEX.get(gtex):   # (a huge sky dome: smaller triangles, so its pull-in doesn't warp the picture)
                        tris = subdivide(tris, SUBDIV_TEX[gtex])
                    z0 = tris[0][0][2]
                    tag = ""
                    for gi, g in enumerate(grow):
                        if g["tex"] == gtex and z0 < g.get("zBelow", 1e30):
                            tag = "grow%d" % gi
                            GROW_ORIGIN.setdefault(tag, tuple(round(float(c), 1) for c in (X[3] if not ident else (0, 0, 0))))
                            break
                    groups.setdefault((m["tex"], blend, tag), []).extend(tris)
                    # gap copies of this prim
                    xs = [v[0] for t in tris for v in t]; ys = [v[1] for t in tris for v in t]; zs = [v[2] for t in tris for v in t]
                    for r in gaps:
                        if r["tex"] != gtex or not (max(zs) < r.get("zMaxBelow", 1e9)) or not (max(zs) > r.get("zMaxAbove", -1e9)):
                            continue
                        if r.get("flat") and (min(ys) < -200 or max(ys) > 20):
                            continue
                        cx = (min(xs) + max(xs)) / 2
                        if cx < r.get("cxMin", -1e9) or cx > r.get("cxMax", 1e9):
                            continue
                        y0, sy = min(ys), r.get("sy", 1.0)
                        cp = []
                        for t in tris:
                            nt = []
                            for v in t:
                                x = 2 * r["xm"] - v[0] if r.get("mirror") else v[0] + r.get("dx", 0)
                                _inst_id[0] += 1
                                nt.append((x, y0 + (v[1] - y0) * sy + r.get("dy", 0), v[2] + r.get("dz", 0)) + tuple(v[3:8]) + (_inst_id[0],))
                            cp.append((nt[0], nt[2], nt[1]) if r.get("mirror") else tuple(nt))
                        groups.setdefault((m["tex"], blend, "gap"), []).extend(cp)
    if dropped:
        print("  not drawn in the capture (left out): sections %s" % ",".join(map(str, dropped)))
    # vertex-animated meshes (the glacier's aurora ribbons) never match the file: taken from the captured frame itself
    for tex, blend in CAPTURE_TEX.get(sid, ()):
        if tex in AURORA_TAKEN:
            continue   # (animated from a frame burst instead: stagemotion.aurora_specs)
        for ei, (tris, origin) in enumerate(capture_prims(sid, tex)):   # one layer per drawn prim (own model origin)
            for gi, g in enumerate(grow):
                if g["tex"] == tex:
                    tag = "grow%d.%d" % (gi, ei)
                    GROW_ORIGIN[tag] = origin
                    break
            else:
                tag = "cap%d" % ei
            groups.setdefault((tex - 0xC10, blend, tag), []).extend(tris)
            print("  from the capture: texture %X prim %d, %d triangles, origin %s" % (tex, ei, len(tris), origin))
    # every other stage draw of the captured frame that no file section accounts for (vertex-animated meshes: the
    # final stage's pools / arches, water, flags): as drawn, blend = the file's most common one for that texture
    skip = {t for t, _ in CAPTURE_TEX.get(sid, ())}
    blends = {}
    for s in sc.secs:
        for m in s["meshes"]:
            tsp = m["pvr"][2]
            gt = 0xC10 + m["tex"] if m["tex"] < 0x40 else 0xFFFF
            b = BLEND[tsp >> 29] + "/" + BLEND[(tsp >> 26) & 7]
            blends.setdefault(gt, {}).setdefault(b, 0)
            blends[gt][b] += 1
    extra_n = 0
    RIDE_GROUPS.clear()
    for (tex, kind, verts, on_path) in unmatched_prims(sid):
        if tex in skip or not (tex == 0xFFFF or 0xC10 <= tex < 0xC10 + len(sc.textures)):
            continue   # (not this stage's textures: effects / our own layers)
        b = max(blends.get(tex, {"ONE/ZERO": 1}).items(), key=lambda kv: kv[1])[0]
        if kind & 1:
            tris = [(verts[k], verts[k + 1], verts[k + 2]) for k in range(0, len(verts) - 2, 3)]
        else:
            tris = [(verts[k], verts[k + 1], verts[k + 2]) if k % 2 == 0 else (verts[k + 1], verts[k], verts[k + 2]) for k in range(len(verts) - 2)]
        ti = tex - 0xC10 if tex != 0xFFFF else 0xFFFFFFFF
        if not on_path and RIDE_MATRIX[0] is not None:
            # drawn pre-transformed (identity matrix) far out in the moving world (River Raft's canyon pieces): back
            # to the world's local coordinates through the capture's moving-world matrix, so they ride the course
            import numpy as np
            P = np.array([v[:3] for v in verts])
            if np.linalg.norm(P.mean(0)) > 5000:
                X = np.array(RIDE_MATRIX[0], float)
                Pl = (P - X[3]) @ np.linalg.inv(X[:3])
                lv = [tuple(Pl[k]) + tuple(verts[k][3:]) for k in range(len(verts))]
                tris = [tuple(lv[verts.index(v)] for v in tri) for tri in tris]
                on_path = True
        if on_path:
            RIDE_GROUPS.setdefault((ti, b), []).extend(tris)
            continue
        if SUBDIV_TEX.get(tex):
            tris = subdivide(tris, SUBDIV_TEX[tex])
        groups.setdefault((ti, b, "cap"), []).extend(tris)
        extra_n += len(tris)
    if extra_n:
        print("  from the capture (no file match): %d triangles" % extra_n)
    return groups


def unmatched_prims(sid):
    """Phase-0 (stage) prims of the capture whose (tex, first local vertex) no section matched -> [(tex, kind, verts)]."""
    import csv
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "logs", "stage_%02X_verts.csv" % sid)
    ride = set()
    if RIDE_MATRIX[0] is not None:   # prims drawn with the moving world's matrix: local coordinates, flagged
        import numpy as np
        mats, _ = capture_models(sid)
        ride = {m for m, X in mats.items() if np.abs(X[:3] - RIDE_MATRIX[0][:3]).max() < 2e-3 and np.abs(X[3] - RIDE_MATRIX[0][3]).max() < 150}   # (the sections' matrices differ by tens of units in one frame)
    import stagemotion
    skip_models = set()
    if stagemotion.CAPTURE_SKIP_ORIGINS:   # (animated from a frame burst: stagemotion.burst_pose_specs)
        mats, _ = capture_models(sid)
        skip_models = {m for m, X in mats.items() if any(abs(X[3][0] - q[0]) + abs(X[3][1] - q[1]) + abs(X[3][2] - q[2]) < 3
                                                          for q in stagemotion.CAPTURE_SKIP_ORIGINS)}
    ents = {}
    with open(path) as f:
        for r in csv.DictReader(f):
            if r["phase"] != "0" or int(r["model"]) in skip_models:
                continue
            e = ents.get(r["entry"])
            if e is None:
                tex = int(r["tex"], 16) & 0xFFFF
                key = (tex, round(float(r["lx"]), 1), round(float(r["ly"]), 1), round(float(r["lz"]), 1))
                e = ents[r["entry"]] = {"tex": tex, "kind": int(r["kind"], 16), "v": [], "skip": key in MATCHED, "ride": int(r["model"]) in ride}
            if e["skip"]:
                continue
            _inst_id[0] += 1
            c = ("lx", "ly", "lz") if e["ride"] else ("wx", "wy", "wz")
            e["v"].append((float(r[c[0]]), float(r[c[1]]), float(r[c[2]])), )
            e["v"][-1] = e["v"][-1] + (0, int(r["col"], 16), 0, float(r["u"]), float(r["vv"]), _inst_id[0])
    return [(e["tex"], e["kind"], e["v"], e["ride"]) for e in ents.values() if not e["skip"] and len(e["v"]) >= 3]


RIDE_MATRIX = [None]   # stagemotion.scenery_motion: the capture's moving-world matrix (4x3)
RIDE_GROUPS = {}       # {(tex, blend): local tris} of the unmatched capture prims on that matrix


MATCHED = set()   # capture prim keys (tex, first vertex) that a file section accounts for (placements)
CAPTURE_TEX = {0x07: [(0xC19, "SRC_A/ONE")]}   # sid -> [(texture, blend)] taken from the capture (see placed_groups)
AURORA_TAKEN = set()   # CAPTURE_TEX textures that stagemotion.aurora_specs animates (left out of the still capture)


def capture_prims(sid, tex, path=None):
    """The captured frame's prims with this texture as world-space triangles (vertex tuples like the file's: x y z,
    normal 0, colour, 0, u, v, id) -> [(tris, model origin)], one per prim. path: another capture (a burst frame)."""
    import csv
    path = path or os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "logs", "stage_%02X_verts.csv" % sid)
    mats, _ = capture_models(sid, path)
    ents = {}
    with open(path) as f:
        for r in csv.DictReader(f):
            if int(r["tex"], 16) & 0xFFFF != tex:
                continue
            e = ents.setdefault(int(r["entry"]), {"kind": int(r["kind"], 16), "model": int(r["model"]), "v": []})
            _inst_id[0] += 1
            e["v"].append((float(r["wx"]), float(r["wy"]), float(r["wz"]), 0, int(r["col"], 16), 0, float(r["u"]), float(r["vv"]), _inst_id[0]))
    out = []
    for e in ents.values():
        vs = e["v"]
        if e["kind"] & 1:   # 0x2001 / 0x2003: triangle lists
            tris = [(vs[k], vs[k + 1], vs[k + 2]) for k in range(0, len(vs) - 2, 3)]
        else:
            tris = [(vs[k], vs[k + 1], vs[k + 2]) if k % 2 == 0 else (vs[k + 1], vs[k], vs[k + 2]) for k in range(len(vs) - 2)]
        out.append((tris, tuple(round(float(c), 1) for c in mats[e["model"]][3])))
    return out


def grow_fields(g, tris):
    """stage.json zoomGrow fields for a grow rule; "centre": the matched prims' box centre (the airship's skyFix)."""
    L = {"zoomGrow": g["k"]}
    if g.get("centre"):
        xs = [v[0] for t in tris for v in t]; ys = [v[1] for t in tris for v in t]
        L["zoomGrowX"] = round((min(xs) + max(xs)) / 2, 1); L["zoomGrowY"] = round((min(ys) + max(ys)) / 2, 1)
    else:
        L["zoomGrowX"] = g.get("x", 0); L["zoomGrowY"] = g.get("y", 0)
    if g.get("about0"):
        L["zoomGrowZ"] = True; L["zoomGrowWide"] = g.get("wide", 1)
        L["zoomGrowX"], L["zoomGrowY"], L["zoomGrowAtZ"] = g["origin"]
    if g.get("dark"):
        L["zoomDark"] = g["dark"]; L["zoomDarkFrom"] = g.get("darkFrom", 0); L["zoomDarkTo"] = g.get("darkTo", 0)
    return L


def generic(sid, drop=(), extra=None):
    ex = dict(extra or {})
    ex["placed"] = True
    if sid in DEFAULT_LIGHTS:
        ex.setdefault("lights", DEFAULT_LIGHTS[sid])
    return static_sections(sid, drop), [], None, ex


STAGES_GENERIC = {
    0x00: ("decoded-airship", "Airship"), 0x09: ("decoded-airship-night", "Airship (Night)"),
    0x01: ("decoded-desert-sunset", "Desert (Sunset)"), 0x0A: ("decoded-desert-day", "Desert (Day)"),
    0x02: ("decoded-factory", "Factory"), 0x03: ("decoded-carnival", "Carnival"), 0x0C: ("decoded-carnival-dusk", "Carnival (Dusk)"),
    0x07: ("decoded-glacier", "Glacier"), 0x10: ("decoded-river-raft", "River Raft"), 0x08: ("decoded-final-stage", "Final Stage"),
    0x0B: ("decoded-training", "Training"),
}
# The Hero Clash fixes made on the built-in stages (atmos.cpp, TheSplitScreenGuy requests 2026-11-25 .. 12-06), carried over:
# kSkyRules / the airship's skyFix -> "grow", kGapRules (DESERT_GAPS) -> "gaps", BackgroundColours -> "bg" (top colour),
# the effects -> "gfx" "kit" (FxStage: the stage's own atmosphere).
_DESERT_GAPS = [
    {"tex": 0xC12, "zMaxBelow": -20000, "mirror": True, "xm": -16250}, {"tex": 0xC11, "zMaxBelow": -20000, "mirror": True, "xm": -16250},
    {"tex": 0xC12, "zMaxBelow": -20000, "mirror": True, "xm": 5515}, {"tex": 0xC11, "zMaxBelow": -20000, "mirror": True, "xm": 5515},
    {"tex": 0xC12, "zMaxAbove": -20000, "mirror": True, "xm": -4833}, {"tex": 0xC12, "zMaxAbove": -20000, "mirror": True, "xm": 4538},
    {"tex": 0xC10, "mirror": True, "xm": -5431}, {"tex": 0xC10, "mirror": True, "xm": 6241},
    {"tex": 0xC10, "dx": -23344}, {"tex": 0xC10, "dx": 24344},
    {"tex": 0xC10, "dx": 2500, "dy": 700, "dz": 300, "cxMin": 4000, "cxMax": 4200},
    {"tex": 0xC10, "dy": 700, "dz": 300, "mirror": True, "xm": 7315, "cxMin": 4000, "cxMax": 4200},
    {"tex": 0xC10, "dx": 2494, "dy": 900, "dz": 400, "cxMin": 1600, "cxMax": 1800, "sy": 2.2},
] + [dict(r, flat=True) for r in [
    # (2026-12-11: the copies 1780 nearer reach z 2016, behind the camera (z 812): our near-plane cut drew them as a
    # slab across the bottom right; the wide ground (_DESERT_GROUND) fills the front instead)
    {"tex": 0xC17, "mirror": True, "xm": -1856}, {"tex": 0xC17, "mirror": True, "xm": 1117},
    {"tex": 0xC18, "mirror": True, "xm": -1493}, {"tex": 0xC18, "mirror": True, "xm": 1821},
    ]]
# (the strips reach y -144..11 (up = +y): just under them; from their front edge (z 236) out to the far hills, past
# both screen edges)
# the sky dome (C15, ~1.5 million units out): its v scrolls 0.002 a frame (burst 2026-12-11); cut 4 x 4 for the pull-in
_DESERT_SKY = {"subdivide": {0xC15: 4}, "uvScroll": {0xC15: (0.0, 0.12)}}
_DESERT_GROUND = {"tex": 0xC17, "y": -150, "x0": -30000, "x1": 30000, "z0": -9000, "z1": 0, "tile": 450, "cell": 1500}


def _L(type, x=0, y=0, depth=0, radius=600, color="#ffffff", intensity=1.0, anim="steady", speed=1.0, phase=0.0, x0=-2000, x1=2000):
    return {"type": type, "x": x, "y": y, "depth": depth, "radius": radius, "x0": x0, "x1": x1, "color": color,
            "intensity": intensity, "anim": anim, "speed": speed, "phase": phase, "swing": 0}


def _F(x0, x1, color, intensity, anim="steady", speed=1.0):
    return _L("floor", color=color, intensity=intensity, anim=anim, speed=speed, x0=x0, x1=x1)


# stagelight.cpp Defaults(): the built-in stages' lights (fighter rim / normal-map lighting). A custom stage's own
# "lights" replace its base stage's, so a decoded stage without them was unlit (TheSplitScreenGuy 2026-12-10) - copied in here.
DEFAULT_LIGHTS = {
    0x00: [_L("key", -0.45, -1, -0.3, 0, "#dde4ee", 0.5), _F(-2000, 2000, "#e0b070", 0.4), _L("ambient", color="#c8d0dc", intensity=0.8)],
    0x01: [_L("key", -0.1, -0.15, -0.9, 0, "#ff8a3a", 1.0), _F(-2500, 2500, "#e07448", 0.3), _L("ambient", color="#b394c8", intensity=0.7)],
    0x0A: [_L("key", 0.35, -1, 0.1, 0, "#fff2d8", 0.6), _F(-2500, 2500, "#e6c08a", 0.45), _L("ambient", color="#bfd4ff", intensity=0.8)],
    0x09: [_L("key", -0.6, -0.9, -0.4, 0, "#9fb8ff", 0.45), _L("point", 65, 130, -0.6, 450, "#40e0ff", 1.0, "pulse", 0.6, 0),
           _L("point", 45, 160, -0.5, 200, "#ff3030", 0.9, "blink", 0.7, 0), _L("point", 85, 160, -0.5, 200, "#30ff60", 0.9, "blink", 0.7, 3.14),
           _L("ambient", color="#9aaee0", intensity=0.58)],
    0x05: [_F(-650, 800, "#3fe0d8", 0.9, "shimmer", 0.8), _L("key", 0.25, -1, 0, 0, "#bfe8d0", 0.35),
           _L("point", 150, 110, -0.8, 550, "#5a78ff", 0.6, "pulse", 0.4, 0), _L("ambient", color="#b8d8d0", intensity=0.72)],
    0x08: [_L("point", -630, 190, -0.5, 700, "#c8e6ff", 1.4, "pulse", 0.9, 0.0), _L("point", 630, 190, -0.5, 700, "#c8e6ff", 1.4, "pulse", 0.9, 1.7),
           _L("point", -205, 145, -0.4, 560, "#c8e6ff", 1.3, "pulse", 1.3, 0.6), _L("point", 205, 145, -0.4, 560, "#c8e6ff", 1.3, "pulse", 1.3, 2.3),
           _L("point", -337, 215, -0.2, 400, "#ff8c26", 1.0, "flicker", 1, 0.3), _L("point", 337, 215, -0.2, 400, "#ff8c26", 1.0, "flicker", 1, 1.1),
           _F(-1300, -330, "#4dff59", 0.9, "shimmer", 0.6), _F(270, 1300, "#4dff59", 0.9, "shimmer", 0.6), _L("ambient", color="#bfd1ff", intensity=0.7)],
    0x02: [_L("point", -470, 380, -0.6, 650, "#ff2a1a", 1.1, "pulse", 1.0472, 0), _L("point", 330, 300, -0.8, 550, "#cfe4ff", 0.8, "flicker", 0.6, 0),
           _L("key", 0.2, -1, -0.2, 0, "#9fb4d0", 0.35), _F(-2000, 2000, "#8090a8", 0.25), _L("ambient", color="#a8b0c0", intensity=0.72)],
    0x03: [_L("point", 310, 330, -0.8, 650, "#ff4fd0", 1.1, "pulse", 1.2, 0), _L("point", 680, 160, -0.4, 500, "#ffa040", 1.0, "flicker", 1.5, 0.7),
           _L("point", -560, 520, -0.8, 600, "#ffe070", 0.8, "pulse", 0.35, 1.3), _F(-2000, 2000, "#ffb060", 0.35), _L("ambient", color="#c8a8e0", intensity=0.75)],
    0x0C: [_L("point", 310, 330, -0.8, 650, "#ff60c0", 0.9, "pulse", 1.2, 0), _L("point", 680, 160, -0.4, 500, "#ffb070", 0.8, "flicker", 1.5, 0.7),
           _L("key", -0.3, -0.4, -0.8, 0, "#ff9ab8", 0.5), _F(-2000, 2000, "#e0a070", 0.3), _L("ambient", color="#d0a8d8", intensity=0.78)],
    0x04: [_L("key", 0.2, -0.5, -0.85, 0, "#e4f0d8", 0.55), _F(-2000, 2000, "#8fb080", 0.3, "shimmer", 0.5), _L("ambient", color="#b8c8b0", intensity=0.78)],
    0x0D: [_L("key", -0.25, -0.35, -0.9, 0, "#ffb0c8", 0.7), _F(-2000, 2000, "#e0b8c8", 0.3, "shimmer", 0.5), _L("ambient", color="#c8b0d0", intensity=0.78)],
    0x06: [_L("key", 0.5, -1, -0.2, 0, "#fff0d8", 0.6), _F(-2000, 2000, "#d8c8a8", 0.35), _L("ambient", color="#bcd0f0", intensity=0.8)],
    0x0F: [_L("key", 0.1, -1, -0.3, 0, "#d8e4f4", 0.45), _F(-2000, 2000, "#e8f0ff", 0.5), _L("ambient", color="#b4bed0", intensity=0.78)],
    0x07: [_L("point", 180, 520, -0.9, 900, "#b070ff", 0.9, "pulse", 0.25, 0), _L("point", 420, 480, -0.9, 700, "#60ffb0", 0.6, "pulse", 0.2, 2),
           _F(-2000, 2000, "#c8e0ff", 0.45), _L("ambient", color="#a8b4d8", intensity=0.75)],
    0x10: [_L("key", -0.3, -0.8, -0.5, 0, "#fff4e0", 0.5), _F(-2000, 2000, "#90c0e0", 0.35, "shimmer", 0.9), _L("ambient", color="#c0cce0", intensity=0.8)],
}

GENERIC_SPEC = {   # sid -> (drop, extra)
    # airship: storm clouds first (the game tints the sky planes #737182, the C14 cloud layer on), clear blue sky from
    # ~74 s (atmos.cpp weather note); the fog / background grey
    0x00: ((), {"gfx": {"kit": "storm"}, "bg": "#6e7480", "motion": "airship", "grow": [{"tex": 0xC1B, "zBelow": -50000, "k": 1.8, "centre": True}],
                # the storm: grey (bg) with the blue sky hidden, which fades in when the weather clears (C1B also
                # holds wooden panels, C14 the torn sails: only the far sky layer changes)
                "layer_tweaks": {"C1B sky": {"opacity": 0.0, "name": "Clear sky"}},
                "triggers": [{"name": "Sky clears", "when": "start", "value": 74, "effects": [
                    {"target": "layer", "layer": "Clear sky", "opacity": 1, "in": 6, "hold": -1}]}]}),
    0x09: ((), {"gfx": {"kit": "night"}, "motion": "airship", "grow": [{"tex": 0xFFFF, "zBelow": -70000, "k": 0.85, "x": 0, "y": -1881},
                                                 {"tex": 0xC12, "zBelow": -60000, "k": 0.85, "x": 0, "y": -1881},
                                                 {"tex": 0xC16, "zBelow": -85000, "k": 0.85, "x": 0, "y": -1881}]}),
    0x01: ((), {"gfx": {"kit": "sunset"}, "bg": "#d0743c", "gaps": _DESERT_GAPS, "ground": _DESERT_GROUND, "ignoreTexAlpha": True, **_DESERT_SKY}),
    0x0A: ((), {"gfx": {"kit": "sand"}, "bg": "#6f80ff", "gaps": _DESERT_GAPS, "ground": _DESERT_GROUND, "ignoreTexAlpha": True, **_DESERT_SKY}),
    # (the aurora (C19) keeps its shape when the camera zooms out: TheSplitScreenGuy 2026-12-10, "undo the stretching")
    0x07: ((), {"gfx": {"kit": "snow"}, "bg": "#12121c", "motion": "scenery", "aurora": {"tex": 0xC19, "blend": "SRC_A/ONE"},
                "grow": [{"tex": 0xFFFF, "zBelow": -30000, "k": 0.7, "x": -688, "y": -2109, "dark": "#12121c", "darkFrom": 6000, "darkTo": 26000}]}),
    0x10: ((), {"bg": "#7090c0", "motion": "scenery", "noHazeTex": ("C1A", "C15"), "alphaFade": {"C15": 24}}),   # (the river and its canyon shadow)
    0x08: ((), {"gfx": {"kit": "pools"}}),
    # factory: the gears (13 sections turning about their own axes, 0.4 .. 3 deg a frame, from the 2026-12-10 burst;
    # stagemotion.factory_motion: gears spin; pistons, lift and load keyed from logs\motion_02.csv)
    0x02: ((), {"motion": "factory"}),
    # (motion: stagemotion.carnival_motion - clown, beams, Ferris wheel, train, doors; logs for both recorded 2026-12-11)
    0x03: ((), {"bg": "#a84293", "motion": "carnival"}), 0x0C: ((), {"bg": "#a84293", "motion": "carnival"}),   # (the game's purple background colour, sampled)
    # training: the dome (C10) and floor (C11) have the PVR ignore-alpha bit: the floor is solid black between its lines
    # in the game (drawn with alpha, the dome's lower half showed through it; 2026-12-11 review)
    # the both-sides C10 mesh is a flat green grid at y 0, exactly the floor's height: the game draws the floor over
    # it; ours z-fought (green bits through the floor), so it sits 3 units under the floor
    0x0B: ((), {"ignoreTexAlpha": True, "objNudgeY": {"C10_one_zero_ia_2s.obj": -3},
                # a travelling light along the grid (not in the original: TheSplitScreenGuy 2026-12-11 "it would be cool"): front of the
                # floor to the back, then up the dome
                # (TheSplitScreenGuy 2026-12-12: "increase the time between pulses, and narrow the band": 4 s apart, sharpness 30)
                "pulseFlow": {"band": 50, "wave": 4000, "T": 4.0, "pow": 30, "opacity": 0.9, "parts": [
                    {"model": "C11_one_zero_ia_2s.obj", "image": "C11.png", "s": (0, 0, -1, 500), "name": "Floor"},
                    {"model": "C10_one_zero_ia.obj", "image": "C10.png", "s": (0, 1, 0, 3000), "name": "Dome"}]}}),
}


STAGES = {0x0E: cave_lava, 0x05: cave_water, 0x04: lambda: swamp(0x04), 0x0D: lambda: swamp(0x0D),
          0x06: lambda: clock_tower(0x06), 0x0F: lambda: clock_tower(0x0F)}

if __name__ == "__main__":
    import mvc2rom
    if len(sys.argv) > 1 and sys.argv[1] == "custom":   # stagescene.py custom 0E <out dir> "<name>"
        sid = int(sys.argv[2], 16)
        r = mvc2rom.Rom()
        sc = Scene(r.file(0x321 + 2 * sid))
        if os.path.exists(os.path.join(sys.argv[3], "stage.json")) and "--force" not in sys.argv:
            print("%s already has a stage.json (it may hold edits made in the editor): not overwritten (add --force)" % sys.argv[3])
            sys.exit(1)
        if sid in STAGES:
            spec = STAGES[sid]()
        else:
            drop, ex = GENERIC_SPEC.get(sid, ((), None))
            spec = generic(sid, drop, ex)
        secs, objs, trig = spec[:3]
        to_custom_stage(sc, r.file(0x322 + 2 * sid), sys.argv[3], sid, sys.argv[4], secs, objs, trig, spec[3] if len(spec) > 3 else None)
        sys.exit(0)
    sid = int(sys.argv[1], 16) if len(sys.argv) > 1 else 0x0E
    r = mvc2rom.Rom()
    sc = Scene(r.file(0x321 + 2 * sid))
    summary(sc)
    if len(sys.argv) > 2:
        export(sc, r.file(0x322 + 2 * sid), sys.argv[2], sid)
        print("exported to", sys.argv[2])

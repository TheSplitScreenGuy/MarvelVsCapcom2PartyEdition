"""Stage recipes (2026-12-17): the 17 decoded MvC2 stages without Capcom's pictures / models. A recipe says which bytes of
the player's own game_50.arc each picture and model point comes from; the installer (src\\installer\\rebuild.h) rebuilds the
stage folder from it. What the game's files can't give (our own pictures, recorded shapes, stage.json) is stored as is.

  stagerecipe.py make <stage folder> <out.recipe>   makes it, rebuilds it in memory and compares; exit code 1 if it differs
  stagerecipe.py all <custom folder> <out folder>   every decoded-* stage (unchanged ones are kept: <id>.key)
  stagerecipe.py check <stage folder> <rebuilt folder>   compares a folder the installer rebuilt with the original
  stagerecipe.py settle <stage folder> <model.obj,...>   rewrites these models (work on a COPY) as the recipe rebuilds them, so
                                                         that the rebuilt text is the very same (new files made of game shapes)

Never writes into the stage folder. docs\\stage-recipes.md has the findings.

File: "MVR1", u32 size unpacked, zlib stream of:
  u8 stage id, u32 crc32 of the scene file, u32 crc32 of the picture file (AFS 0x321 + 2n / 0x322 + 2n), u32 files, then each:
  u8 kind, u16 name length, name (UTF-8), and
   0 stored   u32 size, bytes
   1 picture  u32 offset in the picture file, u16 w, u16 h, u8 format (1 RGB565, 2 ARGB4444, else ARGB1555; all twiddled),
              u8 op (0 as is, 1 opaque, 2 rows a..b, 3 rows a..b upside down, 4 own alpha), u16 a, u16 b, op 4: alpha w x h
   2 model    u16 header length, header text, u32 points, u32 triangles, u16 matrices, u32 stored points, then
              i32 x points   offset in the scene file, as differences (-1 = the next stored point)
              u8 x points    matrix (0 = none), u8 x points: 1 = white instead of the file's colour
              f64 x 12 per matrix (row vectors, 4 x 3), f32 x 5 per stored point (x y z u v), u32 colour per stored point
              i32 x 3 per triangle, as differences
   5 model v2 (fix 5, 2026-12-20; 2 stays readable) u16 header length, header, u32 points, u32 triangles, u16 matrices,
              u32 stored points, u32 own colours, u16 base length, base model name (when points are copied from it), then
              i32 x points   offset in the scene file as differences (flag 16: the base model's point index; -1 stored)
              u8 x points matrix, u8 x points flags: 1 white, 2 own colour (the next of the own colours), 8 blended from
              the scene file's key shapes (the game's vertex animation table), 16 copied from the base model
              f64 x 12 per matrix, f32 x 5 + u32 colour per stored point, u32 per own colour
              if any flag 8: u32 offset of the key table in the scene file, u8 n, (u16 key, f64 weight) x n,
              u16 slot per keyed point (point = sum of weight x key[slot], then the matrix)
              i32 x 3 per triangle, as differences
              A base model comes before the models that copy from it.
   6 derived picture (fix 5): u32 size, then stagederive.py's record: u8 family, u32 n + parameters (the game textures
              it is made from are kind-1 records inside), u32 n + zlib(correction, h x w x 4, added mod 256; n = 0 none).
              Family 11 also reads a kind-5 model of the recipe (named in its parameters) as written; it comes first.
              (2026-12-24) 12 the desert's softened far ground, 13 a normal map made by the editor from a game texture,
              14 the softened ground, repeated in its picture (desert_fast.py).
   7 model v3 (2026-12-24: points in the middle of the game's triangles) u16 header length, header, u16 base length, base
              model name, u32 points, u32 triangles, u16 matrices, u32 stored points, u32 own colours, u32 mixed points,
              u8 last step (0 none, 1 points beyond z = a drawn in to it along the ray from c, 2 moved a units towards c),
              f64 a, cx, cy, cz, f64 du, dv (added to the uv of points of the scene file), then
              i32 x points offset / base point index as differences (-1 stored), u8 x points matrix, u8 x points flags
              (1 white, 2 own colour, 4 mixed, 16 from the base model), f64 x 12 per matrix, stored points and own colours
              as in kind 5, i32 x 2 per mixed point (its 2nd and 3rd source), f32 x 2 per mixed point (their weights; the
              first's = 1 - both), i32 x 3 per triangle as differences. Order: mix, matrix, last step.
   Comment lines a model's own header may have, for the recipe maker: "# place: <12 numbers>" = a matrix its copies were
   placed with (tried first, used as it is), "# base: <model>" = its points are copies of that model's.
A scene point: f32 x y z, u32 normal, u32 colour, u32 offset colour, f32 u v. OBJ text is written as stagescene.write_obj does.
"""
import collections, hashlib, json, os, struct, sys, zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import numpy as np
from PIL import Image
import stagederive   # (before mvc2rom, which puts its own folder first)
import mvc2rom
import stagescene as S


def refs(o, out):
    if isinstance(o, dict):
        for v in o.values(): refs(v, out)
    elif isinstance(o, list):
        for v in o: refs(v, out)
    elif isinstance(o, str) and o.lower().endswith((".png", ".obj", ".wav")):
        out.add(o)
    return out


def stage_files(d):
    """The files the stage needs (named in stage.json); a missing one stops the build."""
    js = json.load(open(os.path.join(d, "stage.json"), encoding="utf-8-sig"))
    have = {f.lower(): f for f in os.listdir(d)}
    out = []
    for f in sorted(refs(js, set())):
        if f.lower() not in have:
            print("  (named in stage.json but not there: %s)" % f)
            continue
        out.append(have[f.lower()])
    # (the selector's pictures, thumb*.png, are not stored: the installer draws them, src\\installer\\thumbinstall.h; 2026-12-19)
    return js, ["stage.json"] + sorted(set(out))


def load_obj(text):
    V, T, F = [], [], []
    for ln in text.split("\n"):
        w = ln.split()
        if not w: continue
        if w[0] == "v":
            a = [float(x) for x in w[1:7]]; V.append((a + [1, 1, 1])[:6] if len(a) == 3 else a)
        elif w[0] == "vt":
            T.append((float(w[1]), float(w[2])))
        elif w[0] == "f":
            q = [[int(i) if i else 0 for i in (x.split("/") + ["0"])[:2]] for x in w[1:]]
            for k in range(1, len(q) - 1): F.append((q[0], q[k], q[k + 1]))
    return V, T, F


def scene_points(sc):
    """Every distinct point of the scene file: [offset, x, y, z, colour, u, v, white]."""
    v = {}
    for s in sc.secs:
        if s["used"] != 1: continue
        for m in s["meshes"]:
            w = m["tex2"] != -3   # (float-normal points have no baked colour: drawn white)
            for st in m["strips"]:
                for q in st["verts"]:
                    v[(q[8], w)] = (q[8], q[0], q[1], q[2], 0xFFFFFF if w else q[4] & 0xFFFFFF, q[6], q[7], int(w))
    return np.array([v[k] for k in sorted(v)], float)


def affine(A, B):
    M, *_ = np.linalg.lstsq(np.hstack([A, np.ones((len(A), 1))]), B, rcond=None)
    return M


def similarity(a, b, flip):
    """The move / turn / scale (flip -1: mirrored) taking triangle a to b, as a 4 x 3 row-vector matrix."""
    def frame(t, f=1):
        e = t[1] - t[0]; n = np.cross(e, t[2] - t[0]); l = np.linalg.norm(e); nn = np.linalg.norm(n)
        if l < 1e-6 or nn < 1e-6: return None
        n = n / nn; e = e / l
        return np.array([e, np.cross(n, e), n * f]), l
    x, y = frame(a), frame(b, flip)
    if x is None or y is None: return None
    A = x[0].T @ y[0] * (y[1] / x[1])
    return np.vstack([A, b[0] - a[0] @ A])


TOL = lambda p: 0.02 + 4e-6 * np.abs(p).max(-1)


def key_tables(sd, sc):
    """Key shapes of vertex-animated sections in the scene file (fix 5, 2026-12-19). The game blends them itself: Carnival's
    clown (FUN_14064a840 / FUN_14064a4a0) lerps the section's vertices between two of the keys, table = {i32 n, i32 keys,
    i32 x n: word index of each vertex in the section, f32 x keys x n x 3}. -> {scene offset of a vertex: (table, slot)}"""
    out = {}
    for s in sc.secs:
        if s["used"] != 1: continue
        offs = sorted(set(q[8] for m in s["meshes"] for st in m["strips"] for q in st["verts"]))
        if len(offs) < 4: continue
        idx = [(o - s["off"]) // 4 for o in offs]
        pat = struct.pack("<3i", *idx[:3]); p = sd.find(pat)
        while p >= 8:
            n, nk = struct.unpack_from("<2i", sd, p - 8)
            if n == len(idx) and 0 < nk < 256 and p + 4 * n + nk * n * 12 <= len(sd):
                tab = np.frombuffer(sd, "<i4", n, p)
                if sorted(tab.tolist()) == idx:
                    at = {int(t): j for j, t in enumerate(tab)}
                    for o in offs: out[o] = (p - 8, at[(o - s["off"]) // 4])
                    break
            p = sd.find(pat, p + 1)
    return out


def key_shapes(sd, t):
    n, nk = struct.unpack_from("<2i", sd, t)
    return np.frombuffer(sd, "<f4", nk * n * 3, t + 8 + 4 * n).reshape(nk, n, 3).astype(float)


KTOL = lambda p: 0.049 + 4e-6 * np.abs(p).max(-1)   # (key-shape points: the clown was captured to 0.05; check allows 0.05)


def key_fit(P, slots, K, known=()):
    """The recorded points P (world) as a blend of the key shapes K (keys x n x 3, local) seen through one matrix:
    P ~ (sum_j w_j K_j[slot]) @ M -> (w, M), or None. slots: per point its candidate slots; known: matrices that fitted
    other shapes of the same model (tried first: the clown stands still, only its vertices move)."""
    nk, N = len(K), len(P)
    S = np.array([s[0] for s in slots])
    one = np.ones((N, 1))
    err = lambda B, M: np.abs(np.hstack([B, one]) @ M - P).max(1)

    def solve(M, use, S):
        L = (P[use] - M[3]) @ np.linalg.inv(M[:3])
        A = K[:, S[use]].reshape(nk, -1).T
        w, *_ = np.linalg.lstsq(np.vstack([A, 100 * np.ones((1, nk))]), np.concatenate([L.ravel(), [100]]), rcond=None)
        return np.where(np.abs(w) < 1e-7, 0.0, w)

    def pick(w, M):   # per point the slot that fits best
        out = S.copy()
        for i, s in enumerate(slots):
            if len(s) > 1:
                out[i] = s[int(np.argmin([np.abs(np.einsum("j,jc->c", w, K[:, q]) @ M[:3] + M[3] - P[i]).max() for q in s]))]
        return out
    starts = [(M, True) for M in known]
    j0 = min(range(nk), key=lambda j: np.median(err(K[j][S], affine(K[j][S], P))))
    starts.append((affine(K[j0][S], P), False))
    best = None
    for M, fixed in starts:
        if abs(np.linalg.det(M[:3])) < 1e-9: continue
        inl = err(K[j0][S], M) < (1e9 if fixed else 5); Sx = S
        for it in range(10):
            if inl.sum() < 6: break
            if not fixed: M = affine((K[j0][Sx] if it == 0 else B)[inl], P[inl])
            w = solve(M, inl, Sx); B = np.einsum("j,jpc->pc", w, K[:, Sx])
            if not fixed: M = affine(B[inl], P[inl])
            inl = err(B, M) < 1
            if it == 5: Sx = pick(w, M); B = np.einsum("j,jpc->pc", w, K[:, Sx])
        if inl.sum() < 6: continue
        k = int((err(B, M) < KTOL(P)).sum())
        if best is None or k > best[0]: best = (k, w, M)
        if k > 0.8 * N: break
    return None if best is None else best[1:]


def obj_index(path):
    """{(point, uv) rounded: index} of an OBJ, to find the points another model of the stage copies (fix 5)."""
    V, VT, F = load_obj(open(path, encoding="utf-8").read())
    out = {}
    for i, (v, t) in enumerate(zip(V, VT)): out.setdefault((round(v[0], 3), round(v[1], 3), round(v[2], 3), round(t[0], 4), round(t[1], 4)), i)
    return out


CAM = (0.0, 95.0, 812.0)   # (the game's camera: stagescene.py pulls far points in towards it, pulse bands stand 3 units nearer to it)


def head_marks(text):
    """The "# place:" matrices, the "# base:" model (or the model a pulse band is cut from) of an OBJ's header."""
    mats, base, pulse = [], None, False
    for l in text.split("\n"):
        if l[:1] != "#": break
        if l.startswith("# place:"): mats.append(np.array([float(x) for x in l[8:].split()]).reshape(4, 3))
        elif l.startswith("# base:"): base = l[7:].strip()
        elif l.startswith("# pulse band ") and " of " in l: base = l.split(" of ")[1].split(" ")[0]; pulse = True
    return mats, base, pulse


def rgb8(v): return (round(v[3] * 255) << 16) | (round(v[4] * 255) << 8) | round(v[5] * 255)


def last_step(p, post):
    kind, a, c = post
    if kind == 1 and p[2] < a:
        s = (c[2] - a) / (c[2] - p[2])
        return [c[0] + (p[0] - c[0]) * s, c[1] + (p[1] - c[1]) * s, c[2] + (p[2] - c[2]) * s]
    if kind == 2:
        d = [c[0] - p[0], c[1] - p[1], c[2] - p[2]]
        l = (d[0] * d[0] + d[1] * d[1] + d[2] * d[2]) ** 0.5
        if l > 0: return [p[0] + a * d[0] / l, p[1] + a * d[1] / l, p[2] + a * d[2] / l]
    return p


def sub_order(n):
    """(i, j) of a triangle cut n x n in the order stagescene.subdivide makes its points (= their order in the file)"""
    seen = []
    def P(i, j):
        if (i, j) not in seen: seen.append((i, j))
    for i in range(n):
        for j in range(n - i):
            P(i, j); P(i + 1, j); P(i, j + 1)
            if i + j < n - 1: P(i + 1, j); P(i + 1, j + 1); P(i, j + 1)
    return seen


def find_cut(P, VT, sc):
    """Points of game triangles cut 4 x 4 and drawn in to z -98000 (stagescene.py: the desert's sky): one (offsets, weights)
    a point, the uv shift; None if the file isn't made so."""
    od = sub_order(4); m = len(od)
    if not len(P): return None
    tris = [t for s in sc.secs if s["used"] == 1 for me in s["meshes"] for t in S.mesh_tris(me)]
    if not tris: return None
    X = np.array([[[v[0], v[1], v[2], v[6], 1 - v[7]] for v in t] for t in tris]); O = np.array([[v[8] for v in t] for t in tris])
    post = (1, -98000.0, CAM); w = np.array([[1 - i / 4 - j / 4, i / 4, j / 4] for i, j in od]); big = [od.index(q) for q in ((0, 0), (4, 0), (0, 4))]
    perms = [(0, 1, 2), (1, 2, 0), (2, 0, 1), (0, 2, 1), (2, 1, 0), (1, 0, 2)]
    X = np.concatenate([X[:, p] for p in perms]); O = np.concatenate([O[:, p] for p in perms])
    out, shift = [], None
    if len(P) % m: return find_cut_part(P, VT, X, O, od, post)
    for g in range(0, len(P), m):
        uv = VT[g:g + m][big]; d = uv[None] - X[:, :, 3:]; mid = d.mean(1)
        ok = np.abs(d - mid[:, None]).max((1, 2)) < 2.5e-5
        if shift is not None: ok &= np.abs(mid - shift).max(1) < 2.5e-5
        for k in np.nonzero(ok)[0]:
            Q = np.array([last_step(list(q), post) for q in w @ X[k, :, :3]])
            if (np.abs(Q - P[g:g + m]).max(1) < TOL(P[g:g + m])).all():
                if shift is None: shift = mid[k]
                out += [(tuple(int(o) for o in O[k]), (float(a[1]), float(a[2]))) for a in w]; break
        else: return find_cut_part(P, VT, X, O, od, post)
    T = {int(o): x for t, q in zip(O, X) for o, x in zip(t, q)}
    raw = np.array([sum(np.array([1 - a - b, a, b])[:, None] * np.array([T[o][3:] for o in os_])) for os_, (a, b) in out])
    d = (VT - raw).mean(0); d[np.abs(d) < 2e-6] = 0
    return out, d, post


def find_cut_part(P, VT, X, O, od, post):
    """find_cut for a file that kept only some of the 4 x 4 points (desert_fast.py: 2 x 2 where that is enough). The uv shift
    is a whole number of pictures or none."""
    k6 = len(X) // 6; X, O = X[:k6], O[:k6]   # (one corner order: every place of the 4 x 4 points is in it)
    W3 = np.array([[1 - i / 4 - j / 4, i / 4, j / 4] for i, j in od])
    L = np.einsum("qk,tkc->tqc", W3, X); Q = np.array([[last_step(list(q[:3]), post) for q in t] for t in L]); out = []; shift = None
    for p, u in zip(P, VT):
        near = np.abs(Q - p).max(2) < TOL(p); d = u - L[..., 3:]; r = np.round(d)
        ok = near & (np.abs(d - r).max(2) < 2.5e-5) & ((r == shift).all(2) if shift is not None else True)
        c = np.argwhere(ok)
        if not len(c): return None
        t, q = c[0]
        if shift is None: shift = r[t, q]
        out.append((tuple(int(o) for o in O[t]), (float(W3[q][1]), float(W3[q][2]))))
    return out, shift + 0.0, post


def model_record3(d, name, FV, sc, sd):
    """kind 7, or None when the file isn't one of these: copies of another model ("# base:"), pulse bands cut out of
    another model, triangles of the game cut into smaller ones."""
    text = open(os.path.join(d, name), encoding="utf-8").read(); mats, bname, pulse = head_marks(text)
    V, VT, F = load_obj(text); n = len(V)
    if not n or not (len(VT) == n and all(a == b for t in F for a, b in t)) or any(l[:1] not in "#vf" for l in text.split("\n") if l): return None
    P = np.array([v[:3] for v in V]); UV = np.array(VT); C = [rgb8(v) for v in V]
    src = [None] * n; mat = np.zeros(n, int); post = (0, 0.0, (0.0, 0.0, 0.0)); duv = np.zeros(2); fb = 0
    if bname:
        bp = os.path.join(d, bname)
        if not os.path.exists(bp): return None
        BV, BT, BF = load_obj(open(bp, encoding="utf-8").read()); X = np.array([v[:3] for v in BV]); XT = np.array(BT); XC = [rgb8(v) for v in BV]; fb = 16
    if bname and pulse:
        post = (2, 3.0, CAM); c = np.array(CAM); T = np.array([[a[0] - 1 for a in t] for t in BF])
        A, B, D = X[T[:, 0]], X[T[:, 1]], X[T[:, 2]]; e1, e2 = B - A, D - A; nn = np.cross(e1, e2); l2 = (nn ** 2).sum(1); good = l2 > 1e-6
        T, A, B, D, e1, e2, nn, l2 = (q[good] for q in (T, A, B, D, e1, e2, nn, l2))
        for i in range(n):
            r = P[i] - c; l = np.linalg.norm(r); q = c + r * ((l + 3) / l); h = q - A
            w1 = (np.cross(h, e2) * nn).sum(1) / l2; w2 = (np.cross(e1, h) * nn).sum(1) / l2; w0 = 1 - w1 - w2
            e = np.abs(h - w1[:, None] * e1 - w2[:, None] * e2).max(1) + 100 * np.maximum(0, -np.minimum(np.minimum(w0, w1), w2) - 1e-4)
            u = w0[:, None] * XT[T[:, 0]] + w1[:, None] * XT[T[:, 1]] + w2[:, None] * XT[T[:, 2]]; du = np.abs(u - UV[i]).max(1)
            k = int(np.argmin(e + 1000 * du))
            if e[k] < 0.03 and du[k] < 1e-3:
                # (the weights from place and uv together: the uv has more digits on small triangles)
                a = [k0 for k0 in (0, 1, 2)]; t = T[k]
                M = np.vstack([np.stack([e1[k], e2[k]], 1), 2000 * np.stack([XT[t[1]] - XT[t[0]], XT[t[2]] - XT[t[0]]], 1)])
                w, *_ = np.linalg.lstsq(M, np.concatenate([h[k], 2000 * (UV[i] - XT[t[0]])]), rcond=None)
                w = np.float32(w); src[i] = (tuple(int(o) for o in t[a]), (float(w[0]), float(w[1])))
    elif bname:
        idx = collections.defaultdict(list)
        for j, t in enumerate(BT): idx[(round(t[0], 5), round(t[1], 5))].append(j)
        for i in range(n):
            c = np.array(idx.get((round(VT[i][0], 5), round(VT[i][1], 5)), ()), int)
            for mi, M in enumerate(mats) if len(c) else ():
                e = np.abs(X[c] @ M[:3] + M[3] - P[i]).max(1); k = int(e.argmin())
                if e[k] < TOL(P[i]): src[i] = ((int(c[k]),), None); mat[i] = mi + 1; break
    else:
        r = find_cut(P, UV, sc)
        if not r: return None
        src, duv, post = r; mats = []
        X = {int(q[0]): q for q in FV}; XC = {o: struct.unpack_from("<I", sd, o + 16)[0] & 0xFFFFFF for o in X}
    lit = [i for i in range(n) if src[i] is None]
    if len(lit) * 2 > n: return None
    fl = np.zeros(n, int); own = []
    for i in range(n):
        if src[i] is None: continue
        os_, w = src[i]; fl[i] = fb | (4 if w else 0)
        col = mix_colour([XC[o] for o in os_], w) if w else XC[os_[0]]
        if col != C[i]:
            if C[i] == 0xFFFFFF: fl[i] |= 1
            else: fl[i] |= 2; own.append(C[i])
    mix = [s for s in src if s and s[1]]; head = "".join(l + "\n" for l in text.split("\n") if l[:1] == "#").encode(); bn = bname.encode() if bname else b""
    out = struct.pack("<H", len(head)) + head + struct.pack("<H", len(bn)) + bn + struct.pack("<IIHIII", n, len(F), len(mats), len(lit), len(own), len(mix))
    out += struct.pack("<B4d2d", post[0], post[1], *post[2], *duv)
    out += np.diff([s[0][0] if s else -1 for s in src], prepend=0).astype("<i4").tobytes() + mat.astype("u1").tobytes() + fl.astype("u1").tobytes()
    out += np.array(mats).astype("<f8").tobytes() + np.array([list(P[i]) + list(VT[i]) for i in lit]).astype("<f4").tobytes() + np.array([C[i] for i in lit]).astype("<u4").tobytes()
    out += np.array(own).astype("<u4").tobytes() + np.array([s[0][1:] for s in mix]).astype("<i4").tobytes() + np.array([s[1] for s in mix]).astype("<f4").tobytes()
    out += np.diff(np.array([[a[0] - 1 for a in t] for t in F], int).ravel(), prepend=0).astype("<i4").tobytes()
    return 7, out, dict(points=n, stored=len(lit), mixed=len(mix), copied=sum(1 for i in range(n) if fl[i] & 16 and not fl[i] & 4))


def mix_colour(c, w):
    a, b = w; o = 0
    for k in (16, 8, 0): o |= int((1 - a - b) * (c[0] >> k & 255) + a * (c[1] >> k & 255) + b * (c[2] >> k & 255) + 0.5) << k
    return o


def model_record(path, FV, by, keys=None, sd=None, base=None, force5=False):
    """kind 2, or kind 5 (fix 5): points of the file that keep their place but have their own colour, points blended
    from the game's key shapes, points copied from another model of the recipe (base = (name, obj_index(it)))."""
    text = open(path, encoding="utf-8").read()
    V, VT, F = load_obj(text)
    n = len(V)
    if not (len(VT) == n and all(a == b for t in F for a, b in t)) or any(l[:1] not in "#vf" for l in text.split("\n") if l):
        return None   # (another OBJ layout: stored as it is)
    P = np.array([v[:3] for v in V]).reshape(-1, 3)
    C = [(round(v[3] * 255) << 16) | (round(v[4] * 255) << 8) | round(v[5] * 255) for v in V]
    cand, pen = [], []
    for i in range(n):
        c, d0 = [], 0
        for d in (5, 3):
            c = [k for k in by[d].get((C[i], round(VT[i][0], d), round(VT[i][1], d)), ())
                 if abs(FV[k][5] - VT[i][0]) < 2e-5 and abs(1 - FV[k][6] - VT[i][1]) < 2e-5]
            if c: break
        if not c and "uv" in by:   # (fix 5: the file's point with another colour, e.g. drawn white)
            for d in (5, 3):
                c = [k for k in by["uv"][d].get((round(VT[i][0], d), round(VT[i][1], d)), ())
                     if abs(FV[k][5] - VT[i][0]) < 2e-5 and abs(1 - FV[k][6] - VT[i][1]) < 2e-5]
                if c: break
            d0 = 1
        cand.append(np.array(c, int)); pen.append(d0)
    bref = np.full(n, -1)
    if base:
        for i in range(n):
            j = base[1].get((round(V[i][0], 3), round(V[i][1], 3), round(V[i][2], 3), round(VT[i][0], 4), round(VT[i][1], 4)))
            if j is not None: bref[i] = j; cand[i] = np.array([], int)
    ref, mat, mats = np.full(n, -1), np.zeros(n, int), [np.vstack([np.eye(3), np.zeros(3)])]

    def claim(M, mi):
        k = 0
        for i in range(n):
            if ref[i] >= 0 or not len(cand[i]): continue
            e = np.abs(FV[cand[i], 1:4] @ M[:3] + M[3] - P[i]).max(1) + 1e-6 * pen[i]; b = int(e.argmin())
            if e[b] < TOL(P[i]): ref[i] = cand[i][b]; mat[i] = mi; k += 1
        return k
    claim(mats[0], 0)
    for M in head_marks(text)[0]:   # (the matrices the file itself names: exact, so the rebuilt text is too)
        if len(mats) < 255 and claim(M, len(mats)): mats.append(M)
    rng = np.random.default_rng(1)
    tri = np.array([[a[0] - 1 for a in t] for t in F], int).reshape(-1, 3)
    for _ in range(200):   # placed copies: find the matrix most leftover points share, take them, repeat
        L = np.array([t for t in tri if (ref[t] < 0).all() and all(len(cand[x]) for x in t)], int)
        if not len(L) or len(mats) > 250: break
        open_ = [i for i in range(n) if ref[i] < 0 and len(cand[i])]
        ci = np.concatenate([np.full(len(cand[i][:60]), i) for i in open_]); A = FV[np.concatenate([cand[i][:60] for i in open_]), 1:4]; B = P[ci]
        best = (0, None, None)
        for _ in range(60):
            t = L[rng.integers(len(L))]
            a = [cand[t[0]][rng.integers(len(cand[t[0]]))]]; a += [min(cand[x], key=lambda k: abs(k - a[0])) for x in t[1:]]
            for fl in (1, -1):
                M = similarity(FV[a, 1:4], P[t], fl)
                if M is None or not .01 < np.linalg.norm(M[0]) < 100: continue
                k = np.abs(A @ M[:3] + M[3] - B).max(1) < 2 + 1e-4 * np.abs(B).max(1); c = len(np.unique(ci[k]))
                if c > best[0]: best = (c, M, k)
        if best[0] < 3: break
        _, M, k = best
        for _ in range(4):
            M = affine(A[k], B[k]); e = np.abs(A @ M[:3] + M[3] - B).max(1)
            k = e < max(0.02, np.median(e[k]) * 3) + 4e-6 * np.abs(B).max(1)
            if k.sum() < 4: break
        got = claim(M, len(mats))
        if got: mats.append(M)
        if not got: break
    # (2026-12-24) a loose piece resized unevenly: one free matrix from its own points (which game point: the same uv,
    # near each other in the file)
    for whole in (True, False) if len(mats) < 250 and any(ref[i] < 0 and len(cand[i]) for i in range(n)) else ():
        par = list(range(n)); at = {}
        def root(a):
            while par[a] != a: par[a] = par[par[a]]; a = par[a]
            return a
        for i in range(n):   # (corners in one place belong together; second round: only the points still open)
            if whole or ref[i] < 0: par[root(i)] = root(at.setdefault(tuple(np.round(P[i], 1)), i))
        for q in tri:
            q = [int(x) for x in q if whole or ref[x] < 0]
            for x in q[1:]: par[root(x)] = root(q[0])
        left = collections.defaultdict(list)
        for i in range(n):
            if len(cand[i]) and (whole or ref[i] < 0): left[root(i)].append(i)
        for ps in left.values():
            if len(mats) > 250 or all(ref[i] >= 0 for i in ps): continue
            best = None
            for c0 in cand[ps[0]][:40]:
                pick = [min(cand[i], key=lambda k: abs(k - c0)) for i in ps]; A = FV[pick, 1:4]; M = affine(A, P[ps]); e = np.abs(A @ M[:3] + M[3] - P[ps]).max()
                if best is None or e < best[0]: best = (e, M, A)
            e, M, A = best; pts = np.unique(np.round(A, 2), axis=0)
            # (more points than such a matrix could fit by chance)
            if e < 0.02 and len(pts) >= np.linalg.matrix_rank(pts - pts.mean(0), 1.0) + 3 and claim(M, len(mats)): mats.append(M)
    # (fix 5) points of a vertex-animated section: a blend of the game's key shapes, through one matrix
    slot, kblock = np.full(n, -1), b""
    if keys:
        tabs = collections.defaultdict(list)
        for i in range(n):
            if ref[i] < 0:
                s = [keys[int(FV[k][0])] for k in cand[i] if int(FV[k][0]) in keys]
                if s: tabs[s[0][0]].append((i, s))
        if tabs:
            t, rows = max(tabs.items(), key=lambda q: len(q[1]))
            K = key_shapes(sd, t)
            if len(rows) >= 8 and len(mats) < 255:
                known = keys.setdefault(("matrices", t), [])
                fit = key_fit(P[[i for i, _ in rows]], [[q[1] for q in s if q[0] == t] for _, s in rows], K, known[-3:])
                if fit:
                    w, M = fit
                    if not any(np.abs(M - q).max() < 1e-6 for q in known): known.append(M)
                    mi, got = len(mats), 0
                    for i, s in rows:
                        best = None
                        for k in cand[i]:
                            q = keys.get(int(FV[k][0]))
                            if not q or q[0] != t: continue
                            loc = np.zeros(3)
                            for j in range(len(w)):
                                if w[j]: loc = loc + w[j] * K[j][q[1]]
                            e = np.abs(loc @ M[:3] + M[3] - P[i]).max() + 1e-6 * pen[i]
                            if best is None or e < best[0]: best = (e, k, q[1])
                        if best and best[0] < KTOL(P[i]): ref[i], mat[i], slot[i] = best[1], mi, best[2]; got += 1
                    if got:
                        mats.append(M)
                        nz = [j for j in range(len(w)) if w[j]]
                        kblock = struct.pack("<IB", t, len(nz)) + b"".join(struct.pack("<Hd", j, w[j]) for j in nz)
                        kblock += slot[slot >= 0].astype("<u2").tobytes()
    lit = np.nonzero((ref < 0) & (bref < 0))[0]
    off = np.where(bref >= 0, bref, np.where(ref < 0, -1, FV[np.maximum(ref, 0), 0])).astype("<i4")
    white = np.where(ref < 0, 0, FV[np.maximum(ref, 0), 7]).astype("u1")
    fcol = np.where(ref < 0, 0, FV[np.maximum(ref, 0), 4]).astype(int)
    if base:   # (a copied point keeps the colour of the model it comes from, unless white or its own)
        BC = base[2]
        for i in np.nonzero(bref >= 0)[0]: fcol[i] = BC[bref[i]]
    eff = np.where(white > 0, 0xFFFFFF, fcol)   # (the colour the point would get; a recording may have another)
    own = np.array([(ref[i] >= 0 or bref[i] >= 0) and eff[i] != C[i] for i in range(n)], bool)
    for i in np.nonzero(own)[0]:
        if C[i] == 0xFFFFFF: white[i], own[i] = 1, False
        else: white[i] = 0
    head = "".join(l + "\n" for l in text.split("\n") if l[:1] == "#").encode()
    pts = np.array([list(P[i]) + list(VT[i]) for i in lit]).astype("<f4").tobytes() + np.array([C[i] for i in lit]).astype("<u4").tobytes()
    tris = np.diff(tri.ravel(), prepend=0).astype("<i4").tobytes()
    M8 = np.array(mats[1:]).astype("<f8").tobytes() if len(mats) > 1 else b""
    st = dict(points=n, stored=len(lit), mats=mats[1:], keyed=int((slot >= 0).sum()), copied=int((bref >= 0).sum()))
    if not own.any() and not kblock and not base and not force5:
        out = struct.pack("<H", len(head)) + head + struct.pack("<IIHI", n, len(F), len(mats) - 1, len(lit))
        out += np.diff(off, prepend=0).astype("<i4").tobytes() + mat.astype("u1").tobytes() + white.tobytes()
        return 2, out + M8 + pts + tris, st
    flags = white.astype("u1") | (own.astype("u1") << 1) | ((slot >= 0).astype("u1") << 3) | ((bref >= 0).astype("u1") << 4)
    bn = base[0].encode() if base else b""
    out = struct.pack("<H", len(head)) + head + struct.pack("<IIHIIH", n, len(F), len(mats) - 1, len(lit), int(own.sum()), len(bn)) + bn
    out += np.diff(off, prepend=0).astype("<i4").tobytes() + mat.astype("u1").tobytes() + flags.tobytes() + M8 + pts
    out += np.array([C[i] for i in np.nonzero(own)[0]]).astype("<u4").tobytes() + kblock + tris
    return 5, out, st


def picture_record(a, texs):
    """The picture as a game picture + an op, or None."""
    def rec(t, op, x=0, y=0, more=b""):
        return struct.pack("<IHHBBHH", t["off"], t["w"], t["h"], t["fmt"] & 0xFF, op, x, y) + more
    for t, px in texs:
        if px.shape == a.shape:
            if (px == a).all(): return rec(t, 0)
            if (px[..., :3] == a[..., :3]).all():
                return rec(t, 1) if (a[..., 3] == 255).all() else rec(t, 4, more=a[..., 3].tobytes())
    h = a.shape[0]
    if h > 16:   # (tiny ones, e.g. an 8 x 8 white, match by chance)
        for t, px in texs:
            if px.shape[1] != a.shape[1]: continue
            for y in range(px.shape[0] - h + 1):
                for op, b in ((2, a), (3, a[::-1])):
                    if (px[y] == b[0]).all() and (px[y:y + h] == b).all(): return rec(t, op, y, y + h)
    return None


def rebuild(blob, sd, td):
    """The installer's job in Python (the reference for rebuild.h): {file name: bytes, or an RGBA array for a picture}."""
    assert blob[:4] == b"MVR1"
    raw = zlib.decompress(blob[8:]); assert len(raw) == struct.unpack_from("<I", blob, 4)[0]
    o = 0
    def get(f):
        nonlocal o
        v = struct.unpack_from("<" + f, raw, o); o += struct.calcsize("<" + f); return v
    def arr(t, n):
        nonlocal o
        v = np.frombuffer(raw, t, n, o); o += v.nbytes; return v
    _, c1, c2, nf = get("BIII"); assert c1 == zlib.crc32(sd) and c2 == zlib.crc32(td)
    out, built = {}, {}
    for _ in range(nf):
        kind, l = get("BH"); name = raw[o:o + l].decode(); o += l
        if kind == 0:
            l, = get("I"); out[name] = raw[o:o + l]; o += l
        elif kind == 1:
            off, w, h, fmt, op, y0, y1 = get("IHHBBHH")
            px = np.frombuffer(S.decode_texture(td, {"w": w, "h": h, "fmt": fmt, "off": off}), np.uint8).reshape(h, w, 4).copy()
            if op == 1: px[..., 3] = 255
            elif op in (2, 3): px = px[y0:y1][::1 if op == 2 else -1]
            elif op == 4: px[..., 3] = arr("u1", w * h).reshape(h, w)
            out[name] = px
        elif kind == 6:   # a picture made from the game's pictures (fix 5: stagederive.py)
            l, = get("I"); out[name] = stagederive.run(raw[o:o + l], td, S.decode_texture, out); o += l
        elif kind == 7:   # model with points in the middle of game triangles / copies of another model's (2026-12-24)
            l, = get("H"); ls = [raw[o:o + l].decode()]; o += l
            l, = get("H"); B = built[raw[o:o + l].decode()] if l else None; o += l
            n, nt, nm, nl, nc, nx = get("IIHIII"); pk, pa, *pc = get("B4d"); du, dv = get("2d"); post = (pk, pa, pc)
            off, mat, fl = np.cumsum(arr("<i4", n).astype(int)).tolist(), arr("u1", n).tolist(), arr("u1", n).tolist()
            M = arr("<f8", nm * 12).reshape(nm, 12).tolist(); L = arr("<f4", nl * 5).reshape(nl, 5).tolist(); LC = arr("<u4", nl).tolist()
            OC = arr("<u4", nc).tolist(); MO = arr("<i4", nx * 2).reshape(nx, 2).tolist(); MW = arr("<f4", nx * 2).reshape(nx, 2).tolist()
            F = np.cumsum(arr("<i4", nt * 3).astype(int)).reshape(nt, 3) + 1; k = kc = kx = 0; mine = []
            def point(q, base):
                if base: return B[q]
                x, y, z, _, c, _, u, v = struct.unpack_from("<3fIIIff", sd, q); return x, y, z, c & 0xFFFFFF, u + du, 1.0 - v + dv
            for i in range(n):
                if off[i] < 0: x, y, z, u, v = L[k]; c = LC[k]; k += 1
                else:
                    x, y, z, c, u, v = point(off[i], fl[i] & 16)
                    if fl[i] & 4:
                        q, r = point(MO[kx][0], fl[i] & 16), point(MO[kx][1], fl[i] & 16); b, e = MW[kx]; a = 1.0 - b - e; kx += 1
                        c = mix_colour([c, q[3], r[3]], (b, e))
                        x, y, z, u, v = (s * a + t * b + w * e for s, t, w in ((x, q[0], r[0]), (y, q[1], r[1]), (z, q[2], r[2]), (u, q[4], r[4]), (v, q[5], r[5])))
                    if mat[i]:
                        m = M[mat[i] - 1]; x, y, z = (x * m[j] + y * m[3 + j] + z * m[6 + j] + m[9 + j] for j in range(3))
                    x, y, z = last_step([x, y, z], post)
                    if fl[i] & 1: c = 0xFFFFFF
                    if fl[i] & 2: c = OC[kc]; kc += 1
                mine.append((x, y, z, c, u, v))
                ls.append("v %.3f %.3f %.3f %.4f %.4f %.4f\nvt %.5f %.5f\n" % (x, y, z, (c >> 16 & 255) / 255, (c >> 8 & 255) / 255, (c & 255) / 255, u, v))
            built[name] = mine
            ls += ["f %d/%d %d/%d %d/%d\n" % (a, a, b, b, c, c) for a, b, c in F.tolist()]
            out[name] = "".join(ls).encode()
        elif kind in (2, 5):   # 2 model; 5 model with own colours / key shapes / copied points (fix 5)
            l, = get("H"); ls = [raw[o:o + l].decode()]; o += l
            n, nt, nm, nl = get("IIHI")
            nc, bl = get("IH") if kind == 5 else (0, 0)
            bname = raw[o:o + bl].decode(); o += bl
            B = built[bname] if bl else None
            off, mat, fl = np.cumsum(arr("<i4", n).astype(int)), arr("u1", n), arr("u1", n)
            if kind == 2: fl = fl & 1
            M = arr("<f8", nm * 12).reshape(nm, 4, 3); L = arr("<f4", nl * 5).reshape(nl, 5); LC = arr("<u4", nl)
            OC = arr("<u4", nc); kc = 0; ks = 0
            if (fl & 8).any():
                kt, nz = get("IB"); KW = [get("Hd") for _ in range(nz)]
                KS = arr("<u2", int((fl & 8).astype(bool).sum()))
                kn, kk = struct.unpack_from("<2i", sd, kt)
                assert all(j < kk for j, _ in KW)
            F = np.cumsum(arr("<i4", nt * 3).astype(int)).reshape(nt, 3) + 1; k = 0; mine = []
            for i in range(n):
                if fl[i] & 16: x, y, z, c, u, v = B[off[i]]
                elif off[i] < 0: x, y, z, u, v = map(float, L[k]); c = int(LC[k]); k += 1
                else:
                    x, y, z, _, c, _, u, v = struct.unpack_from("<3fIIIff", sd, off[i]); v = 1.0 - v
                    if fl[i] & 8:
                        s = int(KS[ks]); ks += 1; assert s < kn
                        x = y = z = 0.0
                        for j, w in KW:
                            a, b, cc = struct.unpack_from("<3f", sd, kt + 8 + 4 * kn + (j * kn + s) * 12)
                            x += w * a; y += w * b; z += w * cc
                    if mat[i]: x, y, z = (float(q) for q in np.array([x, y, z]) @ M[mat[i] - 1][:3] + M[mat[i] - 1][3])
                if off[i] >= 0 or fl[i] & 16:
                    if fl[i] & 1: c = 0xFFFFFF
                    if fl[i] & 2: c = int(OC[kc]); kc += 1
                mine.append((x, y, z, c, u, v))
                ls.append("v %.3f %.3f %.3f %.4f %.4f %.4f\nvt %.5f %.5f\n" % (x, y, z, (c >> 16 & 255) / 255, (c >> 8 & 255) / 255, (c & 255) / 255, u, v))
            built[name] = mine
            ls += ["f %d/%d %d/%d %d/%d\n" % (a, a, b, b, c, c) for a, b, c in F.tolist()]
            out[name] = "".join(ls).encode()
    assert o == len(raw)
    return out


def differs(name, want, got):
    """Why `got` isn't the same file as `want` (bytes / RGBA arrays), or None. Models: points within 0.05 (far-off ones a
    little more: 5 millionths of their distance), colours within half a step."""
    if name.endswith(".png"):
        a, b = (x if isinstance(x, np.ndarray) else np.array(Image.open(__import__("io").BytesIO(x)).convert("RGBA")) for x in (want, got))
        return None if a.shape == b.shape and (a == b).all() else "picture differs"
    if not name.endswith(".obj") or want == got:
        return None if want == got else "differs"
    A, B = load_obj(want.decode()), load_obj(got.decode())
    if len(A[0]) != len(B[0]) or A[2] != B[2]: return "other points / triangles"
    a, b = np.array(A[0]), np.array(B[0])
    if not len(a): return None
    if (np.abs(a[:, :3] - b[:, :3]).max(1) > 0.05 + 5e-6 * np.abs(a[:, :3]).max(1)).any(): return "points off by %.3f" % np.abs(a[:, :3] - b[:, :3]).max()
    if np.abs(a[:, 3:] - b[:, 3:]).max() > 0.0021 or np.abs(np.array(A[1]) - np.array(B[1])).max() > 2e-5: return "colours / uv differ"
    return None


def make(d, out, settle=None):
    """settle: rewrite these models of d as the recipe rebuilds them (until nothing changes); no recipe is written."""
    js, files = stage_files(d)
    sid = js["base"]
    rom = mvc2rom.Rom(); sd, td = rom.file(0x321 + 2 * sid), rom.file(0x322 + 2 * sid)
    sc = S.Scene(sd); FV = scene_points(sc)
    texs = [(t, np.frombuffer(S.decode_texture(td, t), np.uint8).reshape(t["h"], t["w"], 4)) for t in sc.textures]
    by = {5: collections.defaultdict(list), 3: collections.defaultdict(list), "uv": {5: collections.defaultdict(list), 3: collections.defaultdict(list)}}
    for dd in (5, 3):
        for i, r in enumerate(FV):
            by[dd][(int(r[4]), round(r[5], dd), round(1 - r[6], dd))].append(i)
            by["uv"][dd][(round(r[5], dd), round(1 - r[6], dd))].append(i)
    keys = key_tables(sd, sc)
    body = struct.pack("<BIII", sid, zlib.crc32(sd), zlib.crc32(td), len(files)); st = collections.Counter(); src = {}
    recs = {}
    for f in files:
        if f.lower().endswith(".obj"):
            recs[f] = None; marks = head_marks(open(os.path.join(d, f), encoding="utf-8").read())
            if not marks[1]: recs[f] = model_record(os.path.join(d, f), FV, by, keys, sd)
            if marks[1] or recs[f] and recs[f][2]["stored"] > max(40, recs[f][2]["points"] // 2):
                recs[f] = model_record3(d, f, FV, sc, sd) or recs[f] or model_record(os.path.join(d, f), FV, by, keys, sd)
    # (fix 5) a model whose leftover points are all in another model of the stage (Carnival's hat lights = the clown's
    # points drawn white): its points are copied from that one as the installer rebuilt it
    idx, uses = {}, {}
    for f, r in recs.items():
        if r and r[0] == 7:
            g = head_marks(open(os.path.join(d, f), encoding="utf-8").read())[1]
            if g: uses[f] = g
    v3 = set(uses)
    for f, r in recs.items():
        if not r or not r[2]["stored"] or r[0] == 7: continue
        V, VT, _ = load_obj(open(os.path.join(d, f), encoding="utf-8").read())
        mine = [(round(v[0], 3), round(v[1], 3), round(v[2], 3), round(t[0], 4), round(t[1], 4)) for v, t in zip(V, VT)]
        best = None
        for g, q in sorted(recs.items()):
            if g == f or not q or q[2]["stored"] * 2 > q[2]["points"]: continue
            if g not in idx: idx[g] = obj_index(os.path.join(d, g))
            k = sum(m in idx[g] for m in mine)
            if k > 0.9 * len(mine) and (best is None or (k, -q[2]["stored"]) > best[0]): best = ((k, -q[2]["stored"]), g)
        if best:
            g = best[1]
            while g in uses and g != f: g = uses[g]
            if g != f: uses[f] = best[1]   # (no circles)
    depth = lambda f: 1 + depth(uses[f]) if f in uses else 0
    for f, g in uses.items():
        if f in v3: continue
        V, _, _ = load_obj(open(os.path.join(d, g), encoding="utf-8").read())
        BC = [(round(v[3] * 255) << 16) | (round(v[4] * 255) << 8) | round(v[5] * 255) for v in V]
        recs[f] = model_record(os.path.join(d, f), FV, by, keys, sd, base=(g, idx[g], BC))
    for g in set(uses.values()):
        if recs[g][0] not in (5, 7): recs[g] = model_record(os.path.join(d, g), FV, by, keys, sd, force5=True)
    need = {stagederive.USES_MODEL[f] for f in files if f in stagederive.USES_MODEL and stagederive.USES_MODEL[f] in recs}
    for g in need:   # (fix 5: a model a derived picture reads; kind 5, so the installer keeps its points)
        if recs[g] and recs[g][0] != 5: recs[g] = model_record(os.path.join(d, g), FV, by, keys, sd, force5=True)

    def model_files(g):
        """the rebuilt text of model g (and of the models it copies from), as rebuild() makes it"""
        chain = [g]
        while chain[-1] in uses: chain.append(uses[chain[-1]])
        mb = struct.pack("<BIII", sid, zlib.crc32(sd), zlib.crc32(td), len(chain))
        for f in reversed(chain): mb += struct.pack("<BH", recs[f][0], len(f.encode())) + f.encode() + recs[f][1]
        return rebuild(b"MVR1" + struct.pack("<I", len(mb)) + zlib.compress(mb, 1), sd, td)
    # (a copied model after the one it copies; a picture made from a model after that model)
    files = sorted(files, key=lambda f: (f in stagederive.USES_MODEL, depth(f) if f in recs else 0))
    for f in files:
        p = os.path.join(d, f); raw = src[f] = open(p, "rb").read(); rec = None; nm = f.encode()
        if f.lower().endswith(".png") and not f.lower().startswith("thumb"):
            a = np.array(Image.open(p).convert("RGBA"))
            r = picture_record(a, texs)
            if r: rec = (1, r); st["pictures from the game"] += 1
            else:
                mf = stagederive.USES_MODEL.get(f)
                q = stagederive.make(d, os.path.basename(os.path.normpath(d)), f, texs, a, td, S.decode_texture,
                                     model_files(mf) if mf in need else None)
                if q:   # (fix 5) made from the game's pictures as its script made it
                    rec = (6, struct.pack("<I", len(q[0])) + q[0]); st["pictures made from the game's"] += 1
                    if q[1] is not None: st["corrected pixels"] += int((q[1] != 0).any(-1).sum())
                else: st["own pictures"] += 1
        elif f.lower().endswith(".obj"):
            r = recs[f]
            if r:
                rec = (r[0], r[1]); st["models"] += 1
                for k, v in r[2].items():
                    if k != "mats": st[{"points": "points", "stored": "stored points", "keyed": "key-shape points", "copied": "copied points", "mixed": "mixed points"}[k]] += v
            else: st["models stored"] += 1
        kind, data = rec or (0, struct.pack("<I", len(raw)) + raw)
        body += struct.pack("<BH", kind, len(nm)) + nm + data
    blob = b"MVR1" + struct.pack("<I", len(body)) + zlib.compress(body, 9)
    got = rebuild(blob, sd, td)
    if settle is not None: return {f: got[f] for f in settle}, {f: recs[f][2].get("mats") for f in settle}
    bad = [(f, w) for f in files for w in [differs(f, src[f], got[f].replace(b"\n", b"\r\n") if b"\r\n" in src[f][:200] and f.endswith(".obj") else got[f])] if w]
    print("%-26s %6d KB -> %5d KB  %s" % (os.path.basename(d), sum(map(len, src.values())) // 1024, len(blob) // 1024, dict(st)), flush=True)
    if bad:
        print("  NOT the same after a rebuild:", bad[:10]); return False
    os.makedirs(os.path.dirname(os.path.abspath(out)), exist_ok=True)
    open(out, "wb").write(blob)
    return True


def settle(d, names):
    names = names.split(",")
    for it in range(6):
        got, mats = make(d, None, names); changed = 0
        for f in names:
            p = os.path.join(d, f); old = open(p, "rb").read().replace(b"\r\n", b"\n"); new = got[f]; w = differs(f, old, new)
            if w and w != "points off by 0.000": raise SystemExit("%s: %s" % (f, w))
            if mats[f] and new.count(b"\n# place:") < len(mats[f]):   # (the fitted matrices are kept in the file, so the next fit is the same one)
                new = b"\n".join(l for l in new.split(b"\n") if not l.startswith(b"# place:")); k = new.index(b"\n") + 1; new = new[:k] + "".join("# place: %s\n" % " ".join("%.10g" % x for x in M.ravel()) for M in mats[f]).encode() + new[k:]
            if new != old: open(p, "wb").write(new); changed += 1
        print("  settle: pass %d, %d of %d models rewritten" % (it + 1, changed, len(names)))
        if not changed: return True
    return False


def make_all(custom, out):
    here = os.path.dirname(os.path.abspath(__file__))   # (this script and the modules that make derived pictures)
    me = hashlib.sha1(b"".join(open(os.path.join(here, f), "rb").read() for f in ("stagerecipe.py", "stagederive.py", "pilport.py", "detmath.py"))).hexdigest(); ok = True
    for n in sorted(os.listdir(custom)):
        d = os.path.join(custom, n)
        if not n.startswith("decoded-") or not os.path.exists(os.path.join(d, "stage.json")): continue
        h = hashlib.sha1(me.encode())
        for f in stage_files(d)[1]: h.update(f.encode()); h.update(open(os.path.join(d, f), "rb").read())
        key, rp = os.path.join(out, n + ".key"), os.path.join(out, n + ".recipe")
        if os.path.exists(key) and os.path.exists(rp) and open(key).read() == h.hexdigest():
            print("%-26s unchanged" % n); continue
        if os.path.exists(rp): os.remove(rp)
        if make(d, rp): open(key, "w").write(h.hexdigest())
        else: ok = False
    return ok


def check(d, rebuilt):
    _, files = stage_files(d); bad = []
    for f in files:
        p = os.path.join(rebuilt, f)
        w = "missing" if not os.path.exists(p) else differs(f, open(os.path.join(d, f), "rb").read(), open(p, "rb").read())
        if w: bad.append((f, w))
    extra = sorted(set(os.listdir(rebuilt)) - set(files))
    same = sum(open(os.path.join(d, f), "rb").read() == open(os.path.join(rebuilt, f), "rb").read() for f in files if os.path.exists(os.path.join(rebuilt, f)))
    print("%-26s %3d files, %3d byte for byte, %s%s" % (os.path.basename(d), len(files), same, "all the same" if not bad else "DIFFERENT: %s" % bad[:8], "  extra: %s" % extra if extra else ""))
    return not bad


if __name__ == "__main__":
    a = sys.argv
    if len(a) != 4 or a[1] not in ("make", "all", "check", "settle"): sys.exit(__doc__)
    sys.exit(0 if {"make": make, "all": make_all, "check": check, "settle": settle}[a[1]](a[2], a[3]) else 1)

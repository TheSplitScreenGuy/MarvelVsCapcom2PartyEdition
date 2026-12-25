"""CPS2 recipes, third pass (2026-12-24, picture kind 6): "masked blocks". What the ROM matcher (cps2recipe.py analyse()) leaves over is
mostly the game's art partly hidden by something else, bent row by row, or drawn with colours only part of the picture has. Here
8 px rows holding leftovers are turned into pens with every palette known in the picture, in the stage, or found in the 68000
program (16 colour words holding the leftovers' colours), and looked up among all 8 px rows of the graphics ROM; the 8 x 8 block of
a hit (and its neighbours in the sprite sheet) may draw any of its pixels: a bit mask says which. Only leftover pixels that come
out exactly right are masked in, so nothing already right can break."""
import numpy as np
HIT = 24      # blocks tried per 8 px row (the same row can be in many tiles)


def row_index(G, path):
    """Every 8 px row of the graphics with 3 or more pens as a u32 (as stored: low nibble left) -> path_k.npy sorted, path_i.npy = unit * 8 + row."""
    u1 = G.reshape(-1, 8, 2, 4).transpose(0, 2, 1, 3).reshape(-1, 4); u2 = G.reshape(-1, 8, 4, 4).transpose(0, 2, 1, 3).reshape(-1, 4)
    k = np.concatenate([u1, u2]).copy().view("<u4").ravel(); i = np.arange(len(k), dtype=np.uint32); n = np.zeros(len(k), np.uint16)
    for s in range(0, 32, 4): n |= np.uint16(1) << ((k >> np.uint32(s)) & np.uint32(15)).astype(np.uint16)
    pc = np.zeros(65536, np.uint8)
    for b in range(16): pc += ((np.arange(65536) >> b) & 1).astype(np.uint8)
    ok = pc[n] >= 3; k, i = k[ok], i[ok]; o = np.argsort(k, kind="stable"); np.save(path + "_k.npy", k[o]); np.save(path + "_i.npy", i[o])

def label(left, d):
        """leftovers in boxes of d px, joined when they touch (also corner to corner) -> label per pixel, boxes"""
        h, w = left.shape; H, W = -(-h // d), -(-w // d); b = np.zeros((H * d, W * d), bool); b[:h, :w] = left; b = b.reshape(H, d, W, d).any((1, 3)); n = 0; L = np.zeros((H, W), np.int32); bx = []
        for y, x in np.argwhere(b).tolist():
            if L[y, x]: continue
            n += 1; L[y, x] = n; q = [(y, x)]; y0 = y1 = y; x0 = x1 = x
            while q:
                a, c = q.pop(); y0, y1, x0, x1 = min(y0, a), max(y1, a), min(x0, c), max(x1, c)
                for i in range(max(0, a - 1), min(H, a + 2)):
                    for j in range(max(0, c - 1), min(W, c + 2)):
                        if b[i, j] and not L[i, j]: L[i, j] = n; q.append((i, j))
            bx.append((slice(y0 * d, min(h, y1 * d + d)), slice(x0 * d, min(w, x1 * d + d))))
        return np.repeat(np.repeat(L, d, 0), d, 1)[:h, :w], bx


def words(ps):
    a = np.frombuffer(ps, np.uint8); return ((a[0::2].astype(np.uint16) << 8) | a[1::2]) & 0xFFF
class Tiles:
    def __init__(s, full, left, U, K, I, W):
        s.U = U; s.K = K; s.I = I; s.W = W; s.N1 = len(U) // 2; s.pals = []; s.tab = np.zeros((0, 16), np.uint32); s.out = []; s.memo = {}; s.h, s.w = full.shape
        s.full = np.pad(full, 16); s.left = np.pad(left & (full != 0), 16)     # (blocks may stick out)
    def pal(s, P):
        a = np.zeros(16, np.uint32)
        for k, v in P.items(): a[k & 15] = v
        a[15] = 0; return a
    def table(s):
        if len(s.tab) < len(s.pals): s.tab = np.concatenate([s.tab, np.stack([s.pal(p) for p in s.pals[len(s.tab):]])])
        return s.tab

    def px(s, uf):
        uf = np.asarray(uf, np.int64); t = np.asarray(s.U[uf >> 2]).reshape(-1, 8, 8); t = np.where((uf & 2 != 0)[:, None, None], t[:, ::-1], t); return np.where((uf & 1 != 0)[:, None, None], t[:, :, ::-1], t)
    def score(s, uf, x, y, L):
        """matches (n x 8 x 8 bool) of blocks at padded x, y with palettes L (n x 16)"""
        t = s.px(uf); yy = y[:, None, None] + np.arange(8)[None, :, None]; xx = x[:, None, None] + np.arange(8)[None, None, :]
        c = s.full[yy, xx]; col = np.take_along_axis(L[:, None, None, :].repeat(8, 1).repeat(8, 2), t[..., None].astype(np.int64), 3)[..., 0]
        return (t != 15) & (col == c) & (c != 0), s.left[yy, xx], (t != 15), c
    def take(s, uf, x, y, pi, mingain=3, minmatch=8):
        """candidates (padded x, y), best first, each on what is still left"""
        if not len(uf): return 0, []
        k = (x >= 0) & (y >= 0) & (x + 8 <= s.full.shape[1]) & (y + 8 <= s.full.shape[0]); uf, x, y, pi = uf[k], x[k], y[k], pi[k]
        PA = s.table(); tot = 0; done = []; gs = []; ms = []
        for i in range(0, len(uf), 20000):
            q = slice(i, i + 20000); m, l, vis, c = s.score(uf[q], x[q], y[q], PA[pi[q]]); gs.append((m & l).sum((1, 2))); ms.append(m.sum((1, 2)))
        g = np.concatenate(gs); mm = np.concatenate(ms); o = np.flatnonzero((g >= mingain) & (mm >= minmatch)); o = o[np.lexsort((-mm[o], -g[o]))]
        for i in range(0, len(o), 512):
            q = o[i:i + 512]; m, _, _, _ = s.score(uf[q], x[q], y[q], PA[pi[q]])
            for j, a in enumerate(q.tolist()):
                X, Y = int(x[a]), int(y[a]); z = s.left[Y:Y + 8, X:X + 8]; b = m[j] & z; n = int(b.sum())
                if n < mingain: continue
                s.out.append((int(uf[a]), X - 16, Y - 16, int(pi[a]), np.packbits(b).tobytes())); z &= ~b; tot += n; done.append((int(uf[a]), X, Y, int(pi[a])))
        return tot, done
    def neighbours(s, L, reach=1):
        """16 x 16 tiles next to known blocks (same sprite sheet: code +-1 / +-16) and their other quarters"""
        T = set()
        for uf, x, y, pi in L:
            u = uf >> 2; fl = uf & 3
            if u < s.N1: ry, rx = (u >> 1) & 1, u & 1; T.add((u >> 2, fl, x - 8 * ((1 - rx) if fl & 1 else rx), y - 8 * ((1 - ry) if fl & 2 else ry), pi))
        N = set()
        for t, fl, x, y, pi in T:
            for dy in range(-reach, reach + 1):
                for dx in range(-reach, reach + 1):
                    a = -dx if fl & 1 else dx; b = -dy if fl & 2 else dy
                    for c in {t + a + 16 * b, (t & ~15) + ((t + a) & 15) + 16 * b}: N.add((c, fl, x + 16 * dx, y + 16 * dy, pi))
        if not N: return [np.zeros(0, np.int64)] * 4
        N = np.array(list(N), np.int64); N = N[(N[:, 0] >= 0) & (N[:, 0] * 4 + 3 < s.N1)]; o = [[], [], [], []]
        for ry in (0, 1):
            for rx in (0, 1):
                fl = N[:, 1]; o[0].append((N[:, 0] * 4 + 2 * ry + rx) * 4 + fl); o[1].append(N[:, 2] + 8 * np.where(fl & 1, 1 - rx, rx)); o[2].append(N[:, 3] + 8 * np.where(fl & 2, 1 - ry, ry)); o[3].append(N[:, 4])
        o = [np.concatenate(a) for a in o]; k = (o[1] >= 0) & (o[2] >= 0) & (o[1] + 8 <= s.full.shape[1]) & (o[2] + 8 <= s.full.shape[0]); o = [a[k] for a in o]
        k = s.left[np.minimum(o[2][:, None, None] + np.arange(8)[:, None], s.full.shape[0] - 1), np.minimum(o[1][:, None, None] + np.arange(8), s.full.shape[1] - 1)].any((1, 2)); return [a[k] for a in o]
    def grow(s, L, rounds=8, **k):
        tot = 0
        for _ in range(rounds):
            n, L = s.take(*s.neighbours(L), **k); tot += n
            if n < 20: break
        return tot
    def search(s, pis, ys=None):
        """8 px rows holding leftovers, as pens of each palette, looked up in the graphics (one palette after the other)"""
        l = s.left; c = s.full; tot = 0; cs = np.pad(np.cumsum(l, 1), ((0, 0), (1, 0))); yy, xx = np.nonzero(cs[:, 8:] - cs[:, :-8] >= 2)
        if not len(yy): return 0
        win = c[yy[:, None], xx[:, None] + np.arange(8)]; uc, ci = np.unique(win, return_inverse=True); ci = ci.reshape(win.shape).astype(np.int32); todo = []
        for pi in pis:
            P = s.pal(s.pals[pi]); pen = np.full(len(uc), 255, np.uint8)
            for k in range(14, -1, -1):
                if P[k]: pen[uc == P[k]] = k
            if (pen < 15).sum() < 3: continue
            pen[uc == 0] = 15; ok = (pen < 16)[ci].all(1); n = int(ok.sum())
            if n > 3: todo.append((n, pi, pen))
        todo.sort(key=lambda e: -e[0]); gone = 0
        for _, pi, pen in todo:
            if 16 * gone > len(yy) or gone > 2000:      # (only the windows that still hold leftovers)
                k = np.take_along_axis(l[yy], xx[:, None] + np.arange(8), 1).sum(1) >= 2; yy, xx, ci = yy[k], xx[k], ci[k]; gone = 0
                if not len(yy): break
            k = np.flatnonzero((pen < 16)[ci].all(1))
            if not len(k): continue
            k = k[np.take_along_axis(l[yy[k]], xx[k][:, None] + np.arange(8), 1).sum(1) >= 2]     # (still left)
            if not len(k): continue
            w = pen[ci[k]]; q = (w < 15).sum(1) >= 3; k, w = k[q], w[q]; C_ = [[], [], []]
            for fl in (0, 1):
                v = (w[:, ::-1] if fl else w).astype(np.uint32); key = np.zeros(len(k), np.uint32)
                for j in range(8): key |= v[:, j] << np.uint32(4 * j)
                uk, ui = np.unique(key, return_inverse=True); a = np.searchsorted(s.K, uk); b = np.minimum(np.searchsorted(s.K, uk, "right") - a, HIT); a, b = a[ui], b[ui]
                for j in range(HIT):
                    q = np.flatnonzero(b > j)
                    if not len(q): break
                    e = np.asarray(s.I[a[q] + j]).astype(np.int64); u, r = e >> 3, e & 7
                    for f2 in (0, 2): C_[0].append(u * 4 + fl + f2); C_[1].append(xx[k[q]]); C_[2].append(yy[k[q]] - (7 - r if f2 else r))
            if not C_[0]: continue
            o = np.stack([np.concatenate(a) for a in C_], 1); o = np.unique((o[:, 0] << 32) | (o[:, 1] << 16) | o[:, 2] + 8)
            n, L = s.take(o >> 32, (o >> 16) & 0xFFFF, (o & 0xFFFF) - 8, np.full(len(o), pi)); n += s.grow(L) if n >= 12 else 0; tot += n; gone += n
        return tot
    def holds(s, w):
        """program words where one of the next 15 is the colour w (kept: neighbouring boxes ask for the same colours)"""
        if w not in s.memo:
            if len(s.memo) > 100: s.memo.clear()
            a = np.zeros(len(s.W) - 14, np.uint8)
            for j in np.flatnonzero(s.W == w).tolist(): a[max(0, j - 14):j + 1] = 1
            s.memo[w] = a
        return s.memo[w]

    def rom_palettes(s, d=16, mincol=4, most=200):
        """palettes of the program (16 words) that hold the leftovers' colours, box by box"""
        l = s.left[16:-16, 16:-16]; full = s.full[16:-16, 16:-16]; W = s.W; got = 0; new = []
        lab, bx = label(l, d); seen = set()
        sizes = np.bincount(lab[l], minlength=len(bx) + 1)[1:]
        for i in np.argsort(-sizes)[:150].tolist():
            b = bx[i]; m = (lab[b] == i + 1) & l[b]; n = int(m.sum())
            if n < 12: break
            uc, cn = np.unique(full[b][m], return_counts=True); alpha = int(np.bincount(uc >> 24, cn).argmax())
            for rep in range(3):
                q = [(int(k), int(v)) for v, k in zip(uc, cn) if v >> 24 == alpha and all((int(v) >> z & 255) % 17 == 0 for z in (0, 8, 16))]
                q.sort(reverse=True); q = q[:15]
                if len(q) < mincol: break
                ks = tuple(sorted(v for _, v in q))
                if ks in seen: break
                seen.add(ks); sc = np.zeros(len(W) - 14, np.uint8)
                for k, v in q:
                    w = (v >> 20 & 15) << 8 | (v >> 12 & 15) << 4 | (v >> 4 & 15); sc += s.holds(w)
                best = int(sc.max())
                if best < mincol: break
                a = np.flatnonzero(sc == best); a = a[np.argsort(a % 16 != 0, kind="stable")][:3]; cov = set()
                for j in a.tolist():
                    P = {k: alpha << 24 | (int(w) >> 8 & 15) * 17 << 16 | (int(w) >> 4 & 15) * 17 << 8 | (int(w) & 15) * 17 for k, w in enumerate(W[j:j + 15])}
                    if P not in s.pals: s.pals.append(P); new.append(len(s.pals) - 1)
                    cov |= set(P.values())
                k = np.array([int(v) not in cov for v in uc]); uc, cn = uc[k], cn[k]
            if len(new) > most: break
        return new


def palettes(r):
    """The colours analyse()'s parts of a picture use, as palettes {pen: colour} (pen 15 left out)."""
    out = []; seen = set()

    def add(P):
        P = {k: v for k, v in P.items() if k < 15 and v}; k = frozenset(P.items())
        if len(P) >= 3 and k not in seen: seen.add(k); out.append(P)
    for P in r["pals"]: add(P)
    for _, _, _, _, P in r["place"]:
        for a in sorted({k >> 4 for k in P}): add({k & 15: v for k, v in P.items() if k >> 4 == a})
    sets = {}
    for (si, li, pen), v in r["rp"].items(): sets.setdefault((si, li, pen >> 4), {})[pen & 15] = v
    for P in sets.values(): add(P)
    return whole(out)


def whole(pals):
    """Without the ones that are part of another."""
    ks = [frozenset(P.items()) for P in pals]; by = {}
    for i, k in enumerate(ks):
        for e in k: by.setdefault(e, set()).add(i)
    out = []
    for i, k in enumerate(ks):
        o = set.intersection(*(by[e] for e in k))
        if not any(j != i and (len(ks[j]) > len(k) or j < i) for j in o): out.append(pals[i])
    return out


def fill(r, stage_pals, U, K, I, W):
    """-> (blocks [(unit * 4 + flip, x, y, palette, mask)], palettes): masks are 8 bytes, a row each, MSB = left."""
    if int((r["left"] & (r["full"] != 0)).sum()) < 3: return [], []     # (colours under alpha 0 too)
    T = Tiles(r["full"], r["left"], U, K, I, W); T.pals = [{a: b for a, b in P.items() if a < 15} for P in r["pals"]]; n0 = len(T.pals)
    if n0: T.grow([(uf, x + 16, y + 16, pi) for uf, x, y, pi in r["tiles"]])
    T.pals += palettes(r); T.search(range(n0, len(T.pals)))
    al, an = np.unique(T.full[T.left] >> 24, return_counts=True); al = [int(v) for v, n in zip(al, an) if n >= 12][:6]   # (see-through copies: the same colours, another alpha)
    for more in (lambda: T.pals.extend({k: v & 0xFFFFFF | a_ << 24 for k, v in P.items()} for a_ in al for P in stage_pals), T.rom_palettes):
        if T.left.sum() < 12: break
        a = len(T.pals); more(); T.search(range(a, len(T.pals)))
    T.grow([(uf, x + 16, y + 16, pi) for uf, x, y, pi in r["tiles"]] + [(uf, x + 16, y + 16, pi) for uf, x, y, pi, _ in T.out], mingain=1, minmatch=5)   # (the small bits next to what was found)
    used = sorted({b[3] for b in T.out}); m = {p: i for i, p in enumerate(used)}
    return sorted(((u, x, y, m[p], k) for u, x, y, p, k in T.out), key=lambda b: (b[2], b[1], b[0])), [T.pals[p] for p in used]


def rows(r, grid, most=40):
    """What the masked blocks leave (mostly flat pieces): stretches of rows of the layers the picture already has, at their known
    places, with colours known for that layer. Adds to r["runs"] / r["rp"] (the format's layer rows) and clears r["left"]."""
    left = r["left"]; full = r["full"]; h, w = left.shape; vis = full != 0
    if int((left & vis).sum()) < 12: return
    O = {}; Ps = {}; S = {}
    for li, dy, dx, good, P in r["place"]: O[(li, dy, dx)] = O.get((li, dy, dx), 0) + int(good.sum()); Ps.setdefault(li, []).append(P)
    for (si, li, pen), v in r["rp"].items(): S.setdefault((si, li), {})[pen] = v
    for (si, li), P in sorted(S.items()): Ps.setdefault(li, []).append(P)
    nset = max([k[0] for k in r["rp"]], default=-1) + 1; mine = {}

    def table(P):
        l = np.zeros(65536, np.uint32); hv = np.zeros(65536, bool); k = np.array(list(P), np.int64); l[k] = np.array(list(P.values()), np.uint32); hv[k] = True; return l, hv
    for li, dy, dx in sorted(O, key=lambda k: -O[k])[:most]:
        g = grid(li); lh, lw = g.shape; yy, xx = np.nonzero(left & vis); k = (yy + dy >= 0) & (yy + dy < lh); yy, xx = yy[k], xx[k]
        if not len(yy): continue
        a = g[yy + dy, (xx + dx) % lw]; c = full[yy, xx]; hit = []; seen = set()
        for P in Ps[li]:
            if id(P) in seen: continue
            seen.add(id(P)); l, hv = table(P); n = int((hv[a] & (l[a] == c)).sum())
            if n >= 12: hit.append((n, P, l, hv))
        for _, P, l, hv in sorted(hit, key=lambda e: -e[0])[:12]:
            ys = np.unique(yy[left[yy, xx]]); X = (np.arange(w) + dx) % lw
            for y in ys.tolist():
                A = g[y + dy, X]; gain = hv[A] & (l[A] == full[y]) & left[y] & vis[y]
                if gain.sum() < 2: continue
                ok = (hv[A] & (l[A] == full[y])) | (A == 0xFFFF); ok = np.concatenate([[False], ok, [False]]); e = np.flatnonzero(ok[1:] != ok[:-1])
                for p, q in zip(e[0::2].tolist(), e[1::2].tolist()):
                    cut = [p] + [k for k in range(p + 1, q) if X[k] == 0] + [q]
                    for p1, q1 in zip(cut, cut[1:]):
                        z = np.flatnonzero(gain[p1:q1])
                        if len(z) < 2 or (A[p1:q1] != 0xFFFF).sum() < 5: continue
                        j = np.flatnonzero(np.diff(z) > 24)      # (not over long stretches that are right already)
                        for u, v in zip([int(z[0])] + z[j + 1].tolist(), z[j].tolist() + [int(z[-1])]):
                            u += p1; v += p1 + 1; pens = {int(k): int(l[k]) for k in np.unique(A[u:v]) if k != 0xFFFF}
                            for si, Q in mine.setdefault(li, []):
                                if all(Q.get(k_, v_) == v_ for k_, v_ in pens.items()): break
                            else: si, Q = nset, {}; nset += 1; mine[li].append((si, Q))
                            Q.update(pens); r["runs"].append((li, (y + dy) * lw + int(X[u]), u, y, v - u, si)); left[y, u:v] &= ~gain[u:v]
    for li, L in mine.items():
        for si, Q in L:
            for k, v in Q.items(): r["rp"][(si, li, k)] = v


def pairs(r, cells, least=200):
    """Cells of a sheet whose colours follow from other cells of the same picture (a cross fade: from the frame before and the frame
    after). cells: [(x, y, w, h)] in play order. -> [((x, y, w, h), (ax, ay), (bx, by), {(colour a, colour b): colour})], done after
    the leftovers; clears r["left"] there. Only from cells that aren't such a cell themselves."""
    full, left = r["full"], r["left"]; vis = full >> 24 != 0; out = []; used = set(); made = set(); n = len(cells)
    H, W = full.shape; cut = lambda a, c: a[c[1]:c[1] + c[3], c[0]:c[0] + c[2]]
    if n < 3 or any(c[0] + c[2] > W or c[1] + c[3] > H for c in cells) or len({c[2:] for c in cells}) > 1: return out
    cnt = [int((cut(left, c) & cut(vis, c)).sum()) for c in cells]
    for i in sorted(range(n), key=lambda i: -cnt[i]):
        a, b = (i - 1) % n, (i + 1) % n
        if cnt[i] < least or i in used or a in made or b in made or len({cells[i], cells[a], cells[b]}) < 3: continue
        A, B, O, m = cut(full, cells[a]), cut(full, cells[b]), cut(full, cells[i]), cut(left, cells[i]) & cut(vis, cells[i])
        k = A.astype(np.uint64) << np.uint64(32) | B.astype(np.uint64); k = np.where(O != 0, k, 0); u, inv = np.unique(k, return_inverse=True); inv = inv.reshape(k.shape); T = {}
        ks = np.unique(inv[m])
        for j in ks.tolist():
            v = np.unique(O[inv == j])
            if u[j] and len(v) == 1: T[(int(u[j]) >> 32, int(u[j]) & 0xFFFFFFFF)] = int(v[0])
        if not 3 <= len(T) <= 300: continue
        # (a pair must give the same colour everywhere in the cell, also where nothing is left over)
        k2 = A.astype(np.uint64) << np.uint64(32) | B.astype(np.uint64); done = np.zeros(m.shape, bool)
        for (p, q), v in list(T.items()):
            z = k2 == (np.uint64(p) << np.uint64(32) | np.uint64(q))
            if (O[z] != v).any(): del T[(p, q)]
            else: done |= z
        g = int((m & done).sum())
        if g < least or g < 8 * len(T): continue
        out.append((cells[i], cells[a][:2], cells[b][:2], T)); made.add(i); used |= {a, b}; cut(left, cells[i])[done] = False
    return out

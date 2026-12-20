"""Moving scenery of a built-in stage (2026-12-10): which file sections the game moves, and along what path.

Input: timed frame captures logs\\motion\\stage_XX_tNNN.csv (glaciertest.ps1 -Stage n -DumpAt 3 -DumpCount k
-DumpEvery s: one "sdump" every s seconds; NNN = seconds after the first). For each capture, each section's draw
matrices are fitted as in stagescene.placements (local -> world least squares, prims matched by texture + first local
vertex).

  python stagemotion.py XX            -> report: per section, its placements over time (moving ones marked)
  python stagemotion.py XX --json f   -> {section: [[t, [4x3 matrix rows]] ...]} for stagescene (keys)
"""
import glob, json, os, re, sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import stagescene as S  # noqa: E402


def section_mats(sc, sid, path):
    """{section index: [matrices]} of one capture (double buffers dropped as in placements)."""
    import numpy as np
    mats, prims = S.capture_models(sid, path)
    out, taken = {}, set()
    for s in sc.secs:
        if s["used"] != 1:
            continue
        found = set()
        for m in s["meshes"]:
            tex = 0xC10 + m["tex"] if m["tex"] < 0x40 else 0xFFFF
            for st in m["strips"]:
                v = st["verts"][0]
                found |= prims.get((tex, round(v[0], 1), round(v[1], 1), round(v[2], 1)), set())
        sig = tuple((m["tex"], len(m["strips"])) for m in s["meshes"])
        if found and (frozenset(found), sig) in taken:
            continue
        taken.add((frozenset(found), sig))
        if found:
            uniq = []
            for mn in sorted(found):
                X = mats[mn]
                if not any(np.abs(X - U).max() < 0.5 for U in uniq):
                    uniq.append(X)
            out[s["index"]] = uniq
    return out


def track(sid):
    import mvc2rom
    sc = S.Scene(mvc2rom.Rom().file(0x321 + 2 * sid))
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "logs", "motion")
    files = sorted(glob.glob(os.path.join(root, "stage_%02X_t*.csv" % sid)))
    series = {}
    for f in files:
        t = int(re.search(r"_t(\d+)\.csv$", f).group(1))
        for i, ms in section_mats(sc, sid, f).items():
            series.setdefault(i, []).append((t, [M.tolist() for M in ms]))
    return series, [int(re.search(r"_t(\d+)\.csv$", f).group(1)) for f in files]


def spins(sid, n=8):
    """From a burst (logs\\stage_XX_verts_bK.csv, K = consecutive frames): per section copy, the rotation from one
    frame to the next -> [(section, copy, world hub, local axis, degrees a frame)] (only turning ones)."""
    import mvc2rom, numpy as np
    sc = S.Scene(mvc2rom.Rom().file(0x321 + 2 * sid))
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "logs")
    fr = [section_mats(sc, sid, os.path.join(root, "stage_%02X_verts_b%d.csv" % (sid, k))) for k in range(n)]
    out = []
    for i in sorted(fr[0]):
        for c, M0 in enumerate(fr[0][i]):
            angs, axes = [], []
            for k in range(1, n):
                if i not in fr[k]:
                    break
                # the nearest copy by translation (several copies of one section)
                M1 = min(fr[k][i], key=lambda M: np.abs(M[3] - fr[k - 1][i][min(c, len(fr[k - 1][i]) - 1)][3]).sum())
                Mp = fr[k - 1][i][min(c, len(fr[k - 1][i]) - 1)]
                A0, A1 = Mp[:3], M1[:3]   # row-vector matrices: world = v @ A + t
                if abs(np.linalg.det(A0)) < 1e-6 or abs(np.linalg.det(A1)) < 1e-6:
                    break   # (a flat section: no full rotation from its vertices)
                Rl = A1 @ np.linalg.inv(A0)   # local frame change: v @ Rl @ A0 = v @ A1
                Rl = Rl / np.cbrt(np.linalg.det(Rl))
                ang = np.degrees(np.arccos(np.clip((np.trace(Rl) - 1) / 2, -1, 1)))
                w = np.array([Rl[1, 2] - Rl[2, 1], Rl[2, 0] - Rl[0, 2], Rl[0, 1] - Rl[1, 0]])
                angs.append(ang); axes.append(w / (np.linalg.norm(w) + 1e-9))
            if angs and np.median(angs) > 0.3:
                ax = np.mean(axes, axis=0)
                out.append((i, c, M0[3].round(0).tolist(), (ax / (np.linalg.norm(ax) + 1e-9)).round(3).tolist(), [round(a, 1) for a in angs]))
    return out


# ---- keyframes for stagescene (decoded stages with moving scenery) -----------------------------------------------
LOGS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "logs")
LAYER_Z = -0.01 * 250.0   # customstage LayerZ(depth -0.01): PoseMat's z = LayerZ + key z


def read_motion_log(sid):
    """logs\\motion_XX.csv (shadow.cpp LogMotion, every 2nd frame) -> [(frame, [(model, tex, verts, A 3x3, t 3)])]."""
    import csv, numpy as np
    out, cur, curf = [], None, None
    with open(os.path.join(LOGS, "motion_%02X.csv" % sid)) as f:
        for r in csv.DictReader(f):
            try:
                fr = int(r["frame"]); m = [float(r["m%d" % k]) for k in range(16)]
            except (ValueError, TypeError):
                continue
            if fr != curf:
                cur = []; out.append((fr, cur)); curf = fr
            M = np.array(m).reshape(4, 4)
            cur.append((int(r["model"]), r["tex"], int(r["verts"]), M[:3, :3], M[3, :3]))
    return out


def scenery_track(log):
    """Per logged frame the matrix most models share (the moving world of Glacier / River Raft) -> (frames, A[], t[])."""
    import numpy as np
    frames, As, ts = [], [], []
    for fr, rows in log:
        best = {}
        for _, _, _, A, t in rows:
            if np.allclose(A, np.eye(3), atol=1e-3) and np.abs(t).max() < 1e-3:
                continue
            key = tuple(np.round(np.concatenate([A.ravel(), t / 10]), 1))
            best.setdefault(key, [0, A, t])[0] += 1
        n, A, t = max(best.values(), key=lambda v: v[0])
        frames.append(fr); As.append(A); ts.append(t)
    return np.array(frames), np.array(As), np.array(ts)


def period(frames, As, ts, min_frames=1200):
    """The first frame count after which the track repeats (translation within 5 units, rotation within 0.2 %)."""
    import numpy as np
    for i in range(len(frames)):
        if frames[i] - frames[0] < min_frames:
            continue
        if np.linalg.norm(ts[i] - ts[0]) < 5 and np.abs(As[i] - As[0]).max() < 2e-3:
            return frames[i] - frames[0], i
    return None, None


def pose_of(A, t):
    """Row-vector matrix (world = v @ A + t) -> customstage pose (x, y, z, yaw, pitch, roll, scale), worldPose
    (R = Ry(yaw) Rx(pitch) Rz(roll), world = R v scale + (x, y, LayerZ + z))."""
    import numpy as np
    s = float(np.cbrt(np.linalg.det(A)))
    C = A.T / s
    pitch = np.degrees(np.arcsin(np.clip(-C[1, 2], -1, 1)))
    yaw = np.degrees(np.arctan2(C[0, 2], C[2, 2]))
    roll = np.degrees(np.arctan2(C[1, 0], C[1, 1]))
    return [float(t[0]), float(t[1]), float(t[2]) - LAYER_Z, float(yaw), float(pitch), float(roll), s]


def mat_of(p):
    """pose -> (C 3x3 column rotation x scale, translation) as the engine builds it."""
    import numpy as np
    y, x, z = np.radians(p[3]), np.radians(p[4]), np.radians(p[5])
    Ry = np.array([[np.cos(y), 0, np.sin(y)], [0, 1, 0], [-np.sin(y), 0, np.cos(y)]])
    Rx = np.array([[1, 0, 0], [0, np.cos(x), -np.sin(x)], [0, np.sin(x), np.cos(x)]])
    Rz = np.array([[np.cos(z), -np.sin(z), 0], [np.sin(z), np.cos(z), 0], [0, 0, 1]])
    return Ry @ Rx @ Rz * p[6], np.array([p[0], p[1], p[2] + LAYER_Z])


def unwrap(poses):
    import numpy as np
    P = np.array(poses, dtype=float)
    for c in (3, 4, 5):
        P[:, c] = np.degrees(np.unwrap(np.radians(P[:, c])))
    return P


def reduce_keys(times, P, As, ts, probes, tol=12.0, max_gap=3.0):
    # (tol 20: the log keeps 4 decimals of each matrix entry; with the course's origin ~50 000 units away that alone
    # is ~5 units of jitter)
    """Linear keys through the sampled poses, as few as keep the probe points (world, near the fighters) within tol
    units of where the game puts them -> indices of the kept samples."""
    import numpy as np
    n = len(times)
    # probe points in each sample's local space (where the true motion takes them: the probes themselves)
    true_local = [((probes - ts[i]) @ np.linalg.inv(As[i])) for i in range(n)]
    keep, a = [0], 0
    while a < n - 1:
        b = a + 1
        while b + 1 < n and times[b + 1] - times[a] <= max_gap:
            ok = True
            for j in range(a + 1, b + 1):
                f = (times[j] - times[a]) / (times[b + 1] - times[a])
                C, tt = mat_of(P[a] + (P[b + 1] - P[a]) * f)
                if np.abs(true_local[j] @ C.T + tt - probes).max() > tol:
                    ok = False
                    break
            if not ok:
                break
            b += 1
        keep.append(b)
        a = b
    return keep


def facing_split(tris, mats, cams):
    """Triangles (local) -> (one-sided turned to the camera, two-sided) over every sampled placement."""
    import numpy as np
    if not tris:
        return [], []
    V = np.array([[v[:3] for v in tri] for tri in tris], dtype=float)
    n = np.cross(V[:, 1] - V[:, 0], V[:, 2] - V[:, 0])
    ok = np.linalg.norm(n, axis=1) > 1e-6
    pos = np.ones(len(tris), bool); neg = np.ones(len(tris), bool)
    for A, t in mats:
        P0 = V[:, 0] @ A + t
        nw = n @ A   # (uniform scale + rotation: normals transform like points)
        for c in cams:
            d = np.einsum("ij,ij->i", nw, c - P0)
            pos &= d > 1.0; neg &= d < -1.0
    one, two = [], []
    for k, tri in enumerate(tris):
        if not ok[k]:
            continue
        if pos[k]:
            one.append(tri)
        elif neg[k]:
            one.append((tri[0], tri[2], tri[1]))
        else:
            two.append(tri)
    return one, two


def _cams():
    import numpy as np
    return [np.array((x, y, 812.0)) for x in (-1500.0, 0.0, 1500.0) for y in (0.0, 95.0, 600.0)]


def _probes():
    import numpy as np
    return np.array([(x, y, z) for x in (-2500.0, 0.0, 2500.0) for y in (0.0, 1500.0) for z in (-6000.0, -1500.0, 300.0)])


def keys_from(times, P, idx, ease="linear"):
    return [{"t": round(float(times[i]), 4), "x": round(P[i][0], 2), "y": round(P[i][1], 2), "z": round(P[i][2], 2),
             "yaw": round(P[i][3], 3), "pitch": round(P[i][4], 3), "roll": round(P[i][5], 3), "scale": round(P[i][6], 5),
             "ease": ease} for i in idx]


def scenery_motion(sc, sid, dump="t000"):
    """Glacier / River Raft: the sections that ride the moving world matrix -> (their indices, the other moving
    sections (left out), [layer specs]). Specs: {"tex", "blend", "tris" (local), "two", "fields"}."""
    import numpy as np
    log = read_motion_log(sid)
    frames, As, ts = scenery_track(log)
    per, ip = period(frames, As, ts)
    if not per:
        raise SystemExit("motion_%02X.csv: the course doesn't repeat within the log (log a longer run)" % sid)
    frames, As, ts = frames[:ip + 1], As[:ip + 1], ts[:ip + 1]
    times = (frames - frames[0]) / 60.0
    P = unwrap([pose_of(A, t) for A, t in zip(As, ts)])
    # the game's steps jitter frame to frame (~10-15 % of a step): smoothed over ~0.25 s around the lap (the last
    # sample = the first + the lap's unwrapped turn), and the keys fitted to that
    import numpy as np
    turn = P[-1] - P[0]
    body = P[:-1]
    w = 7
    ext = np.concatenate([body[-w:] - turn, body, body[:w] + turn])
    ker = np.ones(w) / w
    sm = np.array([np.convolve(ext[:, c], ker, mode="same") for c in range(7)]).T[w:-w]
    P = np.vstack([sm, sm[:1] + turn])
    As = np.array([mat_of(p)[0].T for p in P]); ts = np.array([mat_of(p)[1] for p in P])
    idx = reduce_keys(times, P, As, ts, _probes())
    print("  scenery path: %d frames a lap (%.1f s), %d samples -> %d keys" % (per, per / 60.0, len(times), len(idx)))
    # sections on it: in a timed dump, the ones drawn with the dominant matrix
    sm = section_mats(sc, sid, os.path.join(LOGS, "motion", "stage_%02X_%s.csv" % (sid, dump)))
    allm = [M for ms in sm.values() for M in ms]
    def same(X, Y):
        return np.abs(X[:3] - Y[:3]).max() < 2e-3 and np.abs(X[3] - Y[3]).max() < 5
    dom = max(allm, key=lambda X: sum(same(X, Y) for Y in allm))
    ride = {i for i, ms in sm.items() if any(same(M, dom) for M in ms)}
    series, _ = track(sid)
    others = {i for i, rows in series.items() if i not in ride and (len(rows) != len(series[min(ride)]) or len({tuple(np.round(np.array(ms[0])[3])) for _, ms in rows}) > 1)}
    bobbing = {i for i in others if len(series[i]) == len(series[min(ride)])}   # (drawn every time: own keys below)
    print("  sections on the path: %s; other moving ones left out: %s" % (sorted(ride), sorted(others)))
    samp = list(range(0, len(As), max(1, len(As) // 60)))
    mats = [(As[i], ts[i]) for i in samp]
    # the main capture's moving-world matrix: its vertex-animated prims (water) ride the path too (ride_specs)
    cm = section_mats(sc, sid, os.path.join(LOGS, "stage_%02X_verts.csv" % sid))
    call = [M for ms in cm.values() for M in ms]
    S.RIDE_MATRIX[0] = max(call, key=lambda X: sum(same(X, Y) for Y in call))
    _PATH.update({"mats": mats, "rest": P[0], "capture": S.RIDE_MATRIX[0]})
    specs, parent = [], "scenery"
    keys = keys_from(times, P, idx)
    loop = round(per / 60.0, 4)
    # (the last key = the lap's end: the same place as the first, angles unwrapped -> no turn back at the wrap)
    rest = P[0]
    for s in sc.secs:
        if s["index"] not in ride:
            continue
        for (tex, blend), tris in sorted(S.section_groups(sc, s, local_ok=True).items()):
            one, two = facing_split(tris, mats, _cams())
            for part, is_two in ((one, False), (two, True)):
                if not part:
                    continue
                f = {"worldPose": True}
                if not specs:
                    f.update({"id": parent, "keys": keys, "loop": loop})
                else:
                    f.update({"parent": parent, "x": round(rest[0], 2), "y": round(rest[1], 2), "z": round(rest[2], 2),
                              "yaw": round(rest[3], 3), "pitch": round(rest[4], 3), "roll": round(rest[5], 3), "scale": round(rest[6], 5)})
                specs.append({"tex": tex, "blend": blend, "tris": part, "two": is_two, "fields": f, "label": "s%02d" % s["index"]})
    # the other moving sections (Glacier's small floes bobbing by the platform): their own looping keys from the log,
    # one bob cycle (the autocorrelation peak of the height) as found by texture + vertex count near their dumped place
    for i in sorted(bobbing):
        sec = sc.secs[i]
        m0 = sec["meshes"][0]
        tn = "C%02X" % (0x10 + m0["tex"]) if m0["tex"] < 0x40 else "FFFF"
        nv = sum(len(st["verts"]) for st in m0["strips"])
        home = np.array(series[i][0][1][0])[3]
        samp = []
        for fr, rows in log:
            c = [(A, t) for (m, tex, n, A, t) in rows if tex == tn and n == nv and np.linalg.norm(t - home) < 400]
            if c:
                samp.append((fr,) + min(c, key=lambda q: np.linalg.norm(q[1] - home)))
        if len(samp) < 300:
            print("  section %d: not found in the log (left out)" % i)
            continue
        fr = np.array([s_[0] for s_ in samp]); y = np.array([s_[2][1] for s_ in samp]); y = y - y.mean()
        ac = np.correlate(y[:1500], y[:1500], "full")[len(y[:1500]) - 1:]
        lag = int(np.argmax(ac[30:900]) + 30)
        Pq = unwrap([pose_of(A, t) for (_, A, t) in samp[:lag + 1]])
        pk = list(range(0, lag, 4))
        keys = keys_from((fr[:lag + 1] - fr[0]) / 60.0, Pq, pk)
        end = dict(keys[0]); end["t"] = round((fr[lag] - fr[0]) / 60.0, 4); keys.append(end)
        f = {"worldPose": True, "keys": keys, "loop": end["t"]}
        for (tex, blend), tris in sorted(S.section_groups(sc, sec, local_ok=True).items()):
            specs.append({"tex": tex, "blend": blend, "tris": tris, "two": True, "fields": dict(f), "label": "s%02d bob" % i})
        print("  section %d: bobs, %.2f s a cycle, %d keys" % (i, end["t"], len(keys)))
    return ride, others, specs


_PATH = {}


def ride_specs(groups, parent="scenery"):
    """The capture's unmatched prims on the moving world (local coordinates: canyon pieces drawn as separate prims)
    -> layer specs that follow the path."""
    rest, mats, out = _PATH["rest"], _PATH["mats"], []
    for (tex, blend), tris in sorted(groups.items()):
        one, two = facing_split(tris, mats, _cams())
        for part, is_two in ((one, False), (two, True)):
            if part:
                f = {"worldPose": True, "parent": parent, "x": round(rest[0], 2), "y": round(rest[1], 2), "z": round(rest[2], 2),
                     "yaw": round(rest[3], 3), "pitch": round(rest[4], 3), "roll": round(rest[5], 3), "scale": round(rest[6], 5)}
                out.append({"tex": tex, "blend": blend, "tris": part, "two": is_two, "fields": f, "label": "capture"})
    print("  from the capture, on the path: %d triangles" % sum(len(t) for t in groups.values()))
    return out


def factory_motion(sc, sid):
    """Factory (2026-12-11, review list "a bunch of gears turn"): the gears that only turn (constant spins from the
    burst, as airship_motion) and the sections that travel, keyed from the motion log (logs\\motion_02.csv, 120 s):
      12 / 14  pistons (C17) pumping up and down, a 2.77 s cycle (the log's autocorrelation), turning as they go
      21       a lift (C12) going down ~2600 units and back up, ~30 s apart
      23       a load (C12) riding down and coming up at one of three other places each time
    21 / 23 repeat after ~89 s (frame 5362 = frame 0: both waiting at the top)."""
    import numpy as np
    used, specs = set(), []
    series, _ = track(sid)
    moving = {i for i, rows in series.items() if len({tuple(np.round(np.array(ms[0])[3])) for _, ms in rows}) > 3}
    sm0 = section_mats(sc, sid, os.path.join(LOGS, "stage_%02X_verts_b0.csv" % sid))
    for (i, c, hub, axis, angs) in spins(sid):
        if i in moving:
            continue
        step = float(np.median(angs)); M = sm0[i][c]; p = pose_of(M[:3], M[3])
        ax = int(np.argmax(np.abs(axis))); rate = step * 60.0 * (1 if axis[ax] > 0 else -1)
        f = {"worldPose": True, "x": round(p[0], 2), "y": round(p[1], 2), "z": round(p[2], 2), "yaw": round(p[3], 3),
             "pitch": round(p[4], 3), "roll": round(p[5], 3), "scale": round(p[6], 5), {0: "spinX", 1: "spin", 2: "spinZ"}[ax]: round(rate, 2)}
        for (tex, blend), tris in sorted(S.section_groups(sc, sc.secs[i], local_ok=True).items()):
            specs.append({"tex": tex, "blend": blend, "tris": tris, "two": True, "fields": dict(f), "label": "s%02d gear" % i, "section": i})
        used.add(i)
        print("  section %d: gear, %.1f deg/s about local %s" % (i, rate, "xyz"[ax]))
    log = read_motion_log(sid)
    for i, loop_fr in ((12, None), (14, None), (21, 5362), (23, 5362)):
        sec = sc.secs[i]
        tn = {("C%02X" % (0x10 + m["tex"]) if m["tex"] < 0x40 else "FFFF") for m in sec["meshes"]}
        nvs = {sum(len(st["verts"]) for st in m["strips"]) for m in sec["meshes"]} | ({18} if i == 12 else set())
        home = np.array(series[i][0][1][0])[3]
        samp = []
        for fr, rows in log:
            c = [(A, t) for (m, tex, n, A, t) in rows if tex in tn and n in nvs and np.abs(t).sum() > 1
                 and abs(t[0] - home[0]) < 1200 and abs(t[2] - home[2]) < 3500]
            if c:
                samp.append((fr,) + c[0])
        if len(samp) < 300:
            print("  section %d: not found in the motion log (left out)" % i); continue
        fr = np.array([s_[0] for s_ in samp])
        if loop_fr is None:   # one pump cycle: the autocorrelation peak of the height
            y = np.array([s_[2][1] for s_ in samp]); y = y - y.mean()
            ac = np.correlate(y[:1500], y[:1500], "full")[len(y[:1500]) - 1:]
            lag = int(np.argmax(ac[20:900]) + 20); n_end, step = lag, 2
        else:
            n_end, step = int(np.searchsorted(fr, loop_fr)), 8
        P = unwrap([pose_of(A, t) for (_, A, t) in samp[:n_end + 1]])
        keys = keys_from((fr[:n_end + 1] - fr[0]) / 60.0, P, list(range(0, n_end, step)))
        end = dict(keys[0]); end["t"] = round((fr[n_end] - fr[0]) / 60.0, 4)
        if loop_fr is None:   # (a pump cycle: the last key = the first, spin angles carried on)
            for q in ("yaw", "pitch", "roll"): end[q] = round(P[n_end][("x", "y", "z", "yaw", "pitch", "roll").index(q)], 3)
        keys.append(end)
        f = {"worldPose": True, "keys": keys, "loop": end["t"]}
        for (tex, blend), tris in sorted(S.section_groups(sc, sec, local_ok=True).items()):
            specs.append({"tex": tex, "blend": blend, "tris": tris, "two": True, "fields": dict(f), "label": "s%02d moving" % i, "section": i})
        used.add(i)
        print("  section %d: keyed from the log, %.2f s loop, %d keys" % (i, end["t"], len(keys)))
    return used, specs


def _log_track(log, tn, nvs, home, far=400):
    """[(frame, A, t)] of the logged model nearest `home` with texture tn and a vertex count in nvs."""
    import numpy as np
    out = []
    for fr, rows in log:
        c = [(A, t) for (m, tex, n, A, t) in rows if tex == tn and n in nvs and np.linalg.norm(t - home) < far]
        if c:
            A, t = min(c, key=lambda q: np.linalg.norm(q[1] - home))
            out.append((fr, A, t))
    return out


def _best_loop(tr, lo, hi):
    """The sample index in [lo, hi) frames whose matrix (and the next one's) is nearest the first -> index."""
    import numpy as np
    f0 = tr[0][0]
    best = None
    for j in range(1, len(tr) - 1):
        df = tr[j][0] - f0
        if not lo <= df < hi:
            continue
        e = (np.abs(tr[j][1] - tr[0][1]).sum() * 300 + np.abs(tr[j][2] - tr[0][2]).sum()
             + np.abs(tr[j + 1][1] - tr[1][1]).sum() * 300 + np.abs(tr[j + 1][2] - tr[1][2]).sum())
        if best is None or e < best[0]:
            best = (e, j)
    return best[1]


def _spin_of(A0, A1):
    """Row-vector matrices a time apart -> (local axis index, signed degrees between them)."""
    import numpy as np
    Rl = A1 @ np.linalg.inv(A0)
    Rl = Rl / np.cbrt(np.linalg.det(Rl))
    ang = np.degrees(np.arccos(np.clip((np.trace(Rl) - 1) / 2, -1, 1)))
    w = np.array([Rl[1, 2] - Rl[2, 1], Rl[2, 0] - Rl[0, 2], Rl[0, 1] - Rl[1, 0]])
    ax = int(np.argmax(np.abs(w)))
    return ax, ang * (1 if w[ax] > 0 else -1)


def burst_pose_specs(sid, d, tex, blend, origins, start, lo, hi, step=10, overlap=90, label="burst"):
    """Vertex-animated meshes (Carnival's clown) from a long frame burst in d (stage_XX_verts_bK.csv): the capture
    prims of `tex` drawn with one of `origins` (model matrix translations), as one model layer whose shapes blend
    through a loop of the burst from frame `start`; the loop length is the one in [lo, hi) frames whose shape is
    nearest the first; the last `overlap` frames cross-fade into the first ones (as aurora_specs)."""
    import numpy as np
    def near(o):
        return any(abs(o[0] - q[0]) + abs(o[1] - q[1]) + abs(o[2] - q[2]) < 3 for q in origins)
    cache = {}
    def frame(k):
        if k not in cache:
            cache[k] = [t for t, o in S.capture_prims(sid, tex, os.path.join(d, "stage_%02X_verts_b%d.csv" % (sid, k))) if near(o)]
        return cache[k]
    def pts(k):
        return np.array([[v[:3] for v in tri] for p in frame(k) for tri in p])
    shape = [len(p) for p in frame(start)]
    P0 = pts(start)
    best = None
    for L in range(lo, hi, 2):
        if start + L + overlap >= len(glob.glob(os.path.join(d, "*_b*.csv"))):
            break
        if [len(p) for p in frame(start + L)] != shape:
            continue
        e = float(np.abs(pts(start + L) - P0).mean())
        if best is None or e < best[0]:
            best = (e, L)
    L = best[1]
    L -= L % step
    base = [tri for p in frame(start) for tri in p]
    ids = [[v[8] for v in tri] for tri in base]
    poses = []
    for k in range(0, L, step):
        if [len(p) for p in frame(start + k)] != shape:
            raise SystemExit("%s: the meshes change shape at burst frame %d" % (label, start + k))
        P = pts(start + k)
        if k < overlap:
            w = k / overlap
            P = P * w + pts(start + k + L) * (1 - w)
        poses.append([tuple(tuple(P[a][b]) + tuple(base[a][b][3:8]) + (ids[a][b],) for b in range(3)) for a in range(len(base))])
    print("  %s: %d triangles, %d shapes, a %.2f s loop (shape error %.1f)" % (label, len(base), len(poses), L / 60.0, best[0]))
    return [{"tex": tex - 0xC10, "blend": blend, "tris": poses[0], "pose_tris": poses[1:], "two": True,
             "fields": {"poseMs": [round(step * 1000 / 60)], "poseBlend": True}, "label": label}]


CARNIVAL_CLOWN = [(-149, 647, -898), (-446, 53, -528), (350, 56, -934), (-150, 850, -900)]   # sections 1 3 5 30-33
CARNIVAL_BEAMS = [(2.9, 0, -46.6), (-26.8, 0, -40.5), (279.6, 0, -502.6), (-18.9, 0, -157.6)]   # sections 22-25
CAPTURE_SKIP_ORIGINS = []   # stagescene.placed_groups: capture prims drawn with these model origins are animated here


def carnival_motion(sc, sid):
    """Carnival 03 / Carnival (Dusk) 0C (2026-12-11, review list): from logs\\motion_XX.csv (120 s) and the long burst
    logs\\motion\\clown_XX (900 frames):
      clown + the figures by it (sections 1, 3, 5, 30-33, vertex-animated, C12): burst shapes, a ~10 s loop
      spotlight beams (22-25, triangles re-shaped each frame, sweeping): burst shapes from frame 288 (beams on), ~9 s
      Ferris wheel (9): a constant spin; its 12 cars (10) keyed round it, upright
      train (28) keyed round its track, its wheels (29) spin on it (parent)
      the two doors on the left (4, 6) swing open now and then, the turning sign (11): keyed over the whole log."""
    import numpy as np
    specs, used = [], set()
    log = read_motion_log(sid)
    series, _ = track(sid)
    lf = log[-1][0]
    def home(i, c=0):
        return np.array(series[i][0][1][c])[3]
    def tex_of(i):
        m0 = sc.secs[i]["meshes"][0]
        return "C%02X" % (0x10 + m0["tex"]) if m0["tex"] < 0x40 else "FFFF"
    def add(i, f, label):
        for (tex, blend), tris in sorted(S.section_groups(sc, sc.secs[i], local_ok=True).items()):
            specs.append({"tex": tex, "blend": blend, "tris": tris, "two": True, "fields": dict(f), "label": label, "section": i})
        used.add(i)
    def keyed(i, tr, j, step, label, fid=None):
        fr = np.array([q[0] for q in tr[:j + 1]])
        P = unwrap([pose_of(A, t) for (_, A, t) in tr[:j + 1]])
        idx = list(range(0, j, step))
        keys = keys_from((fr - fr[0]) / 60.0, P, idx)
        end = dict(keys[0]); end["t"] = round((fr[j] - fr[0]) / 60.0, 4)
        for n_, q in enumerate(("yaw", "pitch", "roll")):   # (whole turns carried on: no spin back at the wrap)
            end[q] = round(keys[0][q] + round((P[j][3 + n_] - P[0][3 + n_]) / 360.0) * 360.0, 3)
        keys.append(end)
        f = {"worldPose": True, "keys": keys, "loop": end["t"]}
        if fid:
            f["id"] = fid
        add(i, f, label)
        print("  section %d (%s): %d keys, a %.2f s loop" % (i, label, len(keys), end["t"]))
    # doors + sign: the whole log (a loop where they're back as at the start)
    for i, nvs in ((4, {36}), (6, {32}), (11, {45})):
        tr = _log_track(log, tex_of(i), nvs, home(i))
        j = _best_loop(tr, lf - 1800, lf + 1)
        # (changes only: a key where it moves, holds between)
        P = [pose_of(A, t) for (_, A, t) in tr]
        idx = [0] + [k for k in range(1, j) if max(abs(P[k][3 + a] - P[k - 1][3 + a]) for a in range(3)) > 0.05 or
                     max(abs(P[k + 1][3 + a] - P[k][3 + a]) for a in range(3)) > 0.05]
        fr = np.array([q[0] for q in tr[:j + 1]]); Pu = unwrap(P[:j + 1])
        keys = keys_from((fr - fr[0]) / 60.0, Pu, idx)
        end = dict(keys[0]); end["t"] = round((fr[j] - fr[0]) / 60.0, 4); keys.append(end)
        add(i, {"worldPose": True, "keys": keys, "loop": end["t"]}, "s%02d" % i)
        print("  section %d: %d keys, a %.2f s loop" % (i, len(keys), end["t"]))
    # Ferris wheel: a spin from the log (1 s apart), its pose at the log's start
    tr = _log_track(log, tex_of(9), {sum(len(st["verts"]) for st in sc.secs[9]["meshes"][0]["strips"])}, home(9))   # (684; Dusk 674)
    ax, deg = _spin_of(tr[0][1], tr[30][1])
    rate = deg * 60.0 / (tr[30][0] - tr[0][0])
    p = pose_of(tr[0][1], tr[0][2])
    add(9, {"worldPose": True, "x": round(p[0], 2), "y": round(p[1], 2), "z": round(p[2], 2), "yaw": round(p[3], 3),
            "pitch": round(p[4], 3), "roll": round(p[5], 3), "scale": round(p[6], 5), {0: "spinX", 1: "spin", 2: "spinZ"}[ax]: round(rate, 3)}, "s09 wheel")
    turn = 360.0 / abs(rate)
    print("  section 9: Ferris wheel, %.2f deg/s about local %s (%.1f s a turn)" % (rate, "xyz"[ax], turn))
    # its cars: 12 copies, followed by nearest place, keyed every 0.5 s over one turn
    cars = None
    for fr, rows in log:
        c = [t for (m, tex, n, A, t) in rows if tex == tex_of(10) and n == 32 and np.linalg.norm(t - home(10)) < 8000]
        if len(c) != 12:
            continue
        if cars is None:
            cars = [[(fr, t)] for t in c]; A10 = [A for (m, tex, n, A, t) in rows if tex == tex_of(10) and n == 32][0]
            continue
        for cr in cars:
            cr.append((fr, min(c, key=lambda q: np.linalg.norm(q - cr[-1][1]))))
    p10 = pose_of(A10, np.zeros(3))
    for ci, cr in enumerate(cars):
        f0 = cr[0][0]; keys = []
        for fr, t in cr:
            if fr - f0 > turn * 60:
                break
            if not keys or fr - f0 >= keys[-1]["t"] * 60 + 30:
                keys.append({"t": round((fr - f0) / 60.0, 4), "x": round(float(t[0]), 2), "y": round(float(t[1]), 2),
                             "z": round(float(t[2]) - LAYER_Z, 2), "yaw": round(p10[3], 3), "pitch": round(p10[4], 3),
                             "roll": round(p10[5], 3), "scale": round(p10[6], 5), "ease": "linear"})
        end = dict(keys[0]); end["t"] = round(turn, 4); keys.append(end)
        add(10, {"worldPose": True, "keys": keys, "loop": end["t"]}, "s10 car %d" % ci)
    print("  section 10: %d cars keyed round the wheel" % len(cars))
    # train + wheels
    tr = _log_track(log, tex_of(28), {189}, home(28), far=2000)
    j = _best_loop(tr, 600, 3000)
    keyed(28, tr, j, 4, "s28 train", fid="train")
    for wi, (m, tex, n, A, t) in enumerate([r for r in log[0][1] if r[1] == tex_of(29) and r[2] == 78]):
        tw = _log_track(log[:2], tex, {78}, t, far=75)
        # (the turn relative to the train: A_wheel = A_rel A_train)
        # the train speeds up and slows down: the wheels' mean rate over its lap
        tw = _log_track(log[:2], tex, {78}, t, far=75)
        tfr = {q[0]: q[1] for q in tr[:j + 1]}
        prev = t; tot = 0.0; ax = 0; seq = []
        for fr, rows in log:
            if fr not in tfr: continue
            c = [(A_, t_) for (m_, x_, n_, A_, t_) in rows if x_ == tex and n_ == 78 and np.linalg.norm(t_ - prev) < 75]
            if not c: break
            A_, prev = min(c, key=lambda q: np.linalg.norm(q[1] - prev))
            seq.append((fr, A_ @ np.linalg.inv(tfr[fr])))
        for (f1, R1), (f2, R2) in zip(seq, seq[1:]):
            ax, deg = _spin_of(R1, R2); tot += deg
        rate = tot * 60.0 / (seq[-1][0] - seq[0][0])
        p = pose_of(A, t)
        add(29, {"worldPose": True, "parent": "train", "x": round(p[0], 2), "y": round(p[1], 2), "z": round(p[2], 2),
                 "yaw": round(p[3], 3), "pitch": round(p[4], 3), "roll": round(p[5], 3), "scale": round(p[6], 5),
                 {0: "spinX", 1: "spin", 2: "spinZ"}[ax]: round(rate, 2)}, "s29 wheel %d" % wi)
        print("  section 29 wheel %d: %.1f deg/s about local %s, on the train" % (wi, rate, "xyz"[ax]))
    # clown + beams: burst shapes (their sections and capture prims left out of the still scene)
    d = os.path.join(LOGS, "motion", "clown_%02X" % sid)
    bl = {i: sorted(S.section_groups(sc, sc.secs[i], local_ok=True))[0][1] for i in (1, 22)}   # (their blend modes, from the file)
    specs += burst_pose_specs(sid, d, 0xC12, bl[1], CARNIVAL_CLOWN, 0, 560, 680, label="clown")
    specs += burst_pose_specs(sid, d, 0xC12, bl[22], CARNIVAL_BEAMS, 288, 480, 600, step=10, overlap=60, label="beams")
    used |= {1, 3, 5, 30, 31, 32, 33, 22, 23, 24, 25}
    CAPTURE_SKIP_ORIGINS[:] = CARNIVAL_CLOWN + CARNIVAL_BEAMS
    return used, specs


AIRSHIP_LEAD = {0x00: 8.1, 0x09: 9.0}
AIRSHIP_FLY_IN = {0x00}


def airship_motion(sc, sid):
    """Airship / Airship (Night): the rotors (constant spin about their own axis, from the burst) and the other ship
    circling (sections on a tracked matrix from the motion log; its propellers spin on it)."""
    import numpy as np
    specs, used = [], set()
    sp = spins(sid)
    sm0 = section_mats(sc, sid, os.path.join(LOGS, "stage_%02X_verts_b0.csv" % sid))
    series, _ = track(sid)
    moving = {i for i, rows in series.items() if len({tuple(np.round(np.array(ms[0])[3])) for _, ms in rows}) > 3}
    for (i, c, hub, axis, angs) in sp:
        if i in moving:
            continue   # (spins on the other ship: below)
        step = float(np.median(angs))
        M = sm0[i][c]
        p = pose_of(M[:3], M[3])
        ax = int(np.argmax(np.abs(axis)))
        rate = step * 60.0 * (1 if axis[ax] > 0 else -1)
        f = {"worldPose": True, "x": round(p[0], 2), "y": round(p[1], 2), "z": round(p[2], 2), "yaw": round(p[3], 3),
             "pitch": round(p[4], 3), "roll": round(p[5], 3), "scale": round(p[6], 5)}
        f[{0: "spinX", 1: "spin", 2: "spinZ"}[ax]] = round(rate, 2)
        for (tex, blend), tris in sorted(S.section_groups(sc, sc.secs[i], local_ok=True).items()):
            specs.append({"tex": tex, "blend": blend, "tris": tris, "two": True, "fields": dict(f), "label": "s%02d rotor %d" % (i, c), "section": i})
        used.add(i)
        print("  section %d copy %d: spins %.1f deg/s about local %s (pitch %.1f roll %.1f)" % (i, c, rate, "xyz"[ax], p[4], p[5]))
    # the other ship (Airship: circles the deck once, then climbs away before the sky clears): the sections drawn with
    # one moving matrix in the timed dumps, tracked through the motion log by its hull prim (most vertices)
    if not moving or not os.path.exists(os.path.join(LOGS, "motion_%02X.csv" % sid)):
        return used, specs
    log = read_motion_log(sid)
    t0dump = series[min(moving)][0][1][0]
    hull = [i for i in moving if np.abs(np.array(series[i][0][1][0]) - np.array(t0dump)).max() < 1e-2]
    props = sorted(moving - set(hull) - used)
    # the hull's log rows: the (texture, vertex count) of the largest group whose matrix travels farthest
    lo, hi = {}, {}
    for fr, rows in log:
        for m, tex, nv, A, t in rows:
            k = (tex, nv)
            lo[k] = np.minimum(lo.get(k, t), t); hi[k] = np.maximum(hi.get(k, t), t)
    far = [k for k in lo if (hi[k] - lo[k]).max() > 5000]
    htex, hnv = max(far, key=lambda k: k[1])
    samples = [(fr, A, t, rows) for fr, rows in log for (m, tex, nv, A, t) in rows if tex == htex and nv == hnv]
    frames = np.array([s[0] for s in samples]); times = (frames - frames[0]) / 60.0
    As = np.array([s[1] for s in samples]); ts = np.array([s[2] for s in samples])
    P = unwrap([pose_of(A, t) for A, t in zip(As, ts)])
    # (stops where it leaves: the last move; the log ends with it gone)
    last = len(P) - 1
    while last > 1 and np.abs(P[last][:3] - P[last - 1][:3]).max() < 0.5:
        last -= 1
    P, As, ts, times = P[:last + 1], As[:last + 1], ts[:last + 1], times[:last + 1]
    idx = sorted(set(list(range(0, len(P), 15)) + [len(P) - 1]))   # every ~0.5 s (a smooth, slow flight)
    # the log starts this long after the stage loaded: Airship's 2026-12-12 log 8.1 s (party.log "match on stage" ->
    # "motion log started"); Airship (Night)'s older one ~9 s (glaciertest: dump at 6 s, then the log)
    lead = AIRSHIP_LEAD.get(sid, 9.0)
    keys = keys_from(times + lead, P, idx)
    if sid in AIRSHIP_FLY_IN:
        # (2026-12-12 review: it "waits a couple of seconds before it moves" - the original is already moving when the
        # log starts: run the first second's motion backwards to the load instead of holding the first pose)
        k = min(30, len(P) - 1)
        v = (P[k][:3] - P[0][:3]) / max(1e-6, times[k] - times[0])
        p0 = P[0][:3] - v * lead
        keys.insert(0, dict(keys[0], t=0.0, x=round(float(p0[0]), 2), y=round(float(p0[1]), 2), z=round(float(p0[2]), 2)))
    else:
        keys.insert(0, dict(keys[0], t=0.0))
    print("  the other ship: %d logged frames -> %d keys, gone after %.0f s (sections %s, propellers %s)" % (len(P), len(idx), times[-1] + lead, hull, props))
    rest = P[0]
    restf = {"x": round(rest[0], 2), "y": round(rest[1], 2), "z": round(rest[2], 2), "yaw": round(rest[3], 3),
             "pitch": round(rest[4], 3), "roll": round(rest[5], 3), "scale": round(rest[6], 5)}
    first = True
    for i in sorted(hull):
        for (tex, blend), tris in sorted(S.section_groups(sc, sc.secs[i], local_ok=True).items()):
            f = {"worldPose": True, "once": True}
            if first:
                f.update({"id": "othership", "keys": keys}); first = False
            else:
                f.update(dict(restf, parent="othership"))
            specs.append({"tex": tex, "blend": blend, "tris": tris, "two": True, "fields": f, "label": "s%02d ship" % i})
        used.add(i)
    # its propellers: their place on the hull from the log's first frame (rows with their texture / size, nearest
    # the hull), spin from the burst
    sp = {(i, c): r for (i, c, hub, axis, angs) in spins(sid) for r in [(axis, angs)] if i in props}
    rows0 = log[0][1]
    for i in props:
        g = S.section_groups(sc, sc.secs[i], local_ok=True)
        nv = sum(len(st["verts"]) for st in sc.secs[i]["meshes"][0]["strips"])   # (the log counts the first mesh's)
        cands = [(A, t) for (m, tex, n, A, t) in rows0 if n == nv and np.linalg.norm(t - ts[0]) < 6000]
        for c, (A, t) in enumerate(cands[:2]):
            axis, angs = sp.get((i, c), sp.get((i, 0), ([0, 0, 1], [0])))
            ax = int(np.argmax(np.abs(axis)))
            rate = float(np.median(angs)) * 60.0 * (1 if axis[ax] > 0 else -1)
            p = pose_of(A, t)
            f = {"worldPose": True, "once": True, "parent": "othership", "x": round(p[0], 2), "y": round(p[1], 2), "z": round(p[2], 2),
                 "yaw": round(p[3], 3), "pitch": round(p[4], 3), "roll": round(p[5], 3), "scale": round(p[6], 5)}
            f[{0: "spinX", 1: "spin", 2: "spinZ"}[ax]] = round(rate, 2)
            for (tex, blend), tris in sorted(g.items()):
                specs.append({"tex": tex, "blend": blend, "tris": tris, "two": True, "fields": f, "label": "s%02d propeller %d" % (i, c)})
        print("  propeller section %d: %d placed on the ship" % (i, min(2, len(cands))))
        used.add(i)
    return used, specs


if __name__ == "__main__":
    if "--spin" in sys.argv:
        for r in spins(int(sys.argv[1], 16)):
            print("section %3d copy %d hub %s local axis %s deg/frame %s" % r)
        sys.exit()
    sid = int(sys.argv[1], 16)
    series, times = track(sid)
    if "--json" in sys.argv:
        json.dump({str(k): v for k, v in series.items()}, open(sys.argv[sys.argv.index("--json") + 1], "w"))
    print("captures at", times)
    for i in sorted(series):
        rows = series[i]
        pos = [[tuple(round(c) for c in M[3]) + tuple(round(c * 20) for c in M[0]) for M in ms] for _, ms in rows]
        moving = len({tuple(p) for p in pos}) > 1 or len(rows) != len(times)
        print("section %3d %s drawn in %d/%d" % (i, "MOVES " if moving else "static", len(rows), len(times)))
        if moving:
            for (t, ms), p in zip(rows, pos):
                print("   t %3d  %s" % (t, " ".join("(%d,%d,%d)" % q[:3] for q in p)))


def aurora_specs(sid, tex, blend, step=15, overlap=120):
    """The vertex-animated aurora (Glacier C19: the ribbons sway sideways, a mix of slow waves that doesn't repeat for
    a long time) -> one model layer per ribbon whose shapes ("poses", blended) loop the burst of consecutive frames in
    logs/motion/aurora_XX/ (shadow.cpp sburstN: stage_XX_verts_bK.csv): the last `overlap` frames cross-fade into the
    first ones so the loop has no jump; a shape every `step` frames."""
    import numpy as np
    d = os.path.join(LOGS, "motion", "aurora_%02X" % sid)
    n = len(glob.glob(os.path.join(d, "stage_%02X_verts_b*.csv" % sid)))
    if n < overlap + 4 * step:
        print("  aurora: no frame burst in %s (still capture used)" % d)
        return []
    frames = [S.capture_prims(sid, tex, os.path.join(d, "stage_%02X_verts_b%d.csv" % (sid, k))) for k in range(n)]
    shape = [len(t) for t, _ in frames[0]]
    if any([len(t) for t, _ in fr] != shape for fr in frames):
        print("  aurora: the ribbons change shape within the burst (still capture used)")
        return []
    L = n - overlap
    def pos(k, p):   # prim p's triangles' points at frame k (n x 3 x 3)
        return np.array([[v[:3] for v in tri] for tri in frames[k][p][0]])
    specs = []
    for p in range(len(shape)):
        poses = []
        for k in range(0, L, step):
            P = pos(k, p)
            if k < overlap:   # cross-fade from the frames after the loop's end into the loop's start
                w = k / overlap
                P = P * w + pos(k + L, p) * (1 - w)
            base = frames[k][p][0]
            poses.append([tuple(tuple(P[a][b]) + tuple(base[a][b][3:]) for b in range(3)) for a in range(len(base))])
        # (vertex ids as in the first frame, so every shape numbers its vertices alike)
        ids = [[v[8] for v in tri] for tri in frames[0][p][0]]
        poses = [[tuple(tri[b][:8] + (ids[a][b],) for b in range(3)) for a, tri in enumerate(ps)] for ps in poses]
        specs.append({"tex": tex - 0xC10, "blend": blend, "tris": poses[0], "pose_tris": poses[1:], "two": True,
                      "fields": {"poseMs": [round(step * 1000 / 60)], "poseBlend": True}, "label": "aurora %d" % p})
    print("  aurora: %d ribbons, %d shapes each, a %.2f s loop (burst %d frames)" % (len(shape), len(poses), L / 60.0, n))
    return specs

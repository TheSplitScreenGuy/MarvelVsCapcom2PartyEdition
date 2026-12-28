"""Appends the files to the installer exe, compressed (2026-12-17). The formats are described in src\\installer\\unpack.h.
  packfiles.py <exe> <list.tsv>     list: group <tab> path in the game folder <tab> file; group 255 = meta, the third field is its text
Results are kept in build\\packed (by the file's SHA-1), so only new or changed files cost time. Every result is unpacked
and compared here too (Python's own decoders); unpacktest.cpp does the same with the installer's."""
import sys, os, io, lzma, struct, zlib, hashlib, time, subprocess
from concurrent.futures import ProcessPoolExecutor
import numpy as np
from PIL import Image
Image.MAX_IMAGE_PIXELS = None
CACHE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "build", "packed")
VERSION = b"1"
LZ = [dict(id=lzma.FILTER_LZMA1, preset=9 | lzma.PRESET_EXTREME, lc=3, lp=0, pb=2, dict_size=1 << 26)]
def lz(b): return lzma.compress(b, format=lzma.FORMAT_RAW, filters=LZ)
def unlz(b): return lzma.decompress(b, format=lzma.FORMAT_RAW, filters=LZ)

def wav(d):
    """-> the smallest codec 2 stream, None = not plain 16-bit PCM"""
    if d[:4] != b"RIFF" or d[8:12] != b"WAVE": return None
    p, fmt, at = 12, None, None
    while p + 8 <= len(d):
        n, = struct.unpack_from("<I", d, p + 4)
        if d[p:p + 4] == b"fmt ": fmt = struct.unpack_from("<HHIIHH", d, p + 8)
        if d[p:p + 4] == b"data": at = p + 8; size = min(n, len(d) - at); break
        p += 8 + n + (n & 1)
    if not fmt or at is None or fmt[5] != 16 or fmt[1] not in (1, 2) or fmt[0] not in (1, 0xFFFE): return None
    ch = fmt[1]; fr = size // (2 * ch)
    if not fr: return None
    s = np.frombuffer(d, "<i2", fr * ch, at).reshape(fr, ch).astype(np.int32)
    best = None
    for side in ((0, 1) if ch == 2 else (0,)):
        e = s.copy()
        if side: e[:, 1] -= s[:, 0]
        for order in (0, 1, 2):
            if order: e = np.diff(e, axis=0, prepend=np.zeros((1, ch), np.int32))
            q = (e & 0xFFFF).astype(np.uint16).T
            b = lz(struct.pack("<IIBBBB", at, fr, ch, order, side, 0) + d[:at] + (q & 255).astype(np.uint8).tobytes() + (q >> 8).astype(np.uint8).tobytes() + d[at + fr * ch * 2:])
            if best is None or len(b) < len(best): best = b
    return best

FFMPEG = r"C:\Program Files\ShareX\ffmpeg.exe"
SONGQ = 8   # libvorbis quality (about 256 kbit/s)
def ff(args, d):
    r = subprocess.run([FFMPEG, "-v", "error", "-threads", "1"] + args, input=d, capture_output=True)
    if r.returncode: raise RuntimeError(r.stderr.decode(errors="replace"))
    return r.stdout
def song(d):
    """-> the codec 5 stream (unpack.h): Vorbis packets without their Ogg pages, None = not plain 16-bit PCM"""
    if d[:4] != b"RIFF" or d[8:12] != b"WAVE": return None
    p, fmt, at = 12, None, None
    while p + 8 <= len(d):
        n, = struct.unpack_from("<I", d, p + 4)
        if d[p:p + 4] == b"fmt ": fmt = struct.unpack_from("<HHIIHH", d, p + 8)
        if d[p:p + 4] == b"data": at = p + 8; size = min(n, len(d) - at); break
        p += 8 + n + (n & 1)
    if not fmt or at is None or fmt[5] != 16 or fmt[1] not in (1, 2) or fmt[0] not in (1, 0xFFFE): return None
    ch, rate = fmt[1], fmt[2]; fr = size // (2 * ch)
    if fr < rate: return None
    pcm = d[at:at + fr * ch * 2]; raw = ["-f", "s16le", "-ar", str(rate), "-ac", str(ch)]
    ogg = ff(raw + ["-i", "-", "-c:a", "libvorbis", "-q:a", str(SONGQ), "-f", "ogg", "-"], pcm)
    back = np.frombuffer(ff(["-f", "ogg", "-i", "-"] + raw + ["-"], ogg), "<i2"); src = np.frombuffer(pcm, "<i2")
    assert len(back) == len(src), "length %d -> %d" % (len(src), len(back))   # the whole song loops: it must stay as long as it was
    e = np.mean((back.astype(np.float32) - src) ** 2); snr = 10 * np.log10(max(1., np.mean(src.astype(np.float32) ** 2)) / max(e, 1e-9))
    assert snr > 8, "too different: %.1f dB" % snr
    packs, cur, p = [], b"", 0
    while p < len(ogg):
        assert ogg[p:p + 4] == b"OggS"; k = ogg[p + 26]; lace = ogg[p + 27:p + 27 + k]; q = p + 27 + k
        for l in lace:
            cur += ogg[q:q + l]; q += l
            if l < 255: packs.append(cur); cur = b""
        p = q
    head, tail = d[:at], d[at + len(pcm):]
    packs[1] = b"\x03vorbis" + bytes(8) + b"\x01"   # (the comments: not needed)
    return struct.pack("<IIBBHII", at, fr, ch, 0, 0, len(packs), len(tail)) + head + tail + struct.pack("<%dH" % len(packs), *map(len, packs)) + b"".join(packs)

# (2026-12-28) Blender's notes in a picture (render date, scene name, print resolution, crop position): nothing reads them, so they
# don't stop the packing any more (74 pictures, 107 MB, went in as they were) and don't ship either.
NOTES = (b"tEXt", b"pHYs", b"oFFs", b"eXIf")
def notes(d):
    p = 8
    while p + 8 <= len(d):
        if d[p + 4:p + 8] in NOTES: return True
        p += struct.unpack_from(">I", d, p)[0] + 12
    return False
def png(d):
    """-> (codec, WebP, CRC of the B G R A pixels), None = leave the file alone"""
    p = 8
    if d[:8] != b"\x89PNG\r\n\x1a\n": return None
    w, h, depth, kind = struct.unpack(">IIBB", d[16:26])
    if depth != 8 or kind not in (2, 6) or max(w, h) > 16383: return None
    while p + 8 <= len(d):
        n, = struct.unpack_from(">I", d, p)
        if d[p + 4:p + 8] not in (b"IHDR", b"IDAT", b"IEND") + NOTES: return None   # (colour chunks, a transparent colour ...)
        p += n + 12
    a = np.array(Image.open(io.BytesIO(d)).convert("RGBA")); best = None
    for m in (4, 6):
        o = io.BytesIO(); Image.fromarray(a).save(o, "WEBP", lossless=True, exact=True, quality=100, method=m); b = o.getvalue()
        if best is None or len(b) < len(best): best = b
    if best[12:16] != b"VP8L" or not (np.array(Image.open(io.BytesIO(best)).convert("RGBA")) == a).all(): return None
    return (3 if kind == 6 else 4), best, zlib.crc32(a[..., [2, 1, 0, 3]].tobytes())

def pack(path, music=False):
    """-> the name of its cache file: { u8 codec, u64 size of the file, u32 crc, data }"""
    d = open(path, "rb").read()
    kind = b"song%d" % SONGQ if music else b""
    if path.lower().endswith(".png") and notes(d): kind = b"notes"   # (its older cache file holds it unpacked)
    name = os.path.join(CACHE, hashlib.sha1(VERSION + kind + os.path.splitext(path)[1].lower().encode() + d).hexdigest())
    if os.path.exists(name): return name
    ext = os.path.splitext(path)[1].lower(); codec, best, crc = 0, d, zlib.crc32(d)
    s = song(d) if music and ext == ".wav" else None
    if s: codec, best, crc = 5, s, zlib.crc32(s)
    elif ext == ".png":
        r = png(d)
        if r and len(r[1]) < len(d): codec, best, crc = r
    else:
        b = lz(d)
        if len(b) < len(d) * .98: assert unlz(b)[:len(d)] == d, path; codec, best = 1, b
        b = wav(d) if ext == ".wav" else None
        if b and len(b) < len(best): codec, best = 2, b
    t = name + ".%d" % os.getpid()
    with open(t, "wb") as f: f.write(struct.pack("<BQI", codec, len(d), crc) + best)
    try: os.replace(t, name)
    except PermissionError:   # (2026-12-26) the same content under two names: another worker has just written this very file
        if not os.path.exists(name): raise
        os.remove(t)
    return name

def main(exe, lst):
    os.makedirs(CACHE, exist_ok=True); t = time.time()
    L = [l.rstrip("\r\n").split("\t") for l in open(lst, encoding="utf-8-sig") if l.strip()]
    files = sorted({q[2] for q in L if q[0] != "255"}, key=lambda p: -os.path.getsize(p))
    music = {q[2] for q in L if q[1].lower().startswith("party_music\\")}
    with ProcessPoolExecutor(max(1, (os.cpu_count() or 4) - 4)) as ex: got = dict(zip(files, ex.map(pack, files, [f in music for f in files])))
    st = {}
    with open(exe, "ab") as o:
        start = o.seek(0, 2)
        for g, rel, src in L:
            p = rel.encode(); head = struct.pack("<BH", int(g), len(p)) + p
            if g == "255": b = src.encode(); o.write(head + struct.pack("<QBQI", len(b), 0, len(b), zlib.crc32(b)) + b); continue
            b = open(got[src], "rb").read(); codec, size, crc = struct.unpack_from("<BQI", b)
            o.write(head + struct.pack("<QBQI", len(b) - 13, codec, size, crc) + b[13:])
            k = (os.path.splitext(rel)[1].lower(), codec); s = st.setdefault(k, [0, 0, 0]); s[0] += 1; s[1] += size; s[2] += len(b) - 13
        o.write(b"MVC2PTY2" + struct.pack("<Q", start))
    for k, s in sorted(st.items(), key=lambda q: -q[1][1]): print("  %-8s codec %d: %5d files, %7.1f -> %6.1f MB" % (*k, s[0], s[1] / 1e6, s[2] / 1e6))
    keep = {os.path.basename(v) for v in got.values()}
    if len(files) > 3000:   # (a full build) what no file needs any more
        for f in os.listdir(CACHE):
            if f not in keep: os.remove(os.path.join(CACHE, f))
    print("packed in %d s" % (time.time() - t))
if __name__ == "__main__": main(*sys.argv[1:3])

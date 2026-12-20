# CPS2 games of the collection (X-Men COTA first): ROM package access + tile graphics decoding (offline).
#   The collection keeps each game as arc\pc\game_NN.arc -> bin\<set> (zlib) = "IBIS" package:
#   u32 4 entries at +4, then {u32 offset, u32 size}: 0 = 68000 program, 1 = graphics, 2 = Z80, 3 = QSound.
#   cps2gfx.py sheet <set> <firstTile> [count] [layout]  -> dumps\cps2\<set>_sheet_<first>.png (grey levels)
import os, struct, sys, zlib
import numpy as np
from gamepath import game_dir, backup_dir   # finds the game through Steam (or MVC2_GAME)

GAME = (game_dir() + r"\nativeDX11x64\arc\pc")
HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
ARCS = {"xmcotau": "game_01.arc", "xmcotaj": "game_00.arc", "mshh": "game_11.arc", "mshj": "game_10.arc",
        "xmvsfu": "game_21.arc", "xmvsfj": "game_20.arc", "punisheru": "game_61.arc",
        "mshvsfu": "game_31.arc", "mshvsfj": "game_30.arc", "mvscu": "game_41.arc", "mvscj": "game_40.arc"}

def arc_entries(path):
    d = open(path, "rb").read()
    assert d[:4] == b"ARC\0"
    n = struct.unpack_from("<H", d, 6)[0]
    for i in range(n):
        b = 8 + i * 80
        name = d[b:b + 64].split(b"\0")[0].decode("ascii")
        typ, cs, ds, off = struct.unpack_from("<IIII", d, b + 64)
        yield name, d[off:off + cs]

def package(rom):
    cache = os.path.join(ROOT, "build", rom + ".bin")
    if not os.path.exists(cache):
        for name, z in arc_entries(os.path.join(GAME, ARCS[rom])):
            if name == "bin\\" + rom:
                os.makedirs(os.path.dirname(cache), exist_ok=True)
                open(cache, "wb").write(zlib.decompressobj().decompress(z))
    d = open(cache, "rb").read()
    assert d[:4] == b"IBIS"
    n = struct.unpack_from("<I", d, 4)[0]
    parts = [struct.unpack_from("<II", d, 8 + i * 8) for i in range(n)]
    return [d[o:o + s] for o, s in parts]

def write_png(path, rgba):   # rgba: H x W x 4 uint8
    h, w = rgba.shape[:2]
    raw = b"".join(b"\0" + rgba[y].tobytes() for y in range(h))
    def chunk(t, b): return struct.pack(">I", len(b)) + t + b + struct.pack(">I", zlib.crc32(t + b) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    open(path, "wb").write(png)

def chips(gfx, n=4, unit=2):
    """ROM chips stored one after another -> interleaved the way the board reads them (unit bytes per chip in turn)."""
    a = np.frombuffer(gfx, np.uint8).reshape(n, -1, unit)
    return a.transpose(1, 0, 2).tobytes()

def decode16(gfx, first, count, layout=0):
    """16x16 4bpp tiles, 128 bytes each -> count x 16 x 16 pen numbers.
    layout 0: row = 8 bytes; pixels 0-7 in bytes 0-3, 8-15 in bytes 4-7; byte k of a group = plane k; bit 7 = leftmost."""
    if layout in (4, 5):   # packed: 2 pixels per byte (4 = low nibble first, 5 = high nibble first)
        b = np.frombuffer(gfx, np.uint8, count * 128, first * 128).reshape(count, 16, 8)
        lo, hi = b & 15, b >> 4
        px = np.stack([lo, hi] if layout == 4 else [hi, lo], -1)
        return px.reshape(count, 16, 16)
    b = np.frombuffer(gfx, np.uint8, count * 128, first * 128).reshape(count, 16, 2, 4)   # tile, row, half, plane
    bits = np.unpackbits(b, axis=-1, bitorder="big" if layout in (0, 2) else "little")    # ..., plane*8 bits
    bits = bits.reshape(count, 16, 2, 4, 8)
    order = [0, 1, 2, 3] if layout in (0, 1) else [3, 2, 1, 0]
    pen = sum(bits[:, :, :, p, :].astype(np.uint8) << i for i, p in enumerate(order))     # tile,row,half,8
    return pen.reshape(count, 16, 16)

def sheet(tiles, cols=32):
    n = len(tiles); rows = (n + cols - 1) // cols
    img = np.zeros((rows * 17, cols * 17, 4), np.uint8); img[..., 3] = 255
    for i, t in enumerate(tiles):
        y, x = divmod(i, cols)
        g = (t * 17).astype(np.uint8)
        img[y * 17:y * 17 + 16, x * 17:x * 17 + 16, 0] = g
        img[y * 17:y * 17 + 16, x * 17:x * 17 + 16, 1] = g
        img[y * 17:y * 17 + 16, x * 17:x * 17 + 16, 2] = g
    return img

if __name__ == "__main__":
    if sys.argv[1] == "sheet":
        rom, first = sys.argv[2], int(sys.argv[3], 0)
        count = int(sys.argv[4], 0) if len(sys.argv) > 4 else 1024
        layout = int(sys.argv[5]) if len(sys.argv) > 5 else 0
        gfx = package(rom)[1]
        pre = sys.argv[6] if len(sys.argv) > 6 else ""
        if pre: n, u = map(int, pre.split("x")); gfx = chips(gfx, n, u)
        out = os.path.join(ROOT, "dumps", "cps2", f"{rom}_sheet_{first:X}_L{layout}{pre}.png")
        img = sheet(decode16(gfx, first, count, layout), 16 if count <= 64 else 32)
        if count <= 64: img = img.repeat(4, 0).repeat(4, 1)
        write_png(out, img)
        print(out)

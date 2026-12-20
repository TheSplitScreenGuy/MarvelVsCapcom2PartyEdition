# MvC2 ROM image access (offline, no game needed).
#   Extracts bin\mvsc2 from game_50.arc once (cached at build\mvsc2.bin) and reads AFS entries.
#   mvc2rom.py [arcPath]  -> prints the AFS entry table summary
import os, struct, sys, zlib
from gamepath import game_dir, backup_dir   # finds the game through Steam (or MVC2_GAME)

GAME = game_dir()
HERE = os.path.dirname(os.path.abspath(__file__))
CACHE = os.path.join(HERE, "..", "..", "build", "mvsc2.bin")

def find_arc():
    for root, _, files in os.walk(os.path.join(GAME, "nativeDX11x64")):
        if "game_50.arc" in files:
            return os.path.join(root, "game_50.arc")
    raise FileNotFoundError("game_50.arc not found under " + GAME)

def image(arc=None):
    if os.path.exists(CACHE):
        return open(CACHE, "rb").read()
    d = open(arc or find_arc(), "rb").read()
    assert d[:4] == b"ARC\0"
    n = struct.unpack_from("<H", d, 6)[0]
    for i in range(n):
        base = 8 + i * 80
        name = d[base:base + 64].split(b"\0")[0].decode("ascii")
        typ, cs, ds, off = struct.unpack_from("<IIII", d, base + 64)
        if name.endswith("mvsc2"):
            raw = zlib.decompressobj().decompress(d[off:off + cs])
            os.makedirs(os.path.dirname(CACHE), exist_ok=True)
            open(CACHE, "wb").write(raw)
            return raw
    raise KeyError("bin\\mvsc2 not in arc")

class Rom:
    def __init__(self, arc=None):
        self.d = image(arc)
        assert self.d[:4] == b"IBIS", self.d[:4]
        a = 0x40
        assert self.d[a:a + 3] == b"AFS"
        self.n = struct.unpack_from("<I", self.d, a + 4)[0]
        self.ents = [struct.unpack_from("<II", self.d, a + 8 + i * 8) for i in range(self.n)]
        self.afs = a

    def file(self, i):
        off, size = self.ents[i]
        return self.d[self.afs + off:self.afs + off + size]

if __name__ == "__main__":
    r = Rom(sys.argv[1] if len(sys.argv) > 1 else None)
    print("AFS entries", r.n)
    for i in (0xD1, 0x10C, 0x147, 0x182, 0x1BD):
        f = r.file(i)
        print(hex(i), len(f), f[:32].hex(" "))

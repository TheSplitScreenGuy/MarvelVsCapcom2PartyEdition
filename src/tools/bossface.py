# Abyss select-tile faces (TheSplitScreenGuy 2026-12-14: "use the winner art I gave u and crop their faces, leave abyss 1 as is"):
# a square box of the winner picture -> 64x64 "PART" RGBA (rows top-down), the grey backdrop replaced by the tiles'
# dark purple. Read by selui BossTex via artrep::BossTileFace.
#   python -I bossface.py <in.png> <out face.bin> <x0> <y0> <size> [preview.png]
import sys, struct
from collections import deque
from PIL import Image, ImageFilter

src = Image.open(sys.argv[1]).convert("RGB")
x0, y0, size = int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
w, h = src.size
px = src.load()

def backdrop(c):
    r, g, b = c
    return max(r, g, b) - min(r, g, b) < 28 and max(r, g, b) > 60

mask = bytearray(w * h)   # 1 = backdrop (flood from the picture's border, as bosswinner.py)
q = deque((x, y) for x in range(w) for y in (0, h - 1))
q.extend((x, y) for y in range(h) for x in (0, w - 1))
while q:
    x, y = q.popleft()
    i = y * w + x
    if mask[i] or not backdrop(px[x, y]):
        continue
    mask[i] = 1
    for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        nx, ny = x + dx, y + dy
        if 0 <= nx < w and 0 <= ny < h and not mask[ny * w + nx]:
            q.append((nx, ny))
alpha = Image.frombytes("L", (w, h), bytes(0 if m else 255 for m in mask)).filter(ImageFilter.MinFilter(3)).filter(ImageFilter.GaussianBlur(1.2))
fig = src.convert("RGBA")
fig.putalpha(alpha)
bg = Image.new("RGBA", (w, h), (0x20, 0x10, 0x20, 255))
bg.alpha_composite(fig)
tile = bg.crop((x0, y0, x0 + size, y0 + size)).resize((64, 64), Image.LANCZOS)
with open(sys.argv[2], "wb") as f:
    f.write(b"PART" + struct.pack("<HH", 64, 64) + tile.tobytes())
if len(sys.argv) > 6:
    tile.resize((256, 256), Image.NEAREST).save(sys.argv[6])
print("ok")

# Abyss default winner art (TheSplitScreenGuy 2026-12-14): picture -> 256x256 "PART" RGBA (rows top-down), the grey
# backdrop cut away by a flood fill from the border over low-saturation pixels. Also writes a preview PNG.
#   python -I bosswinner.py <in.png> <out winner.bin> [preview.png]
import sys, struct
from collections import deque
from PIL import Image, ImageFilter

src = Image.open(sys.argv[1]).convert("RGB")
w, h = src.size
px = src.load()

def backdrop(c):
    r, g, b = c
    return max(r, g, b) - min(r, g, b) < 28 and max(r, g, b) > 60

mask = bytearray(w * h)   # 1 = backdrop
q = deque()
for x in range(w):
    for y in (0, h - 1):
        q.append((x, y))
for y in range(h):
    for x in (0, w - 1):
        q.append((x, y))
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
# Art that already has a transparent background (e.g. abyss1_winner.png): its own alpha.
orig = Image.open(sys.argv[1])
if orig.mode in ("RGBA", "LA") and orig.getchannel("A").getextrema()[0] < 255:
    alpha = orig.getchannel("A")
img = src.convert("RGBA")
img.putalpha(alpha)
img = img.crop(img.getbbox())
# Fit inside 256x256 (feet at the bottom, centred).
s = min(256 / img.width, 256 / img.height)
img = img.resize((max(1, round(img.width * s)), max(1, round(img.height * s))), Image.LANCZOS)
out = Image.new("RGBA", (256, 256), (0, 0, 0, 0))
out.paste(img, ((256 - img.width) // 2, 256 - img.height), img)
with open(sys.argv[2], "wb") as f:
    f.write(b"PART" + struct.pack("<HH", 256, 256) + out.tobytes())
if len(sys.argv) > 3:
    bg = Image.new("RGBA", (256, 256), (40, 40, 90, 255))
    bg.alpha_composite(out)
    bg.save(sys.argv[3])
print("ok", img.size)

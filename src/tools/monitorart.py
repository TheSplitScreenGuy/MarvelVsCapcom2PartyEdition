# Screen 2 placeholder pictures for Simultaneous on 2 monitors (monitors.cpp shows them on the second monitor
# until the split runs). Writes src\monitor\screen2_2.png (2 matches) and screen2_3.png (3 matches), 1920x1080.
import math, os, random
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
OUT = os.path.join(ROOT, 'src', 'monitor')
W, H = 1920, 1080
COL = {3: (70, 220, 90), 4: (255, 150, 40), 5: (170, 90, 255), 6: (255, 220, 40)}   # player tag colours (3P..6P)

def font(size, bold=True):
    for name in (['impact.ttf', 'arialbd.ttf'] if bold else ['arial.ttf']):
        try: return ImageFont.truetype(os.path.join(os.environ.get('WINDIR', r'C:\Windows'), 'Fonts', name), size)
        except OSError: pass
    return ImageFont.load_default()

def backdrop(seed):
    random.seed(seed)
    img = Image.new('RGB', (W, H))
    px = img.load()
    for y in range(H):
        t = y / H
        for x in range(0, W):
            u = x / W
            r = int(18 + 30 * (1 - t) + 20 * math.sin(u * 3.1) ** 2)
            g = int(8 + 10 * (1 - t))
            b = int(40 + 60 * (1 - t) + 25 * u)
            px[x, y] = (r, g, b)
    d = ImageDraw.Draw(img, 'RGBA')
    # perspective floor grid
    hor = 640
    for k in range(-24, 25):
        d.line([(W / 2 + k * 18, hor), (W / 2 + k * 260, H)], fill=(120, 80, 255, 70), width=2)
    for k in range(1, 16):
        y = hor + (H - hor) * (k / 15) ** 2
        d.line([(0, y), (W, y)], fill=(120, 80, 255, 60), width=2)
    # light streaks + sparks
    glow = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    gd = ImageDraw.Draw(glow)
    for k in range(9):
        y = random.randint(80, 600); x = random.randint(-200, W)
        gd.polygon([(x, y), (x + 900, y - 140), (x + 900, y - 120), (x, y + 14)], fill=(255, 80, 200, 40))
    for k in range(160):
        x, y, s = random.randint(0, W), random.randint(0, 640), random.choice([1, 2, 2, 3])
        gd.ellipse([x - s, y - s, x + s, y + s], fill=(255, 255, 255, random.randint(60, 200)))
    glow = glow.filter(ImageFilter.GaussianBlur(2))
    img.paste(glow, (0, 0), glow)
    return img

def text(d, xy, s, f, fill, anchor='mm', stroke=6):
    d.text(xy, s, font=f, fill=fill, anchor=anchor, stroke_width=stroke, stroke_fill=(10, 0, 25))

def tag(d, cx, cy, p):
    f = font(96)
    w = 190
    d.rounded_rectangle([cx - w / 2, cy - 62, cx + w / 2, cy + 62], 18, fill=COL[p] + (255,), outline=(255, 255, 255), width=5)
    d.text((cx, cy + 4), '%dP' % p, font=f, fill=(15, 5, 30), anchor='mm')

def card(d, cx, cy, match, a, b):
    d.rounded_rectangle([cx - 400, cy - 170, cx + 400, cy + 190], 30, fill=(10, 4, 30, 200), outline=(255, 90, 210), width=6)
    text(d, (cx, cy - 110), 'MATCH %d' % match, font(70), (255, 255, 255), stroke=5)
    tag(d, cx - 220, cy + 50, a)
    text(d, (cx, cy + 50), 'VS', font(110), (255, 210, 60), stroke=8)
    tag(d, cx + 220, cy + 50, b)

def make(n):
    img = backdrop(n)
    d = ImageDraw.Draw(img, 'RGBA')
    text(d, (W / 2, 150), 'PARTY EDITION', font(150), (255, 255, 255), stroke=10)
    text(d, (W / 2, 262), 'SIMULTANEOUS  -  SCREEN 2', font(64), (120, 220, 255), stroke=6)
    if n == 2:
        card(d, W / 2, 560, 2, 3, 4)
    else:
        card(d, W / 2 - 460, 560, 2, 3, 4)
        card(d, W / 2 + 460, 560, 3, 5, 6)
    text(d, (W / 2, 900), 'GET READY - YOUR FIGHT SHOWS UP HERE', font(54), (255, 255, 255), stroke=5)
    os.makedirs(OUT, exist_ok=True)
    img.save(os.path.join(OUT, 'screen2_%d.png' % n))

for n in (2, 3):
    make(n)
print('wrote', OUT)

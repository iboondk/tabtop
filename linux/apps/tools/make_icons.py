#!/usr/bin/env python3
"""Generate 128x128 iOS-like app icons (rounded square, gradient, simple white glyph).
Drawn at 4x then downsampled for antialiasing. Usage: make_icons.py OUTDIR"""
import math, os, sys
from PIL import Image, ImageDraw, ImageFont, ImageFilter

S = 512
FULL_BLEED = True
OUT = sys.argv[1] if len(sys.argv) > 1 else "icons"
os.makedirs(OUT, exist_ok=True)
FONT = "/System/Library/Fonts/Helvetica.ttc"


def font(sz, bold=True):
    for f in ["/System/Library/Fonts/SFNSRounded.ttf", "/System/Library/Fonts/HelveticaNeue.ttc", FONT]:
        try:
            return ImageFont.truetype(f, sz, index=1 if bold and f.endswith(".ttc") else 0)
        except Exception:
            pass
    return ImageFont.load_default()


def grad(c1, c2):
    im = Image.new("RGBA", (S, S))
    d = ImageDraw.Draw(im)
    for y in range(S):
        t = y / (S - 1)
        d.line([(0, y), (S, y)], fill=tuple(int(c1[i] + (c2[i] - c1[i]) * t) for i in range(3)) + (255,))
    return im


def mask():
    m = Image.new("L", (S, S), 0)
    ImageDraw.Draw(m).rounded_rectangle([8, 8, S - 9, S - 9], radius=112, fill=255)
    return m


def finish(name, bg, glyph):
    im = bg
    g = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    glyph(ImageDraw.Draw(g), g)
    # soft shadow under glyph
    sh = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    sh.putalpha(g.split()[3].point(lambda a: a * 0.18))
    sh = sh.filter(ImageFilter.GaussianBlur(6))
    im = Image.alpha_composite(im, sh.transform((S, S), Image.AFFINE, (1, 0, 0, 0, 1, -6)))
    im = Image.alpha_composite(im, g)
    # full-bleed opaque square: the shell applies its own squircle mask
    out = im.convert("RGB") if FULL_BLEED else Image.new("RGBA", (S, S), (0, 0, 0, 0))
    if not FULL_BLEED:
        out.paste(im, (0, 0), mask())
    out.resize((128, 128), Image.LANCZOS).save(os.path.join(OUT, name + ".png"))


W = (255, 255, 255, 255)


def gear(d, g, teeth=10, r1=150, r2=185, hole=62, col=W):
    pts = []
    for i in range(teeth * 4):
        a = 2 * math.pi * i / (teeth * 4)
        r = r2 if (i % 4) in (1, 2) else r1
        pts.append((256 + r * math.cos(a), 256 + r * math.sin(a)))
    d.polygon(pts, fill=col)
    d.ellipse([256 - 120, 256 - 120, 256 + 120, 256 + 120], fill=(0, 0, 0, 0))
    d.ellipse([256 - 105, 256 - 105, 256 + 105, 256 + 105], fill=col)
    d.ellipse([256 - hole, 256 - hole, 256 + hole, 256 + hole], fill=(0, 0, 0, 0))


def settings(d, g):
    gear(d, g)


def activity(d, g):
    d.rounded_rectangle([96, 120, 416, 392], 30, outline=W, width=18)
    pts = [(120, 300), (190, 300), (225, 200), (270, 350), (305, 250), (335, 300), (392, 300)]
    d.line(pts, fill=(80, 230, 120, 255), width=20, joint="curve")


def files(d, g):
    d.rounded_rectangle([86, 140, 250, 220], 24, fill=(255, 255, 255, 220))
    d.rounded_rectangle([86, 176, 426, 384], 30, fill=W)


def terminal(d, g):
    d.line([(130, 180), (220, 256), (130, 332)], fill=W, width=34, joint="curve")
    d.rounded_rectangle([250, 318, 390, 348], 12, fill=W)


def editor(d, g):
    d.rounded_rectangle([130, 96, 382, 416], 26, fill=W)
    for i, y in enumerate(range(160, 380, 46)):
        d.rounded_rectangle([168, y, 344 - (60 if i == 4 else 0), y + 16], 8, fill=(120, 130, 150, 255))


def calculator(d, g):
    c = [(255, 255, 255, 255), (255, 255, 255, 255), (255, 159, 10, 255)]
    for r in range(3):
        for col in range(3):
            x, y = 130 + col * 92, 130 + r * 92
            d.ellipse([x, y, x + 70, y + 70], fill=c[col] if r else (210, 210, 215, 255))


def clock(d, g):
    d.ellipse([86, 86, 426, 426], fill=W)
    for i in range(12):
        a = math.pi * 2 * i / 12
        d.line([(256 + 140 * math.cos(a), 256 + 140 * math.sin(a)), (256 + 158 * math.cos(a), 256 + 158 * math.sin(a))], fill=(30, 30, 30, 255), width=10)
    d.line([(256, 256), (256, 150)], fill=(30, 30, 30, 255), width=18)
    d.line([(256, 256), (330, 300)], fill=(30, 30, 30, 255), width=14)
    d.line([(256, 256), (190, 360)], fill=(255, 149, 0, 255), width=6)
    d.ellipse([244, 244, 268, 268], fill=(255, 149, 0, 255))


def calendar(d, g):
    d.text((256, 150), "WED", font=font(70), fill=(255, 59, 48, 255), anchor="mm")
    d.text((256, 300), "15", font=font(230), fill=(30, 30, 30, 255), anchor="mm")


def notes(d, g):
    d.rectangle([0, 0, S, 130], fill=(255, 204, 0, 255))
    for y in range(200, 470, 60):
        d.line([(40, y), (472, y)], fill=(200, 200, 205, 255), width=6)


def photos(d, g):
    d.ellipse([310, 120, 390, 200], fill=(255, 220, 90, 255))
    d.polygon([(70, 400), (210, 210), (330, 400)], fill=W)
    d.polygon([(230, 400), (330, 270), (442, 400)], fill=(255, 255, 255, 200))


def music(d, g):
    d.ellipse([140, 320, 230, 390], fill=W)
    d.ellipse([300, 290, 390, 360], fill=W)
    d.rectangle([212, 130, 232, 360], fill=W)
    d.rectangle([372, 100, 392, 330], fill=W)
    d.polygon([(212, 130), (392, 100), (392, 160), (212, 190)], fill=W)


def browser(d, g):
    d.ellipse([96, 96, 416, 416], outline=W, width=20)
    d.ellipse([186, 96, 326, 416], outline=W, width=16)
    d.line([(256, 100), (256, 412)], fill=W, width=16)
    d.line([(104, 256), (408, 256)], fill=W, width=16)
    d.arc([130, 120, 382, 230], 20, 160, fill=W, width=14)
    d.arc([130, 282, 382, 392], 200, 340, fill=W, width=14)


def pdf(d, g):
    d.polygon([(140, 90), (310, 90), (380, 160), (380, 422), (140, 422)], fill=W)
    d.polygon([(310, 90), (310, 160), (380, 160)], fill=(255, 190, 180, 255))
    d.text((260, 300), "PDF", font=font(84), fill=(220, 50, 40, 255), anchor="mm")


def screenshot(d, g):
    L = 70
    for (x, y, sx, sy) in [(110, 130, 1, 1), (402, 130, -1, 1), (110, 382, 1, -1), (402, 382, -1, -1)]:
        d.line([(x, y + sy * L), (x, y), (x + sx * L, y)], fill=W, width=24, joint="curve")
    d.ellipse([206, 206, 306, 306], fill=W)


def power(d, g):
    d.arc([126, 136, 386, 396], -55, 235, fill=W, width=34)
    d.rounded_rectangle([239, 96, 273, 260], 17, fill=W)


def about(d, g):
    d.ellipse([228, 110, 284, 166], fill=W)
    d.rounded_rectangle([228, 200, 284, 400], 22, fill=W)


def update(d, g):
    gear(d, g, teeth=10, r1=150, r2=180)
    d.line([(256, 220), (256, 300)], fill=(0, 0, 0, 0), width=1)


ICONS = {
    "settings": ((142, 142, 147), (99, 99, 102), settings),
    "activity": ((60, 60, 66), (22, 22, 26), activity),
    "files": ((90, 200, 250), (0, 122, 255), files),
    "terminal": ((70, 70, 76), (12, 12, 14), terminal),
    "texteditor": ((255, 214, 10), (255, 159, 10), editor),
    "calculator": ((60, 60, 66), (18, 18, 20), calculator),
    "clock": ((40, 40, 44), (8, 8, 10), clock),
    "calendar": ((255, 255, 255), (238, 238, 242), calendar),
    "notes": ((255, 255, 255), (246, 246, 240), notes),
    "photos": ((100, 210, 255), (52, 120, 246), photos),
    "music": ((255, 95, 120), (250, 45, 72), music),
    "browser": ((90, 200, 250), (0, 100, 230), browser),
    "docviewer": ((255, 105, 90), (220, 40, 40), pdf),
    "screenshot": ((150, 160, 175), (90, 98, 112), screenshot),
    "power": ((255, 100, 90), (215, 30, 30), power),
    "about": ((120, 130, 145), (70, 78, 92), about),
}

for name, (c1, c2, fn) in ICONS.items():
    finish(name, grad(c1, c2), fn)
    print("icon", name)

#!/usr/bin/env python3
"""Build the README banner and the RAM card from the real device screenshots in docs/images/.

Usage: python3 tools/make_images.py /path/to/InterVariable.ttf
(Inter is in Alpine's font-inter package, or https://rsms.me/inter/.)"""
import os, sys
from PIL import Image, ImageDraw, ImageFilter, ImageFont

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
IMG = os.path.join(ROOT, "docs", "images")
FONT = sys.argv[1]

BG = (12, 14, 22)
INK = (245, 246, 250)
MUTED = (150, 156, 175)
ACCENT = (125, 211, 168)
WARN = (255, 122, 122)


def font(size, weight="Bold"):
    f = ImageFont.truetype(FONT, size)
    try:
        f.set_variation_by_name(weight)
    except Exception:
        pass
    return f


def rounded(im, r):
    m = Image.new("L", im.size, 0)
    ImageDraw.Draw(m).rounded_rectangle((0, 0, im.size[0] - 1, im.size[1] - 1), r, fill=255)
    out = im.convert("RGBA")
    out.putalpha(m)
    return out


def tablet(shot, w):
    """Put a screenshot in a dark tablet bezel, width w."""
    s = Image.open(os.path.join(IMG, shot)).convert("RGB")
    sw = w - 2 * int(w * 0.035)
    s = s.resize((sw, int(sw * s.size[1] / s.size[0])), Image.LANCZOS)
    b = int(w * 0.035)
    dev = Image.new("RGBA", (w, s.size[1] + 2 * b), (0, 0, 0, 0))
    d = ImageDraw.Draw(dev)
    d.rounded_rectangle((0, 0, dev.size[0] - 1, dev.size[1] - 1), int(b * 1.6), fill=(28, 30, 36), outline=(70, 74, 84), width=2)
    dev.alpha_composite(rounded(s, 6), (b, b))
    d.ellipse((b // 2 - 4, dev.size[1] // 2 - 4, b // 2 + 4, dev.size[1] // 2 + 4), fill=(50, 54, 62))  # camera
    return dev


def shadow(layer, off=(0, 24), blur=40, alpha=170):
    sh = Image.new("RGBA", (layer.size[0] + blur * 4, layer.size[1] + blur * 4), (0, 0, 0, 0))
    a = layer.split()[3].point(lambda v: alpha if v else 0)
    sh.paste((0, 0, 0, 255), (blur * 2 + off[0], blur * 2 + off[1]), a)
    return sh.filter(ImageFilter.GaussianBlur(blur)), blur * 2


def glow(canvas, xy, r, color):
    g = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    ImageDraw.Draw(g).ellipse((xy[0] - r, xy[1] - r, xy[0] + r, xy[1] + r), fill=color)
    canvas.alpha_composite(g.filter(ImageFilter.GaussianBlur(r // 2)))


def banner():
    W, H = 1600, 760
    c = Image.new("RGBA", (W, H), BG + (255,))
    glow(c, (1150, 380), 360, (110, 80, 200, 110))
    glow(c, (1350, 620), 260, (40, 150, 140, 90))
    d = ImageDraw.Draw(c)
    x = 80
    d.text((x, 92), "TabTop", font=font(118), fill=INK)
    d.text((x + 4, 238), "Your old Android tablet", font=font(44, "SemiBold"), fill=INK)
    d.text((x + 4, 292), "is a laptop now.", font=font(44, "SemiBold"), fill=ACCENT)
    body = ["Strip Android, boot a real Linux desktop", "with a menu bar, dock, windows and 15 apps.",
            "Free and open source, for every old tablet."]
    for i, t in enumerate(body):
        d.text((x + 4, 388 + i * 38), t, font=font(27, "Regular"), fill=MUTED)
    # stat pills
    y = 540
    for label, val, col in (("idle RAM before", "~1 GB", WARN), ("idle RAM after", "164 MB", ACCENT)):
        w = 250
        d.rounded_rectangle((x, y, x + w, y + 110), 22, fill=(24, 27, 38), outline=(48, 52, 68), width=2)
        d.text((x + 24, y + 16), val, font=font(46), fill=col)
        d.text((x + 26, y + 72), label, font=font(21, "Medium"), fill=MUTED)
        x += w + 22
    dev = tablet("desktop.png", 820)
    sh, pad = shadow(dev)
    c.alpha_composite(sh, (700 - pad, 150 - pad + 10))
    c.alpha_composite(dev, (700, 150))
    win = rounded(Image.open(os.path.join(IMG, "activity-monitor.png")).convert("RGB").crop((0, 0, 900, 250)).resize((450, 125), Image.LANCZOS), 14)
    sh, pad = shadow(win, (0, 14), 22, 200)
    c.alpha_composite(sh, (1100 - pad, 250 - pad))
    c.alpha_composite(win, (1100, 250))
    d.text((W - 80, H - 40), "measured on a Lenovo Yoga Tab 3 · Snapdragon 212 · 2 GB", font=font(18, "Medium"), fill=(95, 100, 120), anchor="rs")
    c.convert("RGB").save(os.path.join(IMG, "banner.png"), optimize=True)


def ram_card():
    W, H = 1600, 540
    c = Image.new("RGBA", (W, H), BG + (255,))
    d = ImageDraw.Draw(c)
    d.text((80, 64), "Idle RAM on the same 2 GB tablet", font=font(44), fill=INK)
    d.text((80, 124), "Lower is better. Lenovo Yoga Tab 3 (YT3-X50M), nothing open.", font=font(24, "Regular"), fill=MUTED)
    rows = (("Stock Android", 1000, "~1 GB", WARN, "half the RAM gone before you open anything"),
            ("TabTop Linux desktop", 164, "164 MB", ACCENT, "X server, desktop shell and Wi-Fi running"))
    x0, maxw, y = 460, 940, 210
    for name, mb, label, col, note in rows:
        d.text((80, y + 26), name, font=font(30, "SemiBold"), fill=INK)
        w = int(maxw * mb / 2000)
        d.rounded_rectangle((x0, y, x0 + maxw, y + 92), 18, fill=(24, 27, 38))
        d.rounded_rectangle((x0, y, x0 + max(w, 40), y + 92), 18, fill=col)
        d.text((x0 + max(w, 40) + 22, y + 14), label, font=font(40), fill=col)
        d.text((x0 + max(w, 40) + 24, y + 60), note, font=font(20, "Medium"), fill=MUTED)
        y += 140
    d.text((x0 + maxw, y - 34), "bar = share of the 2 GB", font=font(18, "Medium"), fill=MUTED, anchor="ra")
    d.text((80, H - 40), "After: Activity Monitor on the tablet (\"Used\"). Before: stock Android idle, as observed by the owner.", font=font(18, "Medium"), fill=(95, 100, 120), anchor="ls")
    c.convert("RGB").save(os.path.join(IMG, "ram.png"), optimize=True)


def collage(name, shots, cols=3, w=520):
    pad = 18
    tiles = [Image.open(os.path.join(IMG, s)).convert("RGB").resize((w, int(w * 0.625)), Image.LANCZOS) for s in shots]
    rows = (len(tiles) + cols - 1) // cols
    th = tiles[0].size[1]
    c = Image.new("RGBA", (cols * w + (cols + 1) * pad, rows * th + (rows + 1) * pad), BG + (255,))
    for i, t in enumerate(tiles):
        c.alpha_composite(rounded(t, 12), (pad + (i % cols) * (w + pad), pad + (i // cols) * (th + pad)))
    c.convert("RGB").save(os.path.join(IMG, name), optimize=True)


banner()
ram_card()
collage("apps.png", ["calculator.png", "calendar.png", "clock.png", "music.png", "preview.png", "settings-dark.png"])
print("ok")

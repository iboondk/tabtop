#!/usr/bin/env python3
"""macOS-style assets for mshell (original artwork, Sonoma-like language).
usage: python3 gen_assets.py OUTDIR
writes OUTDIR/
  wallpaper.png        1280x800, rolling hills at dusk, quantized+dithered to RGB565 levels
  wallpaper-dark.png   night variant
  wall-blur.png        blurred (Launchpad/Spotlight/menu glass source)
  wall-mc.png          dimmed + softly blurred (Mission Control backdrop)
  icons/{launchpad,trash,trash-full,downloads,mission}.png  128px app-style icons
  cursors/MacArrow/... Xcursor theme (plain files, no symlinks: exFAT-safe)
"""
import sys, os, struct, math
import numpy as np
from PIL import Image, ImageDraw, ImageFilter
from scipy.ndimage import gaussian_filter

OUT = sys.argv[1]
os.makedirs(OUT, exist_ok=True)
W, H = 1280, 800

BAYER8 = np.array([
    [0, 32, 8, 40, 2, 34, 10, 42], [48, 16, 56, 24, 50, 18, 58, 26],
    [12, 44, 4, 36, 14, 46, 6, 38], [60, 28, 52, 20, 62, 30, 54, 22],
    [3, 35, 11, 43, 1, 33, 9, 41], [51, 19, 59, 27, 49, 17, 57, 25],
    [15, 47, 7, 39, 13, 45, 5, 37], [63, 31, 55, 23, 61, 29, 53, 21]], np.float32) / 64.0 - 0.5


def to565(img, seed=1):
    """quantize float RGB (0..255) to RGB565 levels with ordered dither + a little noise
    (no banding on the 16 bpp panel); returns uint8 RGB with exact 565-representable values."""
    h, w, _ = img.shape
    rng = np.random.default_rng(seed)
    th = np.tile(BAYER8, (h // 8 + 1, w // 8 + 1))[:h, :w]
    out = np.empty_like(img)
    for c, bits in ((0, 5), (1, 6), (2, 5)):
        levels = (1 << bits) - 1
        v = img[..., c] / 255.0 * levels
        v = v + th * 0.95 + rng.uniform(-0.12, 0.12, v.shape)
        q = np.clip(np.floor(v + 0.5), 0, levels)
        out[..., c] = (q * 255.0 / levels)
    # expand like the X server does (bit replication) so a 565 round trip is exact
    r = (out[..., 0] * 31 / 255 + .5).astype(np.int32); g = (out[..., 1] * 63 / 255 + .5).astype(np.int32)
    b = (out[..., 2] * 31 / 255 + .5).astype(np.int32)
    return np.stack([(r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)], -1).astype(np.uint8)


def hexc(s):
    s = s.lstrip('#'); return np.array([int(s[i:i + 2], 16) for i in (0, 2, 4)], np.float32)


def grad(t, stops):
    t = np.clip(t, 0, 1); out = np.zeros(t.shape + (3,), np.float32)
    for (a, ca), (b, cb) in zip(stops, stops[1:]):
        m = (t >= a) & (t <= b); f = ((t - a) / max(b - a, 1e-6))[..., None]
        out = np.where(m[..., None], hexc(ca) * (1 - f) + hexc(cb) * f, out)
    return out


def wallpaper(night=False):
    SS = 2; w, h = W * SS, H * SS
    yy, xx = np.mgrid[0:h, 0:w].astype(np.float32)
    X = xx / w; Y = yy / h
    if not night:
        sky = grad(Y, [(0, '#22307A'), (0.22, '#4C47A8'), (0.42, '#9B5FB7'), (0.58, '#E7889A'), (0.70, '#FFB98F'), (1, '#FFD9A8')])
        sun = np.exp(-(((X - 0.66) * 1.6) ** 2 + ((Y - 0.62) * 2.6) ** 2) / 0.05)[..., None]
        sky = sky + sun * (hexc('#FFF1D6') - sky) * 0.55
        hills = [  # (base y, amps/freqs/phases, top color, bottom color, rim strength, haze)
            (0.56, [(0.030, 1.3, 0.4), (0.018, 3.1, 1.7), (0.006, 7.0, 0.2)], '#8B6FC4', '#6A55AE', 0.35, 0.55),
            (0.63, [(0.040, 1.0, 2.1), (0.020, 2.6, 0.9), (0.007, 6.1, 2.5)], '#6C5BB8', '#4B3F98', 0.30, 0.40),
            (0.71, [(0.050, 0.8, 4.0), (0.022, 2.2, 3.1), (0.008, 5.3, 1.1)], '#3E58A6', '#2A3F86', 0.28, 0.22),
            (0.80, [(0.055, 0.7, 5.6), (0.025, 1.9, 0.3), (0.009, 4.7, 4.4)], '#1F6F86', '#16526C', 0.30, 0.10),
            (0.90, [(0.060, 0.6, 1.2), (0.020, 1.7, 2.6), (0.010, 4.1, 0.7)], '#13505E', '#0B3442', 0.32, 0.0),
        ]
    else:
        sky = grad(Y, [(0, '#05081C'), (0.35, '#141B4A'), (0.6, '#2E2C6E'), (0.75, '#4B3A7E'), (1, '#5E4A86')])
        sun = np.exp(-(((X - 0.66) * 1.6) ** 2 + ((Y - 0.62) * 2.6) ** 2) / 0.05)[..., None]
        sky = sky + sun * (hexc('#8C7BC0') - sky) * 0.35
        hills = [
            (0.56, [(0.030, 1.3, 0.4), (0.018, 3.1, 1.7), (0.006, 7.0, 0.2)], '#3B3474', '#2E2862', 0.25, 0.45),
            (0.63, [(0.040, 1.0, 2.1), (0.020, 2.6, 0.9), (0.007, 6.1, 2.5)], '#2C2862', '#211D50', 0.22, 0.32),
            (0.71, [(0.050, 0.8, 4.0), (0.022, 2.2, 3.1), (0.008, 5.3, 1.1)], '#1D2556', '#141B44', 0.20, 0.18),
            (0.80, [(0.055, 0.7, 5.6), (0.025, 1.9, 0.3), (0.009, 4.7, 4.4)], '#10283E', '#0B1D30', 0.20, 0.08),
            (0.90, [(0.060, 0.6, 1.2), (0.020, 1.7, 2.6), (0.010, 4.1, 0.7)], '#0A1C26', '#06121A', 0.22, 0.0),
        ]
    img = sky.copy()
    haze_col = hexc('#F6C3B0') if not night else hexc('#5B4E8E')
    for base, waves, ctop, cbot, rim, haze in hills:
        ycurve = base + sum(a * np.sin(X * f * 2 * np.pi + p) for a, f, p in waves)
        d = (Y - ycurve) * h  # >0 below the crest (inside the hill), px of supersampled image
        cov = np.clip(d / (1.3 * SS) + 0.5, 0, 1)[..., None]
        depth = np.clip((Y - ycurve) / 0.25, 0, 1)
        body = grad(depth, [(0, ctop), (1, cbot)])
        body = body + (haze_col - body) * haze * (1 - depth[..., None]) * 0.6
        # soft rim light on the crest, brighter toward the sun
        sunside = np.exp(-((X - 0.66) * 2.2) ** 2)
        rl = np.exp(-np.maximum(d, 0) / (7 * SS)) * rim * (0.45 + 0.55 * sunside)
        body = body + (hexc('#FFE3C8' if not night else '#A99BE0') - body) * rl[..., None]
        # gentle shading: lit from the right
        body = body * (0.92 + 0.08 * X[..., None])
        img = img * (1 - cov) + body * cov
    # vignette + grain
    vig = 1 - 0.18 * (((X - 0.5) * 1.3) ** 2 + ((Y - 0.45) * 1.2) ** 2)
    img = img * vig[..., None]
    img = np.asarray(Image.fromarray(np.clip(img, 0, 255).astype(np.uint8)).resize((W, H), Image.LANCZOS)).astype(np.float32)
    img += np.random.default_rng(7).normal(0, 1.2, img.shape)
    return np.clip(img, 0, 255)


def save(img, name):
    Image.fromarray(to565(img)).save(os.path.join(OUT, name), optimize=True)


def save8(img, name):  # full precision: the shell dithers once when it uploads (no double dithering)
    Image.fromarray(np.clip(img + 0.5, 0, 255).astype(np.uint8)).save(os.path.join(OUT, name), optimize=True)


day = wallpaper(False)
night = wallpaper(True)
save(day, 'wallpaper.png')
save(night, 'wallpaper-dark.png')
blur = np.stack([gaussian_filter(day[..., c], 28) for c in range(3)], -1)
save8(blur, 'wall-blur.png')
blurn = np.stack([gaussian_filter(night[..., c], 28) for c in range(3)], -1)
save8(blurn, 'wall-blur-dark.png')
mc = np.stack([gaussian_filter(day[..., c], 6) for c in range(3)], -1) * 0.62
save8(mc, 'wall-mc.png')
mcn = np.stack([gaussian_filter(night[..., c], 6) for c in range(3)], -1) * 0.62
save8(mcn, 'wall-mc-dark.png')
Image.fromarray(np.clip(day, 0, 255).astype(np.uint8)).resize((320, 200)).save(os.path.join(OUT, 'wallpaper-preview.png'))

# ------------------------------------------------------------------ icons (128px, macOS Big Sur grid)
ICD = os.path.join(OUT, 'icons'); os.makedirs(ICD, exist_ok=True)
S = 128; K = 8  # supersample


def squircle_mask(size, inset, n=5.0):
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32) + 0.5
    hs = (size - 2 * inset) / 2; c = size / 2
    dx = np.abs(xx - c) / hs; dy = np.abs(yy - c) / hs
    k = (dx ** n + dy ** n) ** (1 / n)
    return np.clip((1 - k) * hs + 0.5, 0, 1)


def icon_canvas(bg_top, bg_bot):
    yy = np.linspace(0, 1, S, dtype=np.float32)[:, None]
    rgb = hexc(bg_top) * (1 - yy[..., None]) + hexc(bg_bot) * yy[..., None]
    rgb = np.broadcast_to(rgb, (S, S, 3)).copy()
    return rgb


def finish(rgb, mask, extra=None, name='x'):
    a = mask.copy()
    out = np.dstack([np.clip(rgb, 0, 255), a * 255]).astype(np.uint8)
    Image.fromarray(out, 'RGBA').save(os.path.join(ICD, name + '.png'))


def big_draw():
    im = Image.new('RGBA', (S * K, S * K), (0, 0, 0, 0)); return im, ImageDraw.Draw(im)


def down(im):
    return np.asarray(im.resize((S, S), Image.LANCZOS)).astype(np.float32)


def comp(rgb, mask, layer):
    a = layer[..., 3:4] / 255.0
    return rgb * (1 - a) + layer[..., :3] * a


# Launchpad: dark graphite squircle with a 3x3 grid of colourful rounded tiles
m = squircle_mask(S, 8)
rgb = icon_canvas('#5A5F6B', '#2B2F38')
im, d = big_draw()
cols = ['#FF5F57', '#FFBD2E', '#28C840', '#0A84FF', '#BF5AF2', '#FF9F0A', '#64D2FF', '#FF375F', '#30D158']
t = 24 * K; g = 8 * K; x0 = (S * K - 3 * t - 2 * g) // 2
for i, c in enumerate(cols):
    x = x0 + (i % 3) * (t + g); y = x0 + (i // 3) * (t + g)
    d.rounded_rectangle([x, y, x + t, y + t], radius=7 * K, fill=c)
rgb = comp(rgb, m, down(im)); finish(rgb, m, name='launchpad')

# Downloads: blue folder with a white arrow
m = squircle_mask(S, 8)
rgb = icon_canvas('#7CC4FF', '#2F8CF0')
im, d = big_draw()
d.rounded_rectangle([22 * K, 34 * K, 106 * K, 100 * K], radius=8 * K, fill=(30, 110, 215, 255))
d.rounded_rectangle([22 * K, 28 * K, 60 * K, 44 * K], radius=6 * K, fill=(30, 110, 215, 255))
d.rounded_rectangle([22 * K, 40 * K, 106 * K, 102 * K], radius=8 * K, fill=(95, 175, 255, 255))
cx = 64 * K
d.rectangle([cx - 6 * K, 50 * K, cx + 6 * K, 76 * K], fill='white')
d.polygon([(cx - 18 * K, 72 * K), (cx + 18 * K, 72 * K), (cx, 92 * K)], fill='white')
rgb = comp(rgb, m, down(im)); finish(rgb, m, name='downloads')


def trash(full):
    # no squircle: macOS trash is a free-standing can
    im, d = big_draw()
    body = [(30 * K, 30 * K), (98 * K, 30 * K), (92 * K, 116 * K), (36 * K, 116 * K)]
    d.polygon(body, fill=(222, 226, 232, 235))
    d.line(body + [body[0]], fill=(150, 156, 166, 255), width=2 * K)
    for i in range(7):  # ribs
        x = 40 + i * 8
        d.line([((x) * K, 40 * K), ((x + (i - 3) * 0.6) * K, 108 * K)], fill=(170, 176, 186, 255), width=int(1.6 * K))
    d.rounded_rectangle([24 * K, 20 * K, 104 * K, 32 * K], radius=6 * K, fill=(205, 210, 218, 255), outline=(140, 146, 156, 255), width=2 * K)
    if full:
        d.ellipse([34 * K, 8 * K, 70 * K, 30 * K], fill=(250, 250, 250, 255), outline=(170, 170, 170, 255), width=K)
        d.ellipse([58 * K, 4 * K, 96 * K, 28 * K], fill=(240, 244, 250, 255), outline=(170, 170, 170, 255), width=K)
    a = np.asarray(im.resize((S, S), Image.LANCZOS))
    Image.fromarray(a, 'RGBA').save(os.path.join(ICD, 'trash-full.png' if full else 'trash.png'))


trash(False); trash(True)

# Mission Control: blue-violet squircle with three window tiles
m = squircle_mask(S, 8)
rgb = icon_canvas('#5E5CE6', '#2C2A9C')
im, d = big_draw()
for (x, y, w_, h_) in ((22, 30, 40, 30), (66, 30, 40, 30), (34, 68, 60, 34)):
    d.rounded_rectangle([x * K, y * K, (x + w_) * K, (y + h_) * K], radius=5 * K, fill=(255, 255, 255, 235))
    d.rounded_rectangle([x * K, y * K, (x + w_) * K, (y + 7) * K], radius=5 * K, fill=(205, 210, 255, 255))
rgb = comp(rgb, m, down(im)); finish(rgb, m, name='mission')

# ------------------------------------------------------------------ cursor theme
CUR = os.path.join(OUT, 'cursors', 'MacArrow', 'cursors'); os.makedirs(CUR, exist_ok=True)


def rasterize(size, draw_fn):
    k = 8; im = Image.new('RGBA', (size * k, size * k), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    draw_fn(d, size * k / 32.0)
    a = np.asarray(im.resize((size, size), Image.LANCZOS)).astype(np.float32)
    # soft drop shadow
    sh = gaussian_filter(a[..., 3], size / 28.0)
    sh = np.roll(np.roll(sh, max(1, size // 24), 0), 0, 1) * 0.35
    al = a[..., 3] / 255.0
    outa = al + sh / 255.0 * (1 - al)
    rgb = a[..., :3] * al[..., None]  # premultiplied (shadow is black)
    A = np.clip(outa * 255, 0, 255).astype(np.uint32); R, G, B = [np.clip(rgb[..., i], 0, 255).astype(np.uint32) for i in range(3)]
    return ((A << 24) | (R << 16) | (G << 8) | B).flatten().tolist()


def arrow(d, s):
    pts = [(2, 2), (2, 24), (7.5, 18.8), (11, 27), (14.8, 25.4), (11.4, 17.6), (18.5, 17.6)]
    P = [(x * s, y * s) for x, y in pts]
    d.polygon(P, fill='white')
    pts2 = [(3.6, 5.6), (3.6, 20.4), (7.9, 16.3), (11.8, 25.0), (13.2, 24.4), (9.4, 15.9), (15.0, 15.9)]
    d.polygon([(x * s, y * s) for x, y in pts2], fill='black')


def ibeam(d, s):
    for col, wdt in (('white', 3.2), ('black', 1.4)):
        d.line([(16 * s, 7 * s), (16 * s, 25 * s)], fill=col, width=int(wdt * s))
        d.line([(12 * s, 6 * s), (20 * s, 6 * s)], fill=col, width=int(wdt * s))
        d.line([(12 * s, 26 * s), (20 * s, 26 * s)], fill=col, width=int(wdt * s))


def hand(d, s):
    body = [(12, 4), (15, 4), (15, 13), (24, 15), (25, 22), (22, 28), (13, 28), (8, 20), (6, 16), (8, 15), (12, 19)]
    d.polygon([(x * s, y * s) for x, y in body], fill='black')
    inner = [(13, 5.5), (13.8, 5.5), (13.8, 14.2), (22.6, 16.3), (23.4, 21.7), (21, 26.6), (14, 26.6), (9.6, 19.7), (8.4, 17.2), (11.6, 21.6), (13, 21.6)]
    d.polygon([(x * s, y * s) for x, y in inner], fill='white')


def resize_arrow(angle):
    def f(d, s):
        c = 16; L = 11
        ca, sa = math.cos(angle), math.sin(angle)
        def pt(u, v): return ((c + u * ca - v * sa) * s, (c + u * sa + v * ca) * s)
        shape = [pt(-L, 0), pt(-L + 6, -6), pt(-L + 6, -2), pt(L - 6, -2), pt(L - 6, -6), pt(L, 0), pt(L - 6, 6), pt(L - 6, 2), pt(-L + 6, 2), pt(-L + 6, 6)]
        d.polygon(shape, fill='white')
        shape2 = [pt(-L + 2, 0), pt(-L + 6, -4), pt(-L + 6, -1), pt(L - 6, -1), pt(L - 6, -4), pt(L - 2, 0), pt(L - 6, 4), pt(L - 6, 1), pt(-L + 6, 1), pt(-L + 6, 4)]
        d.polygon(shape2, fill='black')
    return f


def move(d, s):
    resize_arrow(0)(d, s); resize_arrow(math.pi / 2)(d, s)


def watch(d, s):  # colourful wait wheel
    cols = [(255, 95, 87), (255, 189, 46), (40, 200, 64), (10, 132, 255), (191, 90, 242), (255, 55, 95)]
    for i, c in enumerate(cols):
        d.pieslice([6 * s, 6 * s, 26 * s, 26 * s], i * 60, i * 60 + 60, fill=c)
    d.ellipse([6 * s, 6 * s, 26 * s, 26 * s], outline='white', width=int(1.2 * s))


def xcursor(draw_fn, hot):
    sizes = [24, 32, 48]
    imgs = [(sz, rasterize(sz, draw_fn)) for sz in sizes]
    ntoc = len(imgs); hdr = struct.pack('<4sIII', b'Xcur', 16, 0x10000, ntoc)
    pos = 16 + ntoc * 12; toc = b''; chunks = b''
    for sz, px in imgs:
        hx, hy = int(hot[0] * sz / 32), int(hot[1] * sz / 32)
        toc += struct.pack('<III', 0xfffd0002, sz, pos)
        ch = struct.pack('<IIIIIIIII', 36, 0xfffd0002, sz, 1, sz, sz, hx, hy, 0) + struct.pack('<%dI' % len(px), *px)
        chunks += ch; pos += len(ch)
    return hdr + toc + chunks


sets = {
    (arrow, (2, 2)): ['left_ptr', 'default', 'arrow', 'top_left_arrow', 'context-menu', 'copy', 'alias', 'dnd-move', 'dnd-copy', 'dnd-none', 'question_arrow', 'help', 'X_cursor', 'not-allowed', 'cell', 'plus', 'crosshair', 'cross', 'left_ptr_watch', 'progress'],
    (ibeam, (16, 16)): ['xterm', 'text', 'ibeam'],
    (hand, (13, 4)): ['hand1', 'hand2', 'pointer', 'pointing_hand', 'grab', 'grabbing', 'openhand', 'closedhand'],
    (resize_arrow(0), (16, 16)): ['sb_h_double_arrow', 'col-resize', 'ew-resize', 'left_side', 'right_side', 'e-resize', 'w-resize', 'h_double_arrow'],
    (resize_arrow(math.pi / 2), (16, 16)): ['sb_v_double_arrow', 'row-resize', 'ns-resize', 'top_side', 'bottom_side', 'n-resize', 's-resize', 'v_double_arrow'],
    (resize_arrow(math.pi / 4), (16, 16)): ['top_left_corner', 'bottom_right_corner', 'nwse-resize', 'size_fdiag', 'nw-resize', 'se-resize'],
    (resize_arrow(-math.pi / 4), (16, 16)): ['top_right_corner', 'bottom_left_corner', 'nesw-resize', 'size_bdiag', 'ne-resize', 'sw-resize'],
    (move, (16, 16)): ['fleur', 'move', 'all-scroll', 'size_all'],
    (watch, (16, 16)): ['watch', 'wait'],
}
for (fn, hot), names in sets.items():
    data = xcursor(fn, hot)
    for n in names:
        open(os.path.join(CUR, n), 'wb').write(data)
open(os.path.join(OUT, 'cursors', 'MacArrow', 'index.theme'), 'w').write('[Icon Theme]\nName=MacArrow\nComment=macOS-style arrow pointer\n')
print('assets ok')

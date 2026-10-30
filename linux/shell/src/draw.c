/* draw.c — CPU canvas (premultiplied ARGB), anti-aliased shapes, images, text, uploads, tiny JSON */

typedef struct { int w, h; u32 *px; } Canvas;
static Canvas cv_new(int w, int h) { Canvas c; c.w = w; c.h = h; c.px = calloc((size_t)w * h, 4); return c; }
static void cv_free(Canvas *c) { free(c->px); c->px = 0; c->w = c->h = 0; }
static void cv_clear(Canvas *c, u32 v) { for (int i = 0; i < c->w * c->h; i++) c->px[i] = v; }

/* src color (straight rgb) with coverage*alpha a over premultiplied dst */
static inline void px_over(u32 *d, u32 col, float a) {
  if (a <= 0.002f) return;
  if (a > 1) a = 1;
  int A = (int)(a * 255 + .5f), ia = 255 - A; u32 p = *d;
  int r = (CR(col) * A + CR(p) * ia + 127) / 255, g = (CG(col) * A + CG(p) * ia + 127) / 255, b = (CB(col) * A + CB(p) * ia + 127) / 255;
  int aa = A + (CA(p) * ia + 127) / 255;
  *d = RGBA(r, g, b, aa);
}
/* premultiplied src over premultiplied dst */
static inline void px_over_pm(u32 *d, u32 s, float alpha) {
  int A = CA(s); if (!A) return;
  if (alpha < 1) { int k = (int)(alpha * 256); s = RGBA(CR(s) * k >> 8, CG(s) * k >> 8, CB(s) * k >> 8, A * k >> 8); A = CA(s); }
  if (A == 255) { *d = s; return; }
  u32 p = *d; int ia = 255 - A;
  *d = RGBA(CR(s) + (CR(p) * ia + 127) / 255, CG(s) + (CG(p) * ia + 127) / 255, CB(s) + (CB(p) * ia + 127) / 255, A + (CA(p) * ia + 127) / 255);
}
static u32 mix(u32 a, u32 b, float t) {
  int ar = CR(a), ag = CG(a), ab = CB(a), br = CR(b), bg = CG(b), bb = CB(b);
  return RGBA(clampi((int)(ar + (br - ar) * t + .5f), 0, 255), clampi((int)(ag + (bg - ag) * t + .5f), 0, 255), clampi((int)(ab + (bb - ab) * t + .5f), 0, 255), 0);
}

/* signed distance to a rounded rect, "continuous" corners (superellipse n=2.6). negative inside */
static float sdf_rr(float px, float py, float x, float y, float w, float h, float r) {
  float hw = w * .5f, hh = h * .5f, cx = x + hw, cy = y + hh;
  if (r > hw) r = hw; if (r > hh) r = hh;
  float qx = fabsf(px - cx) - (hw - r), qy = fabsf(py - cy) - (hh - r);
  if (qx > 0 && qy > 0) { const float n = 2.6f; return powf(powf(qx, n) + powf(qy, n), 1.f / n) - r; }
  return (qx > qy ? qx : qy) - r;
}
static void fill_rr_grad(Canvas *c, float x, float y, float w, float h, float r, u32 top, u32 bot, float alpha) {
  int x0 = clampi((int)floorf(x) - 1, 0, c->w), x1 = clampi((int)ceilf(x + w) + 1, 0, c->w);
  int y0 = clampi((int)floorf(y) - 1, 0, c->h), y1 = clampi((int)ceilf(y + h) + 1, 0, c->h);
  for (int yy = y0; yy < y1; yy++) {
    u32 col = top == bot ? top : mix(top, bot, clampf((yy + .5f - y) / h, 0, 1));
    int inner0 = (int)ceilf(x + r) + 1, inner1 = (int)floorf(x + w - r) - 1; /* columns where only the y-edges matter */
    for (int xx = x0; xx < x1; xx++) {
      float cov;
      if (xx >= inner0 && xx < inner1) cov = clampf(yy + 1 - y, 0, 1) * clampf(y + h - yy, 0, 1);
      else cov = clampf(.5f - sdf_rr(xx + .5f, yy + .5f, x, y, w, h, r), 0, 1);
      if (cov > 0) px_over(&c->px[yy * c->w + xx], col, cov * alpha);
    }
  }
}
static void fill_rr(Canvas *c, float x, float y, float w, float h, float r, u32 col, float alpha) { fill_rr_grad(c, x, y, w, h, r, col, col, alpha); }
static void stroke_rr(Canvas *c, float x, float y, float w, float h, float r, float sw, u32 col, float alpha) {
  int x0 = clampi((int)x - 1, 0, c->w), x1 = clampi((int)(x + w) + 2, 0, c->w);
  int y0 = clampi((int)y - 1, 0, c->h), y1 = clampi((int)(y + h) + 2, 0, c->h);
  for (int yy = y0; yy < y1; yy++) for (int xx = x0; xx < x1; xx++) {
    if (xx > x + r + sw + 1 && xx < x + w - r - sw - 2 && yy > y + sw + 1 && yy < y + h - sw - 2) { xx = (int)(x + w - r - sw - 2); continue; }
    float d = sdf_rr(xx + .5f, yy + .5f, x, y, w, h, r);
    float cov = clampf(.5f - d, 0, 1) * clampf(.5f + d + sw, 0, 1);
    if (cov > 0) px_over(&c->px[yy * c->w + xx], col, cov * alpha);
  }
}
static void shadow_rr(Canvas *c, float x, float y, float w, float h, float r, float sigma, float alpha) {
  int m = (int)(sigma * 3) + 2;
  int x0 = clampi((int)x - m, 0, c->w), x1 = clampi((int)(x + w) + m, 0, c->w);
  int y0 = clampi((int)y - m, 0, c->h), y1 = clampi((int)(y + h) + m, 0, c->h);
  for (int yy = y0; yy < y1; yy++) for (int xx = x0; xx < x1; xx++) {
    float d = sdf_rr(xx + .5f, yy + .5f, x, y, w, h, r);
    float a = d <= 0 ? alpha : alpha * expf(-(d * d) / (2 * sigma * sigma));
    if (a > 0.004f) px_over(&c->px[yy * c->w + xx], 0, a);
  }
}
static void fill_circle(Canvas *c, float cx, float cy, float r, u32 col, float alpha) {
  int x0 = clampi((int)(cx - r) - 1, 0, c->w), x1 = clampi((int)(cx + r) + 2, 0, c->w);
  int y0 = clampi((int)(cy - r) - 1, 0, c->h), y1 = clampi((int)(cy + r) + 2, 0, c->h);
  for (int yy = y0; yy < y1; yy++) for (int xx = x0; xx < x1; xx++) {
    float d = hypotf(xx + .5f - cx, yy + .5f - cy) - r;
    float cov = clampf(.5f - d, 0, 1);
    if (cov > 0) px_over(&c->px[yy * c->w + xx], col, cov * alpha);
  }
}
static void ring(Canvas *c, float cx, float cy, float r, float sw, u32 col, float alpha) {
  int x0 = clampi((int)(cx - r - sw) - 1, 0, c->w), x1 = clampi((int)(cx + r + sw) + 2, 0, c->w);
  int y0 = clampi((int)(cy - r - sw) - 1, 0, c->h), y1 = clampi((int)(cy + r + sw) + 2, 0, c->h);
  for (int yy = y0; yy < y1; yy++) for (int xx = x0; xx < x1; xx++) {
    float d = fabsf(hypotf(xx + .5f - cx, yy + .5f - cy) - r) - sw / 2;
    float cov = clampf(.5f - d, 0, 1);
    if (cov > 0) px_over(&c->px[yy * c->w + xx], col, cov * alpha);
  }
}
/* anti-aliased thick line (capsule) */
static void line_aa(Canvas *c, float ax, float ay, float bx, float by, float wdt, u32 col, float alpha) {
  float hw = wdt / 2;
  int x0 = clampi((int)(fminf(ax, bx) - hw) - 1, 0, c->w), x1 = clampi((int)(fmaxf(ax, bx) + hw) + 2, 0, c->w);
  int y0 = clampi((int)(fminf(ay, by) - hw) - 1, 0, c->h), y1 = clampi((int)(fmaxf(ay, by) + hw) + 2, 0, c->h);
  float dx = bx - ax, dy = by - ay, L2 = dx * dx + dy * dy; if (L2 < 1e-6f) L2 = 1e-6f;
  for (int yy = y0; yy < y1; yy++) for (int xx = x0; xx < x1; xx++) {
    float px = xx + .5f - ax, py = yy + .5f - ay, t = clampf((px * dx + py * dy) / L2, 0, 1);
    float d = hypotf(px - t * dx, py - t * dy) - hw;
    float cov = clampf(.5f - d, 0, 1);
    if (cov > 0) px_over(&c->px[yy * c->w + xx], col, cov * alpha);
  }
}
static void fill_tri(Canvas *c, float ax, float ay, float bx, float by, float cx, float cy, u32 col, float alpha) {
  int x0 = clampi((int)fminf(ax, fminf(bx, cx)) - 1, 0, c->w), x1 = clampi((int)fmaxf(ax, fmaxf(bx, cx)) + 2, 0, c->w);
  int y0 = clampi((int)fminf(ay, fminf(by, cy)) - 1, 0, c->h), y1 = clampi((int)fmaxf(ay, fmaxf(by, cy)) + 2, 0, c->h);
  float area = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax); if (fabsf(area) < 1e-4f) return;
  for (int yy = y0; yy < y1; yy++) for (int xx = x0; xx < x1; xx++) {
    int hit = 0;
    for (int sy = 0; sy < 4; sy++) for (int sx = 0; sx < 4; sx++) {
      float px = xx + (sx + .5f) / 4, py = yy + (sy + .5f) / 4;
      float w0 = (bx - ax) * (py - ay) - (by - ay) * (px - ax), w1 = (cx - bx) * (py - by) - (cy - by) * (px - bx), w2 = (ax - cx) * (py - cy) - (ay - cy) * (px - cx);
      if (area > 0 ? (w0 >= 0 && w1 >= 0 && w2 >= 0) : (w0 <= 0 && w1 <= 0 && w2 <= 0)) hit++;
    }
    if (hit) px_over(&c->px[yy * c->w + xx], col, alpha * hit / 16.f);
  }
}
/* ring segment centred on angle a0 (radians, 0 = up) with half-angle ha; used for the Wi-Fi fan */
static void arc_aa(Canvas *c, float cx, float cy, float r, float sw, float ha, u32 col, float alpha) {
  int x0 = clampi((int)(cx - r - sw) - 1, 0, c->w), x1 = clampi((int)(cx + r + sw) + 2, 0, c->w);
  int y0 = clampi((int)(cy - r - sw) - 1, 0, c->h), y1 = clampi((int)(cy) + 2, 0, c->h);
  for (int yy = y0; yy < y1; yy++) for (int xx = x0; xx < x1; xx++) {
    float px = xx + .5f - cx, py = yy + .5f - cy;
    float ang = atan2f(px, -py); /* 0 up */
    float dr = fabsf(hypotf(px, py) - r) - sw / 2;
    float da = (fabsf(ang) - ha) * hypotf(px, py);
    float d = fmaxf(dr, da);
    float cov = clampf(.5f - d, 0, 1);
    if (cov > 0) px_over(&c->px[yy * c->w + xx], col, cov * alpha);
  }
}
static void cv_copy_rgb(Canvas *c, const u32 *src, int sw, int sh, int sx, int sy) { /* fill canvas from a big image */
  for (int y = 0; y < c->h; y++) {
    int yy = clampi(sy + y, 0, sh - 1);
    for (int x = 0; x < c->w; x++) c->px[y * c->w + x] = src[yy * sw + clampi(sx + x, 0, sw - 1)] | 0xFF000000u;
  }
}
/* blit premultiplied image */
static void blit_pm(Canvas *c, const u32 *img, int iw, int ih, int x, int y, float alpha) {
  for (int j = 0; j < ih; j++) {
    int yy = y + j; if (yy < 0 || yy >= c->h) continue;
    for (int i = 0; i < iw; i++) { int xx = x + i; if (xx < 0 || xx >= c->w) continue; px_over_pm(&c->px[yy * c->w + xx], img[j * iw + i], alpha); }
  }
}
/* alpha of img tinted with col */
static void blit_mask(Canvas *c, const u32 *img, int iw, int ih, int x, int y, u32 col, float alpha) {
  for (int j = 0; j < ih; j++) {
    int yy = y + j; if (yy < 0 || yy >= c->h) continue;
    for (int i = 0; i < iw; i++) { int xx = x + i; if (xx < 0 || xx >= c->w) continue; float a = CA(img[j * iw + i]) / 255.f * alpha; if (a > 0) px_over(&c->px[yy * c->w + xx], col, a); }
  }
}
static void box_blur(u32 *p, int w, int h, int r) {
  u32 *tmp = malloc((size_t)w * h * 4);
  for (int pass = 0; pass < 2; pass++) {
    for (int y = 0; y < h; y++) {
      int sr = 0, sg = 0, sb = 0, n = 2 * r + 1;
      for (int k = -r; k <= r; k++) { u32 q = p[y * w + clampi(k, 0, w - 1)]; sr += CR(q); sg += CG(q); sb += CB(q); }
      for (int x = 0; x < w; x++) {
        tmp[y * w + x] = RGBA(sr / n, sg / n, sb / n, 255);
        u32 a = p[y * w + clampi(x - r, 0, w - 1)], b = p[y * w + clampi(x + r + 1, 0, w - 1)];
        sr += CR(b) - CR(a); sg += CG(b) - CG(a); sb += CB(b) - CB(a);
      }
    }
    for (int x = 0; x < w; x++) {
      int sr = 0, sg = 0, sb = 0, n = 2 * r + 1;
      for (int k = -r; k <= r; k++) { u32 q = tmp[clampi(k, 0, h - 1) * w + x]; sr += CR(q); sg += CG(q); sb += CB(q); }
      for (int y = 0; y < h; y++) {
        p[y * w + x] = RGBA(sr / n, sg / n, sb / n, 255);
        u32 a = tmp[clampi(y - r, 0, h - 1) * w + x], b = tmp[clampi(y + r + 1, 0, h - 1) * w + x];
        sr += CR(b) - CR(a); sg += CG(b) - CG(a); sb += CB(b) - CB(a);
      }
    }
  }
  free(tmp);
}

/* ------------------------------------------------------------------ uploads */
static const unsigned char bayer4[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
static u16 *conv_buf; static size_t conv_cap;
/* premultiplied ARGB canvas region -> 16 bpp drawable (alpha ignored: canvas must be opaque there), dithered */
static void put16(Drawable d, Canvas *c, int sx, int sy, int w, int h, int dx, int dy) {
  if (w <= 0 || h <= 0) return;
  int pw = (w + 1) & ~1; /* scanlines padded to 32 bits */
  size_t need = (size_t)pw * h;
  if (need > conv_cap) { free(conv_buf); conv_cap = need; conv_buf = malloc(need * 2); }
  for (int y = 0; y < h; y++) {
    const u32 *s = c->px + (size_t)(sy + y) * c->w + sx; u16 *o = conv_buf + (size_t)y * pw;
    for (int x = 0; x < w; x++) {
      u32 p = s[x]; int t = bayer4[((sy + y) & 3) * 4 + ((sx + x) & 3)];
      int r = CR(p) + (t >> 1), g = CG(p) + (t >> 2), b = CB(p) + (t >> 1);
      r = r > 255 ? 255 : r; g = g > 255 ? 255 : g; b = b > 255 ? 255 : b;
      o[x] = (u16)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
    }
  }
  XImage *im = XCreateImage(dpy, vis, 16, ZPixmap, 0, (char *)conv_buf, pw, h, 16, pw * 2);
  XPutImage(dpy, d, gc16, im, 0, 0, dx, dy, w, h);
  im->data = 0; XFree(im);
}
static void put32(Drawable d, Canvas *c, int sx, int sy, int w, int h, int dx, int dy) {
  if (w <= 0 || h <= 0) return;
  XImage *im = XCreateImage(dpy, avis, 32, ZPixmap, 0, (char *)c->px, c->w, c->h, 32, c->w * 4);
  XPutImage(dpy, d, gc32, im, sx, sy, dx, dy, w, h);
  im->data = 0; XFree(im);
}
/* server-side picture from a canvas (ARGB) */
typedef struct { Pixmap pm; Picture pic; int w, h; } Pic;
static void pic_free(Pic *p) { if (p->pic) XRenderFreePicture(dpy, p->pic); if (p->pm) XFreePixmap(dpy, p->pm); p->pic = 0; p->pm = 0; p->w = p->h = 0; }
static void pic_alloc(Pic *p, int w, int h, int argb) {
  if (p->pm && p->w == w && p->h == h) return;
  pic_free(p);
  p->pm = XCreatePixmap(dpy, root, maxi(w, 1), maxi(h, 1), argb ? 32 : depth); p->w = w; p->h = h;
  p->pic = XRenderCreatePicture(dpy, p->pm, argb ? fmt_argb : fmt_rgb, 0, 0);
}
static void pic_from_canvas(Pic *p, Canvas *c, int argb) {
  pic_alloc(p, c->w, c->h, argb);
  if (argb) put32(p->pm, c, 0, 0, c->w, c->h, 0, 0); else put16(p->pm, c, 0, 0, c->w, c->h, 0, 0);
}
static Picture solid_pic(u32 argb_pm) { /* 1x1 repeating premultiplied colour */
  Pixmap pm = XCreatePixmap(dpy, root, 1, 1, 32);
  XRenderPictureAttributes pa; pa.repeat = RepeatNormal;
  Picture p = XRenderCreatePicture(dpy, pm, fmt_argb, CPRepeat, &pa);
  XRenderColor c = {CR(argb_pm) * 257, CG(argb_pm) * 257, CB(argb_pm) * 257, CA(argb_pm) * 257};
  XRenderFillRectangle(dpy, PictOpSrc, p, &c, 0, 0, 1, 1);
  XFreePixmap(dpy, pm); return p;
}
static Picture alpha_pics[33]; /* solid A8 masks for 0..32/32 opacity */
static Picture alpha_mask(float a) {
  int k = clampi((int)(a * 32 + .5f), 0, 32);
  if (!alpha_pics[k]) {
    Pixmap pm = XCreatePixmap(dpy, root, 1, 1, 8);
    XRenderPictureAttributes pa; pa.repeat = RepeatNormal;
    alpha_pics[k] = XRenderCreatePicture(dpy, pm, fmt_a8, CPRepeat, &pa);
    XRenderColor c = {0, 0, 0, (unsigned short)(k * 65535 / 32)};
    XRenderFillRectangle(dpy, PictOpSrc, alpha_pics[k], &c, 0, 0, 1, 1);
    XFreePixmap(dpy, pm);
  }
  return alpha_pics[k];
}

/* ------------------------------------------------------------------ text (Xft, drawn on pixmaps after uploads) */
static XftDraw *xd16, *xd32;
typedef struct { char spec[96]; XftFont *f; } FontC;
static FontC fonts[32]; static int nfonts;
static XftFont *font(const char *spec) {
  for (int i = 0; i < nfonts; i++) if (!strcmp(fonts[i].spec, spec)) return fonts[i].f;
  XftFont *f = XftFontOpenName(dpy, scr, spec); if (!f) f = XftFontOpenName(dpy, scr, "sans:pixelsize=14");
  if (nfonts < 32) { snprintf(fonts[nfonts].spec, sizeof fonts[0].spec, "%s", spec); fonts[nfonts].f = f; nfonts++; }
  return f;
}
#define FNT(px, w) font("Inter Variable:pixelsize=" #px ":weight=" #w)
/* weights: 80 regular, 100 medium, 180 semibold, 200 bold (fontconfig scale) */
static int text_w(XftFont *f, const char *s) { XGlyphInfo gi; XftTextExtentsUtf8(dpy, f, (const FcChar8 *)s, strlen(s), &gi); return gi.xOff; }
static XftDraw *xd_for(Drawable d, int argb) {
  XftDraw **x = argb ? &xd32 : &xd16;
  if (!*x) *x = argb ? XftDrawCreate(dpy, d, avis, acmap) : XftDrawCreate(dpy, d, vis, cmap);
  else XftDrawChange(*x, d);
  return *x;
}
static void text_at(Drawable d, int argb, XftFont *f, int x, int y, u32 col, float alpha, const char *s) { /* y = baseline */
  XftDraw *xd = xd_for(d, argb);
  XRenderColor rc = {CR(col) * 257, CG(col) * 257, CB(col) * 257, (unsigned short)(clampf(alpha, 0, 1) * 65535)};
  XftColor c; XftColorAllocValue(dpy, argb ? avis : vis, argb ? acmap : cmap, &rc, &c);
  XftDrawStringUtf8(xd, &c, f, x, y, (const FcChar8 *)s, strlen(s));
  XftColorFree(dpy, argb ? avis : vis, argb ? acmap : cmap, &c);
}
static int baseline_mid(XftFont *f, int cy) { return cy + (f->ascent - f->descent) / 2; }
static void ellipsize(XftFont *f, const char *in, char *out, int outn, int maxw) {
  snprintf(out, outn, "%s", in);
  if (text_w(f, out) <= maxw) return;
  int n = strlen(out);
  while (n > 1) {
    n--; while (n > 0 && (out[n] & 0xC0) == 0x80) n--;
    out[n] = 0; char t[300]; snprintf(t, sizeof t, "%s\xE2\x80\xA6", out);
    if (text_w(f, t) <= maxw) { snprintf(out, outn, "%s", t); return; }
  }
}

/* ------------------------------------------------------------------ images */
/* load + scale a PNG to S x S premultiplied ARGB; returns 0 if missing */
static u32 *load_scaled(const char *path, int S, int keep_aspect) {
  Imlib_Image im = imlib_load_image(path); if (!im) return 0;
  imlib_context_set_image(im); imlib_context_set_anti_alias(1);
  int iw = imlib_image_get_width(), ih = imlib_image_get_height();
  int tw = S, th = S;
  if (keep_aspect) { if (iw > ih) th = S * ih / iw; else tw = S * iw / ih; }
  Imlib_Image sc = imlib_create_cropped_scaled_image(0, 0, iw, ih, tw, th);
  int has_alpha = imlib_image_has_alpha();
  imlib_free_image(); imlib_context_set_image(sc);
  const u32 *d = imlib_image_get_data_for_reading_only();
  u32 *px = calloc((size_t)S * S, 4);
  int ox = (S - tw) / 2, oy = (S - th) / 2;
  for (int y = 0; y < th; y++) for (int x = 0; x < tw; x++) {
    u32 p = d[y * tw + x]; int a = has_alpha ? CA(p) : 255;
    px[(y + oy) * S + x + ox] = RGBA(CR(p) * a / 255, CG(p) * a / 255, CB(p) * a / 255, a);
  }
  imlib_free_image();
  return px;
}
/* whole image as opaque 0xFFrrggbb buffer, scaled to w x h */
static u32 *load_rgb(const char *path, int w, int h) {
  Imlib_Image im = imlib_load_image(path); if (!im) return 0;
  imlib_context_set_image(im); imlib_context_set_anti_alias(1);
  int iw = imlib_image_get_width(), ih = imlib_image_get_height();
  Imlib_Image sc = im;
  if (iw != w || ih != h) { sc = imlib_create_cropped_scaled_image(0, 0, iw, ih, w, h); imlib_free_image(); imlib_context_set_image(sc); }
  u32 *px = malloc((size_t)w * h * 4); memcpy(px, imlib_image_get_data_for_reading_only(), (size_t)w * h * 4);
  for (int i = 0; i < w * h; i++) px[i] |= 0xFF000000u;
  imlib_free_image(); return px;
}
/* mono glyph PNGs from the previous shell (alpha masks) */
typedef struct { char name[24]; int size; u32 *px; } GlyphC;
static GlyphC glyphs[64]; static int nglyphs;
static u32 *glyph(const char *name, int size) {
  for (int i = 0; i < nglyphs; i++) if (glyphs[i].size == size && !strcmp(glyphs[i].name, name)) return glyphs[i].px;
  char p[256]; snprintf(p, sizeof p, UI "/assets/glyphs/%s.png", name);
  u32 *px = load_scaled(p, size, 1); if (!px) px = calloc(size * size, 4);
  if (nglyphs < 64) { snprintf(glyphs[nglyphs].name, 24, "%s", name); glyphs[nglyphs].size = size; glyphs[nglyphs].px = px; nglyphs++; }
  return px;
}
static void draw_glyph(Canvas *c, const char *name, int size, int cx, int cy, u32 col, float a) {
  blit_mask(c, glyph(name, size), size, size, cx - size / 2, cy - size / 2, col, a);
}

/* ------------------------------------------------------------------ procedural glyphs (menu bar / CC) */
static void g_wifi(Canvas *c, float cx, float by, float s, int level, u32 col, float a) { /* by = bottom point y */
  float ha = 0.80f;
  fill_circle(c, cx, by - s * .12f, s * .12f, col, a);
  for (int i = 1; i <= 3; i++) arc_aa(c, cx, by - s * .1f, s * (.12f + .29f * i), s * .15f, ha, col, a * (level >= i ? 1 : .3f));
}
static void g_battery(Canvas *c, float x, float cy, int pct, int chg, u32 col, float a) {
  float bw = 25, bh = 12, y = cy - bh / 2;
  stroke_rr(c, x, y, bw, bh, 3.5f, 1.1f, col, a * .5f);
  fill_rr(c, x + bw + 1, cy - 2.2f, 1.8f, 4.4f, .9f, col, a * .5f);
  u32 fc = chg ? 0x30D158 : (pct >= 0 && pct <= 20 ? 0xFF453A : col);
  float fw = (bw - 4) * clampf((pct < 0 ? 50 : pct) / 100.f, .06f, 1);
  fill_rr(c, x + 2, y + 2, fw, bh - 4, 1.8f, fc, a);
  if (chg) { /* bolt */
    float bx = x + bw / 2, s = 5.2f;
    line_aa(c, bx + s * .3f, cy - s, bx - s * .35f, cy + s * .1f, 1.6f, col == 0xFFFFFF ? 0x000000 : 0xFFFFFF, a);
    line_aa(c, bx - s * .35f, cy + s * .1f, bx + s * .35f, cy - s * .1f, 1.6f, col == 0xFFFFFF ? 0x000000 : 0xFFFFFF, a);
    line_aa(c, bx + s * .35f, cy - s * .1f, bx - s * .3f, cy + s, 1.6f, col == 0xFFFFFF ? 0x000000 : 0xFFFFFF, a);
  }
}
static void g_cc(Canvas *c, float cx, float cy, u32 col, float a) { /* Control Center: two toggle pills */
  stroke_rr(c, cx - 8, cy - 7, 16, 6.5f, 3.25f, 1.3f, col, a); fill_circle(c, cx - 4.6f, cy - 3.75f, 2.1f, col, a);
  stroke_rr(c, cx - 8, cy + .5f, 16, 6.5f, 3.25f, 1.3f, col, a); fill_circle(c, cx + 4.6f, cy + 3.75f, 2.1f, col, a);
}
static void g_search(Canvas *c, float cx, float cy, float s, u32 col, float a) {
  ring(c, cx - s * .12f, cy - s * .12f, s * .3f, s * .11f, col, a);
  line_aa(c, cx + s * .1f, cy + s * .1f, cx + s * .38f, cy + s * .38f, s * .13f, col, a);
}
static void g_speaker(Canvas *c, float cx, float cy, float s, int level, u32 col, float a) {
  float x0 = cx - s * .42f;
  fill_rr(c, x0, cy - s * .13f, s * .17f, s * .26f, 1.2f, col, a);
  float c0 = x0 + s * .14f, cw = s * .24f;
  for (int yy = clampi((int)(cy - s * .4f), 0, c->h); yy < clampi((int)(cy + s * .4f) + 1, 0, c->h); yy++)
    for (int xx = clampi((int)c0, 0, c->w); xx < clampi((int)(c0 + cw) + 1, 0, c->w); xx++) {
      float rel = clampf((xx + .5f - c0) / cw, 0, 1), hh = s * .13f + rel * s * .24f;
      float d = fmaxf(fabsf(yy + .5f - cy) - hh, (xx + .5f) - (c0 + cw));
      float cov = clampf(.5f - d, 0, 1); if (cov > 0) px_over(&c->px[yy * c->w + xx], col, a * cov);
    }
  if (level <= 0) {
    line_aa(c, cx + s * .14f, cy - s * .14f, cx + s * .40f, cy + s * .14f, s * .08f, col, a);
    line_aa(c, cx + s * .40f, cy - s * .14f, cx + s * .14f, cy + s * .14f, s * .08f, col, a); return;
  }
  for (int i = 1; i <= 3; i++) {
    float r = s * (.06f + .13f * i), ox = cx - s * .02f;
    for (int yy = clampi((int)(cy - r - 2), 0, c->h); yy < clampi((int)(cy + r + 2), 0, c->h); yy++)
      for (int xx = clampi((int)ox, 0, c->w); xx < clampi((int)(ox + r + 3), 0, c->w); xx++) {
        float px = xx + .5f - ox, py = yy + .5f - cy; if (fabsf(atan2f(py, px)) > .9f) continue;
        float d = fabsf(hypotf(px, py) - r) - s * .045f; float cov = clampf(.5f - d, 0, 1);
        if (cov > 0) px_over(&c->px[yy * c->w + xx], col, a * cov * (level >= i * 33 - 25 ? 1 : .3f));
      }
  }
}
static void g_bt(Canvas *c, float cx, float cy, float s, u32 col, float a) {
  float h = s * .42f, w = s * .2f, lw = s * .08f;
  line_aa(c, cx, cy - h, cx, cy + h, lw, col, a);
  line_aa(c, cx, cy - h, cx + w, cy - h / 2, lw, col, a); line_aa(c, cx + w, cy - h / 2, cx - w, cy + h / 2, lw, col, a);
  line_aa(c, cx, cy + h, cx + w, cy + h / 2, lw, col, a); line_aa(c, cx + w, cy + h / 2, cx - w, cy - h / 2, lw, col, a);
}
static void g_logo(Canvas *c, float cx, float cy, float s, u32 col, float a) { /* system menu mark: a four-point sparkle */
  int x0 = clampi((int)(cx - s), 0, c->w), x1 = clampi((int)(cx + s) + 1, 0, c->w);
  for (int yy = clampi((int)(cy - s), 0, c->h); yy < clampi((int)(cy + s) + 1, 0, c->h); yy++) for (int xx = x0; xx < x1; xx++) {
    float px = fabsf(xx + .5f - cx) / (s * .5f), py = fabsf(yy + .5f - cy) / (s * .5f);
    float k = powf(px, .55f) + powf(py, .55f); /* astroid-ish star */
    float d = (k - 1) * s * .35f; float cov = clampf(.5f - d, 0, 1);
    if (cov > 0) px_over(&c->px[yy * c->w + xx], col, a * cov);
  }
}
static void g_chevron(Canvas *c, float cx, float cy, float s, int dir, u32 col, float a) { /* dir 0 right, 1 down */
  if (dir == 0) { line_aa(c, cx - s * .2f, cy - s * .4f, cx + s * .2f, cy, s * .16f, col, a); line_aa(c, cx + s * .2f, cy, cx - s * .2f, cy + s * .4f, s * .16f, col, a); }
  else { line_aa(c, cx - s * .4f, cy - s * .2f, cx, cy + s * .2f, s * .16f, col, a); line_aa(c, cx, cy + s * .2f, cx + s * .4f, cy - s * .2f, s * .16f, col, a); }
}
static void g_sun(Canvas *c, float cx, float cy, float s, u32 col, float a) {
  fill_circle(c, cx, cy, s * .2f, col, a);
  for (int i = 0; i < 8; i++) { float an = i * 3.14159f / 4; line_aa(c, cx + cosf(an) * s * .32f, cy + sinf(an) * s * .32f, cx + cosf(an) * s * .44f, cy + sinf(an) * s * .44f, s * .08f, col, a); }
}
static void g_moon(Canvas *c, float cx, float cy, float s, u32 col, float a) {
  int x0 = clampi((int)(cx - s), 0, c->w), x1 = clampi((int)(cx + s), 0, c->w);
  for (int yy = clampi((int)(cy - s), 0, c->h); yy < clampi((int)(cy + s), 0, c->h); yy++) for (int xx = x0; xx < x1; xx++) {
    float d1 = hypotf(xx + .5f - cx, yy + .5f - cy) - s * .38f, d2 = hypotf(xx + .5f - cx - s * .2f, yy + .5f - cy + s * .16f) - s * .3f;
    float d = fmaxf(d1, -d2); float cov = clampf(.5f - d, 0, 1); if (cov > 0) px_over(&c->px[yy * c->w + xx], col, a * cov);
  }
}
static void g_plane(Canvas *c, float cx, float cy, float s, u32 col, float a) {
  line_aa(c, cx, cy - s * .42f, cx, cy + s * .36f, s * .1f, col, a);
  line_aa(c, cx - s * .4f, cy + s * .06f, cx, cy - s * .14f, s * .09f, col, a); line_aa(c, cx + s * .4f, cy + s * .06f, cx, cy - s * .14f, s * .09f, col, a);
  line_aa(c, cx - s * .18f, cy + s * .42f, cx, cy + s * .3f, s * .08f, col, a); line_aa(c, cx + s * .18f, cy + s * .42f, cx, cy + s * .3f, s * .08f, col, a);
}
static void g_keyboard(Canvas *c, float cx, float cy, float s, u32 col, float a) {
  stroke_rr(c, cx - s * .45f, cy - s * .28f, s * .9f, s * .56f, s * .08f, s * .07f, col, a);
  for (int r = 0; r < 2; r++) for (int i = 0; i < 5; i++) fill_rr(c, cx - s * .33f + i * s * .15f, cy - s * .16f + r * s * .14f, s * .08f, s * .08f, 1, col, a);
  fill_rr(c, cx - s * .2f, cy + s * .12f, s * .4f, s * .07f, 1, col, a);
}
static void g_lock(Canvas *c, float cx, float cy, float s, u32 col, float a) {
  fill_rr(c, cx - s * .3f, cy - s * .05f, s * .6f, s * .45f, s * .08f, col, a);
  ring(c, cx, cy - s * .12f, s * .19f, s * .08f, col, a);
}
static void g_camera(Canvas *c, float cx, float cy, float s, u32 col, float a) { /* screenshot: dashed frame + dot */
  float h = s * .38f;
  for (int i = 0; i < 4; i++) { float sx = i & 1 ? 1 : -1, sy = i & 2 ? 1 : -1;
    line_aa(c, cx + sx * h, cy + sy * h, cx + sx * h * .45f, cy + sy * h, s * .08f, col, a);
    line_aa(c, cx + sx * h, cy + sy * h, cx + sx * h, cy + sy * h * .45f, s * .08f, col, a); }
  fill_circle(c, cx, cy, s * .12f, col, a);
}
static void g_grid(Canvas *c, float cx, float cy, float s, u32 col, float a) { /* mission control: 3 tiles */
  fill_rr(c, cx - s * .44f, cy - s * .32f, s * .4f, s * .28f, 2, col, a); fill_rr(c, cx + s * .04f, cy - s * .32f, s * .4f, s * .28f, 2, col, a);
  fill_rr(c, cx - s * .24f, cy + s * .06f, s * .48f, s * .28f, 2, col, a);
}

/* ------------------------------------------------------------------ minimal JSON */
typedef struct J { int t; char *k, *s; double n; struct J *a; int na; } J; /* t: 0 null 1 bool 2 num 3 str 4 arr 5 obj */
static const char *jp_ws(const char *p) { while (*p && isspace((unsigned char)*p)) p++; return p; }
static const char *jp_str(const char *p, char **out) {
  size_t cap = 32, n = 0; char *b = malloc(cap); p++;
  while (*p && *p != '"') {
    char ch = *p++;
    if (ch == '\\' && *p) {
      ch = *p++;
      if (ch == 'n') ch = '\n'; else if (ch == 't') ch = '\t'; else if (ch == 'r') ch = '\r';
      else if (ch == 'u') { unsigned v = 0; for (int i = 0; i < 4 && *p; i++, p++) v = v * 16 + (isdigit((unsigned char)*p) ? *p - '0' : (tolower(*p) - 'a' + 10));
        char u8[4]; int m = 0; if (v < 0x80) u8[m++] = v; else if (v < 0x800) { u8[m++] = 0xC0 | (v >> 6); u8[m++] = 0x80 | (v & 63); } else { u8[m++] = 0xE0 | (v >> 12); u8[m++] = 0x80 | ((v >> 6) & 63); u8[m++] = 0x80 | (v & 63); }
        for (int i = 0; i < m; i++) { if (n + 2 > cap) b = realloc(b, cap *= 2); b[n++] = u8[i]; } continue; }
    }
    if (n + 2 > cap) b = realloc(b, cap *= 2);
    b[n++] = ch;
  }
  b[n] = 0; *out = b; return *p ? p + 1 : p;
}
static const char *jp_val(const char *p, J *v) {
  memset(v, 0, sizeof *v); p = jp_ws(p);
  if (*p == '"') { v->t = 3; return jp_str(p, &v->s); }
  if (*p == '{' || *p == '[') {
    int obj = *p == '{'; v->t = obj ? 5 : 4; p++;
    int cap = 0;
    for (;;) {
      p = jp_ws(p); if (*p == ',') { p++; continue; }
      if (!*p || *p == '}' || *p == ']') { if (*p) p++; break; }
      char *key = 0;
      if (obj) { if (*p != '"') { p++; continue; } p = jp_str(p, &key); p = jp_ws(p); if (*p == ':') p++; }
      if (v->na == cap) { cap = cap ? cap * 2 : 8; v->a = realloc(v->a, cap * sizeof(J)); }
      p = jp_val(p, &v->a[v->na]); v->a[v->na].k = key; v->na++;
    }
    return p;
  }
  if (!strncmp(p, "true", 4)) { v->t = 1; v->n = 1; return p + 4; }
  if (!strncmp(p, "false", 5)) { v->t = 1; return p + 5; }
  if (!strncmp(p, "null", 4)) return p + 4;
  char *e; v->n = strtod(p, &e); v->t = 2; if (e == p) return p + (*p ? 1 : 0); return e;
}
static void j_free(J *v) { for (int i = 0; i < v->na; i++) j_free(&v->a[i]); free(v->a); free(v->k); free(v->s); memset(v, 0, sizeof *v); }
static J *j_get(J *o, const char *k) { if (!o || o->t != 5) return 0; for (int i = 0; i < o->na; i++) if (o->a[i].k && !strcmp(o->a[i].k, k)) return &o->a[i]; return 0; }
static const char *j_str(J *o, const char *k, const char *def) { J *v = j_get(o, k); return v && v->t == 3 ? v->s : def; }
static int j_bool(J *o, const char *k) { J *v = j_get(o, k); return v && (v->t == 1 || v->t == 2) && v->n != 0; }
static char *slurp(const char *path, long *len) {
  FILE *f = fopen(path, "r"); if (!f) return 0;
  fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
  if (n < 0 || n > 4 << 20) { fclose(f); return 0; }
  char *b = malloc(n + 1); n = fread(b, 1, n, f); b[n] = 0; fclose(f); if (len) *len = n; return b;
}
static int j_load(const char *path, J *out) {
  char *b = slurp(path, 0); if (!b) return 0;
  jp_val(b, out); free(b); return out->t == 4 || out->t == 5;
}

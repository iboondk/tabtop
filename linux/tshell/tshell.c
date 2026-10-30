/*
 * tshell — TabletOS "Glass" shell (iPadOS-26-style) for a 1280x800 RGB565 X11 tablet.
 * One small Xlib/Imlib2/Xft process drawing: home screen (desktop), status bar,
 * dock, home indicator, App Library + search + keyboard, Control Center, lock
 * screen, quick-action menu, and rounding of floating window frames (SHAPE).
 *
 * No compositor: "Liquid Glass" is computed once per surface on the CPU from a
 * blurred copy of the wallpaper (or of a screen grab for Control Center), then
 * blitted as an opaque pixmap. Build (inside the Alpine chroot):
 *   tcc -nostdlib -I/usr/include -I/usr/include/freetype2 -o tshell \
 *     /usr/lib/crt1.o /usr/lib/crti.o tshell.c -L/usr/lib -lX11 -lXext -lXft \
 *     -lImlib2 -lm -lc /usr/lib/crtn.o
 * Usage: tshell [--lock]          run the shell
 *        tshell ctl <cmd> [arg]   send home|cc|lock|library|reload|launch <id>
 */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/extensions/shape.h>
#include <X11/Xft/Xft.h>
#include <Imlib2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/select.h>
#include <sys/wait.h>

#define UI "/root/ui"
#define FIFO "/tmp/tshell.fifo"
#define SW 1280
#define SH 800
#define BAR_H 30
#define HOMEBAR_H 18
#define MAXAPPS 96
#define MAXCLI 64

typedef unsigned int u32;
static Display *dpy; static int scr; static Window root; static Visual *vis; static Colormap cmap; static int depth;
static Atom A_NET_WM_STATE_MODAL, A_NET_CLIENT_LIST, A_NET_ACTIVE, A_NET_WM_STATE, A_NET_WM_STATE_HIDDEN, A_NET_WM_TYPE, A_NET_WM_TYPE_NORMAL,
  A_NET_WM_TYPE_DIALOG, A_NET_WM_TYPE_DOCK, A_NET_WM_TYPE_DESKTOP, A_NET_WM_NAME, A_UTF8, A_NET_WM_PID, A_NET_CLOSE,
  A_WM_CHANGE_STATE, A_STRUT, A_STRUT_P, A_NET_WORKAREA, A_NET_FRAME_EXTENTS, A_NET_WM_STATE_ABOVE, A_NET_WM_STATE_SKIP_TB,
  A_NET_WM_STATE_SKIP_PG, A_NET_WM_STATE_MAXV, A_NET_WM_STATE_FULLSCREEN, A_WM_STATE;

/* monotonic: animations run on wall time and drop frames instead of slowing down */
static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6; }
static int clampi(int v, int a, int b) { return v < a ? a : v > b ? b : v; }
static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

/* ------------------------------------------------------------------ canvas */
typedef struct { int w, h; u32 *px; } Canvas;
static Canvas cv_new(int w, int h) { Canvas c; c.w = w; c.h = h; c.px = calloc((size_t)w * h, 4); return c; }
static void cv_free(Canvas *c) { free(c->px); c->px = 0; }
#define CA(p) ((p) >> 24)
#define CR(p) (((p) >> 16) & 255)
#define CG(p) (((p) >> 8) & 255)
#define CB(p) ((p) & 255)
#define RGBA(r, g, b, a) (((u32)(a) << 24) | ((u32)(r) << 16) | ((u32)(g) << 8) | (u32)(b))

static void cv_copy_from(Canvas *c, const u32 *src, int sw, int sx, int sy) { /* fill canvas from screen-sized buffer */
  for (int y = 0; y < c->h; y++) {
    int yy = clampi(sy + y, 0, SH - 1);
    if (sx >= 0 && sx + c->w <= sw) memcpy(c->px + y * c->w, src + yy * sw + sx, c->w * 4);
    else for (int x = 0; x < c->w; x++) c->px[y * c->w + x] = src[yy * sw + clampi(sx + x, 0, sw - 1)];
  }
}
static inline void blend_px(u32 *d, float r, float g, float b, float a) {
  if (a <= 0) return; if (a > 1) a = 1;
  u32 p = *d; float ia = 1 - a;
  int rr = (int)(CR(p) * ia + r * a + .5f), gg = (int)(CG(p) * ia + g * a + .5f), bb = (int)(CB(p) * ia + b * a + .5f);
  *d = RGBA(clampi(rr, 0, 255), clampi(gg, 0, 255), clampi(bb, 0, 255), 255);
}
/* signed distance to a rounded rect with "continuous" (superellipse-ish) corners. negative inside */
static float sdf_rr(float px, float py, float x, float y, float w, float h, float r) {
  float hw = w * .5f, hh = h * .5f, cx = x + hw, cy = y + hh;
  if (r > hw) r = hw; if (r > hh) r = hh;
  float qx = fabsf(px - cx) - (hw - r), qy = fabsf(py - cy) - (hh - r);
  if (qx > 0 && qy > 0) {
    const float n = 2.6f; /* >2: continuous-curvature look */
    float k = powf(powf(qx, n) + powf(qy, n), 1.f / n);
    return k - r;
  }
  return (qx > qy ? qx : qy) - r;
}
static void fill_rr(Canvas *c, float x, float y, float w, float h, float r, u32 col, float alpha) {
  int x0 = clampi((int)floorf(x) - 1, 0, c->w), x1 = clampi((int)ceilf(x + w) + 1, 0, c->w);
  int y0 = clampi((int)floorf(y) - 1, 0, c->h), y1 = clampi((int)ceilf(y + h) + 1, 0, c->h);
  float a0 = alpha;
  for (int yy = y0; yy < y1; yy++) for (int xx = x0; xx < x1; xx++) {
    float d = sdf_rr(xx + .5f, yy + .5f, x, y, w, h, r);
    float cov = clampf(.5f - d, 0, 1);
    if (cov > 0) blend_px(&c->px[yy * c->w + xx], CR(col), CG(col), CB(col), cov * a0);
  }
}
static void stroke_rr(Canvas *c, float x, float y, float w, float h, float r, float sw, u32 col, float alpha) {
  int x0 = clampi((int)x - 1, 0, c->w), x1 = clampi((int)(x + w) + 2, 0, c->w);
  int y0 = clampi((int)y - 1, 0, c->h), y1 = clampi((int)(y + h) + 2, 0, c->h);
  for (int yy = y0; yy < y1; yy++) for (int xx = x0; xx < x1; xx++) {
    float d = sdf_rr(xx + .5f, yy + .5f, x, y, w, h, r);
    float cov = clampf(.5f - d, 0, 1) * clampf(.5f + d + sw, 0, 1);
    if (cov > 0) blend_px(&c->px[yy * c->w + xx], CR(col), CG(col), CB(col), cov * alpha);
  }
}
static void shadow_rr(Canvas *c, float x, float y, float w, float h, float r, float sigma, float alpha) {
  int m = (int)(sigma * 3) + 2;
  int x0 = clampi((int)x - m, 0, c->w), x1 = clampi((int)(x + w) + m, 0, c->w);
  int y0 = clampi((int)y - m, 0, c->h), y1 = clampi((int)(y + h) + m, 0, c->h);
  for (int yy = y0; yy < y1; yy++) for (int xx = x0; xx < x1; xx++) {
    float d = sdf_rr(xx + .5f, yy + .5f, x, y, w, h, r);
    float a = d <= 0 ? alpha : alpha * expf(-(d * d) / (2 * sigma * sigma));
    if (a > 0.004f) blend_px(&c->px[yy * c->w + xx], 0, 0, 0, a);
  }
}
/* Liquid-glass panel. src = blurred backdrop (screen sized), offset maps canvas->screen */
typedef struct { float tr, tg, tb, ta, sat, rim, inner, spec, dark; } Glass;
static const Glass G_LIGHT = {255, 255, 255, .34f, 1.35f, .85f, .30f, .16f, 0};
static const Glass G_CLEAR = {255, 255, 255, .14f, 1.40f, .70f, .22f, .14f, 0};
static const Glass G_DARK = {10, 22, 30, .30f, 1.25f, .40f, .10f, .07f, 0};
static const Glass G_MENU = {248, 248, 250, .80f, 1.10f, .95f, .25f, .06f, 0};
static const Glass G_BAR = {246, 246, 248, .86f, 1.10f, 0, 0, 0, 0};
static const Glass G_KBD = {214, 216, 222, .70f, 1.05f, .80f, .15f, .05f, 0};
static void glass_rr(Canvas *c, const u32 *src, int ox, int oy, float x, float y, float w, float h, float r, const Glass *g) {
  int x0 = clampi((int)x - 1, 0, c->w), x1 = clampi((int)(x + w) + 2, 0, c->w);
  int y0 = clampi((int)y - 1, 0, c->h), y1 = clampi((int)(y + h) + 2, 0, c->h);
  for (int yy = y0; yy < y1; yy++) {
    int sy = clampi(oy + yy, 0, SH - 1);
    float fy = (yy - y) / h; /* 0 top .. 1 bottom */
    for (int xx = x0; xx < x1; xx++) {
      float d = sdf_rr(xx + .5f, yy + .5f, x, y, w, h, r);
      float cov = clampf(.5f - d, 0, 1);
      if (cov <= 0) continue;
      u32 s = src[sy * SW + clampi(ox + xx, 0, SW - 1)];
      float R = CR(s), G = CG(s), B = CB(s), L = .3f * R + .59f * G + .11f * B;
      R = L + (R - L) * g->sat; G = L + (G - L) * g->sat; B = L + (B - L) * g->sat;
      R = R * (1 - g->ta) + g->tr * g->ta; G = G * (1 - g->ta) + g->tg * g->ta; B = B * (1 - g->ta) + g->tb * g->ta;
      float sp = g->spec * (1 - fy) * (1 - fy) * 255; R += sp; G += sp; B += sp;
      float e = expf(d / 5.f) * g->inner; /* d<=0: brighter near the edge (lens) */
      R += (255 - R) * e; G += (255 - G) * e; B += (255 - B) * e;
      float rimd = fabsf(d + .9f);
      if (rimd < 1.1f && g->rim > 0) {
        float dir = clampf(1.15f - fy * 1.1f, .35f, 1.f);
        float ra = g->rim * (1.1f - rimd) / 1.1f * dir;
        R += (255 - R) * ra; G += (255 - G) * ra; B += (255 - B) * ra;
      }
      blend_px(&c->px[yy * c->w + xx], clampf(R, 0, 255), clampf(G, 0, 255), clampf(B, 0, 255), cov);
    }
  }
}
/* blend an ARGB (non premultiplied) image */
static void blit_argb(Canvas *c, const u32 *img, int iw, int ih, int x, int y, float alpha) {
  for (int j = 0; j < ih; j++) {
    int yy = y + j; if (yy < 0 || yy >= c->h) continue;
    for (int i = 0; i < iw; i++) {
      int xx = x + i; if (xx < 0 || xx >= c->w) continue;
      u32 p = img[j * iw + i]; float a = CA(p) / 255.f * alpha;
      if (a > 0) blend_px(&c->px[yy * c->w + xx], CR(p), CG(p), CB(p), a);
    }
  }
}
/* tint a glyph (alpha mask from image alpha) */
static void blit_mask(Canvas *c, const u32 *img, int iw, int ih, int x, int y, u32 col, float alpha) {
  for (int j = 0; j < ih; j++) {
    int yy = y + j; if (yy < 0 || yy >= c->h) continue;
    for (int i = 0; i < iw; i++) {
      int xx = x + i; if (xx < 0 || xx >= c->w) continue;
      float a = CA(img[j * iw + i]) / 255.f * alpha;
      if (a > 0) blend_px(&c->px[yy * c->w + xx], CR(col), CG(col), CB(col), a);
    }
  }
}
static void darken(Canvas *c, int x, int y, int w, int h, float a) {
  for (int j = clampi(y, 0, c->h); j < clampi(y + h, 0, c->h); j++)
    for (int i = clampi(x, 0, c->w); i < clampi(x + w, 0, c->w); i++) blend_px(&c->px[j * c->w + i], 0, 0, 0, a);
}

/* fast blur of a screen-sized buffer: downscale x4, 3x box blur, upscale (bilinear) */
static void box_blur(u32 *p, int w, int h, int r) {
  u32 *tmp = malloc((size_t)w * h * 4);
  for (int pass = 0; pass < 2; pass++) {
    for (int y = 0; y < h; y++) { /* horizontal into tmp */
      int sr = 0, sg = 0, sb = 0, n = 2 * r + 1;
      for (int k = -r; k <= r; k++) { u32 q = p[y * w + clampi(k, 0, w - 1)]; sr += CR(q); sg += CG(q); sb += CB(q); }
      for (int x = 0; x < w; x++) {
        tmp[y * w + x] = RGBA(sr / n, sg / n, sb / n, 255);
        u32 a = p[y * w + clampi(x - r, 0, w - 1)], b = p[y * w + clampi(x + r + 1, 0, w - 1)];
        sr += CR(b) - CR(a); sg += CG(b) - CG(a); sb += CB(b) - CB(a);
      }
    }
    for (int x = 0; x < w; x++) { /* vertical back */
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
static u32 *blur_screen(Imlib_Image full, int scale_div, int radius) {
  int w = SW / scale_div, h = SH / scale_div;
  imlib_context_set_image(full);
  imlib_context_set_anti_alias(1);
  Imlib_Image sm = imlib_create_cropped_scaled_image(0, 0, imlib_image_get_width(), imlib_image_get_height(), w, h);
  imlib_context_set_image(sm);
  box_blur(imlib_image_get_data(), w, h, radius);
  imlib_image_put_back_data(imlib_image_get_data());
  Imlib_Image big = imlib_create_cropped_scaled_image(0, 0, w, h, SW, SH);
  imlib_free_image();
  imlib_context_set_image(big);
  u32 *out = malloc((size_t)SW * SH * 4);
  memcpy(out, imlib_image_get_data_for_reading_only(), (size_t)SW * SH * 4);
  imlib_free_image();
  return out;
}

/* ------------------------------------------------------------------ fonts/text */
static XftFont *F_bar, *F_barR, *F_label, *F_title, *F_clock, *F_date, *F_ccT, *F_ccS, *F_ccBig, *F_key, *F_search, *F_menu, *F_head, *F_lockday, *F_small;
static XftFont *font(const char *spec) { XftFont *f = XftFontOpenName(dpy, scr, spec); if (!f) f = XftFontOpenName(dpy, scr, "sans:pixelsize=14"); return f; }
static int text_w(XftFont *f, const char *s) { XGlyphInfo gi; XftTextExtentsUtf8(dpy, f, (const FcChar8 *)s, strlen(s), &gi); return gi.xOff; }
typedef struct { Window win; Pixmap pm; XftDraw *xd; int x, y, w, h, mapped; Canvas cv; } Surf;
static void xtext(XftDraw *xd, XftFont *f, int x, int y, u32 col, float alpha, const char *str) { /* y = baseline */
  XRenderColor rc = {CR(col) * 257, CG(col) * 257, CB(col) * 257, (unsigned short)(alpha * 65535)};
  XftColor c; XftColorAllocValue(dpy, vis, cmap, &rc, &c);
  XftDrawStringUtf8(xd, &c, f, x, y, (const FcChar8 *)str, strlen(str));
  XftColorFree(dpy, vis, cmap, &c);
}
static void text(Surf *s, XftFont *f, int x, int y, u32 col, float alpha, const char *str) { xtext(s->xd, f, x, y, col, alpha, str); }
static void text_c(Surf *s, XftFont *f, int cx, int y, u32 col, float a, const char *str) { text(s, f, cx - text_w(f, str) / 2, y, col, a, str); }
static void text_shadow_c(Surf *s, XftFont *f, int cx, int y, const char *str) {
  int w = text_w(f, str);
  text(s, f, cx - w / 2, y + 1, 0x000000, .35f, str);
  text(s, f, cx - w / 2, y, 0xFFFFFF, 1, str);
}
static void ellipsize(XftFont *f, const char *in, char *out, int maxw) {
  snprintf(out, 200, "%s", in);
  if (text_w(f, out) <= maxw) return;
  int n = strlen(out);
  while (n > 1) { n--; while (n > 0 && (out[n] & 0xC0) == 0x80) n--; out[n] = 0; char t[210]; snprintf(t, sizeof t, "%s\xE2\x80\xA6", out); if (text_w(f, t) <= maxw) { strcpy(out, t); return; } }
}

/* ------------------------------------------------------------------ surfaces */
static void set_type(Window w, Atom type) { XChangeProperty(dpy, w, A_NET_WM_TYPE, XA_ATOM, 32, PropModeReplace, (unsigned char *)&type, 1); }
static void surf_create(Surf *s, int x, int y, int w, int h, int override) {
  XSetWindowAttributes wa; wa.override_redirect = override; wa.event_mask = ButtonPressMask | ButtonReleaseMask | PointerMotionMask | ExposureMask | KeyPressMask | StructureNotifyMask;
  wa.background_pixel = 0; wa.border_pixel = 0; wa.colormap = cmap;
  s->x = x; s->y = y; s->w = w; s->h = h; s->mapped = 0;
  s->win = XCreateWindow(dpy, root, x, y, w, h, 0, depth, InputOutput, vis, CWOverrideRedirect | CWEventMask | CWBackPixel | CWBorderPixel | CWColormap, &wa);
  s->pm = XCreatePixmap(dpy, s->win, w, h, depth);
  s->xd = XftDrawCreate(dpy, s->pm, vis, cmap);
  XSetWindowBackgroundPixmap(dpy, s->win, s->pm);
  XClassHint ch = {"tshell", "TShell"}; XSetClassHint(dpy, s->win, &ch);
  XStoreName(dpy, s->win, "tshell");
  s->cv.px = 0; s->cv.w = w; s->cv.h = h;
  if (!override || w * h < SW * SH) s->cv = cv_new(w, h);
}
static void surf_resize(Surf *s, int x, int y, int w, int h) {
  if (w != s->w || h != s->h) {
    XftDrawDestroy(s->xd); XFreePixmap(dpy, s->pm); cv_free(&s->cv);
    s->pm = XCreatePixmap(dpy, s->win, w, h, depth); s->xd = XftDrawCreate(dpy, s->pm, vis, cmap);
    XSetWindowBackgroundPixmap(dpy, s->win, s->pm); s->cv = cv_new(w, h);
  }
  s->x = x; s->y = y; s->w = w; s->h = h;
  XMoveResizeWindow(dpy, s->win, x, y, w, h);
}
/* push canvas (or a part of it) to the pixmap; text is drawn afterwards by caller */
static void surf_push(Surf *s, int rx, int ry, int rw, int rh) {
  Imlib_Image im = imlib_create_image_using_data(s->cv.w, s->cv.h, s->cv.px);
  imlib_context_set_image(im);
  imlib_context_set_drawable(s->pm);
  imlib_context_set_blend(0);
  imlib_context_set_dither(1);
  imlib_render_image_part_on_drawable_at_size(rx, ry, rw, rh, rx, ry, rw, rh);
  imlib_free_image();
}
static Surf S_desk, S_bar, S_dock, S_hbar, S_cc, S_lib, S_lock, S_menu, S_dim;
static Window anim_win; static int anim_mapped; /* motion overlay (zooms, App Switcher) */
static Window bar_in; /* InputOnly hot zone over the status bar: openbox's frame swallows presses on the managed bar */
static void restack(void) { /* fixed z-order of the shell's override-redirect layers */
  Surf *order[] = {&S_dock, &S_hbar, &S_lib, &S_cc, &S_menu};
  for (int i = 0; i < 2; i++) if (order[i]->mapped) XRaiseWindow(dpy, order[i]->win);
  if (bar_in) XRaiseWindow(dpy, bar_in);
  for (int i = 2; i < 5; i++) if (order[i]->mapped) XRaiseWindow(dpy, order[i]->win);
  if (anim_mapped) XRaiseWindow(dpy, anim_win);
  if (S_lock.mapped) XRaiseWindow(dpy, S_lock.win);
}
static void surf_show(Surf *s) { XClearWindow(dpy, s->win); if (!s->mapped) { XMapRaised(dpy, s->win); s->mapped = 1; } restack(); }
static void surf_hide(Surf *s) { if (s->mapped) { XUnmapWindow(dpy, s->win); s->mapped = 0; } }
static void surf_need(Surf *s) { if (!s->cv.px) s->cv = cv_new(s->w, s->h); }   /* canvases of overlays are */
static void surf_drop(Surf *s) { cv_free(&s->cv); }                              /* freed while hidden (RAM) */
static int prof; /* TSHELL_PROF=1 -> timing logs */
static void surf_refresh(Surf *s, int x, int y, int w, int h) { XClearArea(dpy, s->win, x, y, w, h, False); }

/* ------------------------------------------------------------------ images */
static Imlib_Image wall_img; static u32 *wallpx, *wallblur, *walldark;
typedef struct { char name[24]; int size; u32 *px; } GlyphC;
static GlyphC glyphs[64]; static int nglyphs;
static u32 *glyph(const char *name, int size) {
  for (int i = 0; i < nglyphs; i++) if (glyphs[i].size == size && !strcmp(glyphs[i].name, name)) return glyphs[i].px;
  char p[256]; snprintf(p, sizeof p, UI "/assets/glyphs/%s.png", name);
  Imlib_Image im = imlib_load_image(p);
  u32 *px = calloc(size * size, 4);
  if (im) {
    imlib_context_set_image(im); imlib_context_set_anti_alias(1);
    Imlib_Image sc = imlib_create_cropped_scaled_image(0, 0, imlib_image_get_width(), imlib_image_get_height(), size, size);
    imlib_free_image(); imlib_context_set_image(sc);
    memcpy(px, imlib_image_get_data_for_reading_only(), size * size * 4); imlib_free_image();
  }
  if (nglyphs < 64) { snprintf(glyphs[nglyphs].name, 24, "%s", name); glyphs[nglyphs].size = size; glyphs[nglyphs].px = px; nglyphs++; }
  return px;
}
static void draw_glyph(Canvas *c, const char *name, int size, int cx, int cy, u32 col, float a) {
  blit_mask(c, glyph(name, size), size, size, cx - size / 2, cy - size / 2, col, a);
}

/* ------------------------------------------------------------------ apps */
typedef struct { char id[48], name[64], icon[160], exec[256], cat[32]; u32 *ic76, *ic64, *ic40, *ic18; int pid; double t_launch;
  Pixmap ipm; Picture ipic; u32 splash; } App; /* ipic: 128px premultiplied ARGB icon on the server (motion) */
static App apps[MAXAPPS]; static int napps; static time_t apps_mtime;
static int dockids[16], ndock;

static const char *js_skip_ws(const char *p) { while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t' || *p == ',') p++; return p; }
static const char *js_str(const char *p, char *out, int max) { /* p at '"' */
  int n = 0; p++;
  while (*p && *p != '"') {
    char ch = *p++;
    if (ch == '\\' && *p) { ch = *p++; if (ch == 'n') ch = ' '; else if (ch == 't') ch = ' '; else if (ch == 'u') { p += 4; ch = '?'; } }
    if (n < max - 1) out[n++] = ch;
  }
  out[n] = 0; return *p ? p + 1 : p;
}
static const char *js_skip_val(const char *p) {
  p = js_skip_ws(p);
  if (*p == '"') { char tmp[4]; return js_str(p, tmp, 1); }
  if (*p == '{' || *p == '[') { int dep = 0; do { if (*p == '"') { char t[2]; p = js_str(p, t, 1); continue; } if (*p == '{' || *p == '[') dep++; if (*p == '}' || *p == ']') dep--; p++; } while (*p && dep > 0); return p; }
  while (*p && *p != ',' && *p != '}' && *p != ']') p++;
  return p;
}
static void free_icons(App *a) {
  free(a->ic76); free(a->ic64); free(a->ic40); free(a->ic18); a->ic76 = a->ic64 = a->ic40 = a->ic18 = 0;
  if (a->ipic) { XRenderFreePicture(dpy, a->ipic); XFreePixmap(dpy, a->ipm); a->ipic = 0; a->ipm = 0; }
  a->splash = 0;
}

static u32 hue_rgb(float h, float s, float v) {
  float r, g, b; int i = (int)(h * 6); float f = h * 6 - i, p = v * (1 - s), q = v * (1 - f * s), t = v * (1 - (1 - f) * s);
  switch (i % 6) { case 0: r = v, g = t, b = p; break; case 1: r = q, g = v, b = p; break; case 2: r = p, g = v, b = t; break; case 3: r = p, g = q, b = v; break; case 4: r = t, g = p, b = v; break; default: r = v, g = p, b = q; }
  return RGBA((int)(r * 255), (int)(g * 255), (int)(b * 255), 255);
}
/* app icon: load PNG (or placeholder), scale, squircle mask, glass rim */
static u32 *make_icon(App *a, int S) {
  u32 *px = calloc(S * S, 4);
  char p[300]; Imlib_Image im = 0;
  if (a->icon[0] == '/') im = imlib_load_image(a->icon);
  if (!im) { snprintf(p, sizeof p, UI "/icons/%s.png", a->id); im = imlib_load_image(p); }
  if (!im) { snprintf(p, sizeof p, UI "/icons-default/%s.png", a->id); im = imlib_load_image(p); }
  int masked = 1;
  if (im) {
    imlib_context_set_image(im); imlib_context_set_anti_alias(1);
    int iw = imlib_image_get_width(), ih = imlib_image_get_height();
    Imlib_Image sc = imlib_create_cropped_scaled_image(0, 0, iw, ih, S, S);
    imlib_free_image(); imlib_context_set_image(sc);
    memcpy(px, imlib_image_get_data_for_reading_only(), S * S * 4); imlib_free_image();
    /* opaque square art -> apply mask; art with its own transparent corners -> keep */
    if (CA(px[1 * S + 1]) < 128 && CA(px[S / 2 * S + S / 2]) > 128) masked = 0;
  } else {
    unsigned hsh = 5381; for (const char *c = a->id; *c; c++) hsh = hsh * 33 + *c;
    float h = (hsh % 360) / 360.f;
    u32 c1 = hue_rgb(h, .55f, 1.f), c2 = hue_rgb(fmodf(h + .06f, 1), .85f, .78f);
    for (int y = 0; y < S; y++) for (int x = 0; x < S; x++) {
      float t = (float)y / S;
      px[y * S + x] = RGBA((int)(CR(c1) * (1 - t) + CR(c2) * t), (int)(CG(c1) * (1 - t) + CG(c2) * t), (int)(CB(c1) * (1 - t) + CB(c2) * t), 255);
    }
    /* initial letter via Imlib2 text (regular weight is fine at this size) */
    Imlib_Image li = imlib_create_image_using_data(S, S, px);
    imlib_context_set_image(li);
    char fs[32]; snprintf(fs, sizeof fs, "InterVariable/%d", S * 34 / 100);
    Imlib_Font fnt = imlib_load_font(fs);
    if (fnt) {
      char l[2] = {a->name[0] ? a->name[0] : '?', 0}; if (l[0] >= 'a' && l[0] <= 'z') l[0] -= 32;
      imlib_context_set_font(fnt); int tw, th; imlib_get_text_size(l, &tw, &th);
      imlib_context_set_color(255, 255, 255, 255); imlib_context_set_blend(1);
      imlib_text_draw((S - tw) / 2, (S - th) / 2, l); imlib_free_font();
    }
    imlib_free_image();
  }
  if (masked) {
    float hs = S / 2.f;
    for (int y = 0; y < S; y++) for (int x = 0; x < S; x++) {
      float dx = fabsf(x + .5f - hs) / hs, dy = fabsf(y + .5f - hs) / hs;
      float k = powf(powf(dx, 5) + powf(dy, 5), .2f); /* superellipse n=5 */
      float d = (k - 1) * hs; /* px distance approx, negative inside */
      float cov = clampf(.5f - d, 0, 1);
      u32 q = px[y * S + x];
      float r = CR(q), g = CG(q), b = CB(q);
      /* liquid-glass edge: light rim, stronger at the top */
      float rim = expf(d / 1.2f) * (y < S / 2 ? .45f : .22f);
      r += (255 - r) * rim; g += (255 - g) * rim; b += (255 - b) * rim;
      px[y * S + x] = RGBA(clampi((int)r, 0, 255), clampi((int)g, 0, 255), clampi((int)b, 0, 255), (int)(cov * CA(q)));
    }
  }
  return px;
}
static void icon_draw(Canvas *c, u32 *ic, int S, int x, int y, int pressed) {
  /* soft shadow under the squircle */
  shadow_rr(c, x + 2, y + 3, S - 4, S - 4, S * .26f, S * .07f, .16f);
  blit_argb(c, ic, S, S, x, y, 1);
  if (pressed) for (int j = 0; j < S; j++) for (int i = 0; i < S; i++) {
    float a = CA(ic[j * S + i]) / 255.f * .35f; if (a > 0 && y + j >= 0 && y + j < c->h && x + i >= 0 && x + i < c->w) blend_px(&c->px[(y + j) * c->w + x + i], 0, 0, 0, a);
  }
}
static u32 *app_icon(App *a, int S) {
  u32 **slot = S == 76 ? &a->ic76 : S == 64 ? &a->ic64 : S == 40 ? &a->ic40 : &a->ic18;
  if (!*slot) *slot = make_icon(a, S);
  return *slot;
}
static void load_dock_list(void); static void mcache_clear(void);
static void load_apps(void) {
  for (int i = 0; i < napps; i++) free_icons(&apps[i]);
  int oldn = napps; App old[MAXAPPS]; memcpy(old, apps, sizeof(App) * oldn);
  napps = 0;
  FILE *f = fopen(UI "/apps.json", "r");
  struct stat st; if (!stat(UI "/apps.json", &st)) apps_mtime = st.st_mtime;
  if (f) {
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *buf = malloc(n + 1); n = fread(buf, 1, n, f); buf[n] = 0; fclose(f);
    const char *p = strchr(buf, '[');
    if (!p) { p = strstr(buf, "\"apps\""); if (p) p = strchr(p, '['); }
    if (p) {
      p++;
      while (*p && napps < MAXAPPS) {
        p = js_skip_ws(p);
        if (*p == ']') break;
        if (*p != '{') { p = js_skip_val(p); continue; }
        p++;
        App a; memset(&a, 0, sizeof a);
        while (*p) {
          p = js_skip_ws(p);
          if (*p == '}') { p++; break; }
          if (*p != '"') { p++; continue; }
          char key[32]; p = js_str(p, key, sizeof key);
          p = js_skip_ws(p); if (*p == ':') p++; p = js_skip_ws(p);
          if (*p == '"') {
            char val[256]; p = js_str(p, val, sizeof val);
            if (!strcmp(key, "id")) snprintf(a.id, sizeof a.id, "%s", val);
            else if (!strcmp(key, "name")) snprintf(a.name, sizeof a.name, "%s", val);
            else if (!strcmp(key, "icon")) snprintf(a.icon, sizeof a.icon, "%s", val);
            else if (!strcmp(key, "exec")) snprintf(a.exec, sizeof a.exec, "%s", val);
            else if (!strcmp(key, "category")) snprintf(a.cat, sizeof a.cat, "%s", val);
          } else p = js_skip_val(p);
        }
        if (a.id[0] && a.exec[0]) { if (!a.name[0]) snprintf(a.name, sizeof a.name, "%s", a.id); apps[napps++] = a; }
      }
    }
    free(buf);
  }
  if (!napps) { /* fallback registry so the shell is never empty */
    const char *d[][3] = {{"terminal", "Terminal", "st -f 'DejaVu Sans Mono:size=14' -e sh"}};
    for (int i = 0; i < 1; i++) { App a; memset(&a, 0, sizeof a); strcpy(a.id, d[i][0]); strcpy(a.name, d[i][1]); strcpy(a.exec, d[i][2]); apps[napps++] = a; }
  }
  for (int i = 0; i < napps; i++) for (int j = 0; j < oldn; j++) if (!strcmp(apps[i].id, old[j].id)) { apps[i].pid = old[j].pid; apps[i].t_launch = old[j].t_launch; }
  mcache_clear();
  load_dock_list();
}
static int app_by_id(const char *id) { for (int i = 0; i < napps; i++) if (!strcmp(apps[i].id, id)) return i; return -1; }
static void load_dock_list(void) {
  ndock = 0;
  FILE *f = fopen(UI "/dock.list", "r");
  if (f) { char l[64]; while (fgets(l, sizeof l, f) && ndock < 8) { l[strcspn(l, "\r\n ")] = 0; int i = app_by_id(l); if (i >= 0) dockids[ndock++] = i; } fclose(f); }
  if (!f) for (int i = 0; i < napps && ndock < 6; i++) dockids[ndock++] = i;
}
static void save_dock_list(void) {
  FILE *f = fopen(UI "/dock.list", "w"); if (!f) return;
  for (int i = 0; i < ndock; i++) fprintf(f, "%s\n", apps[dockids[i]].id); fclose(f);
}

/* ------------------------------------------------------------------ X clients */
typedef struct { Window w; int pid, app, hidden, normal; char cls[64], title[128]; } Client;
static Client cl[MAXCLI]; static int ncl; static Window active;
static int mode_app; /* 1 = an app window is visible */

static long *get_prop(Window w, Atom a, Atom type, unsigned long *n) {
  Atom at; int af; unsigned long after; unsigned char *d = 0;
  if (XGetWindowProperty(dpy, w, a, 0, 1024, False, type, &at, &af, n, &after, &d) != Success || !d) { *n = 0; return 0; }
  return (long *)d;
}
static void get_title(Window w, char *out, int max) {
  out[0] = 0; Atom at; int af; unsigned long n, after; unsigned char *d = 0;
  if (XGetWindowProperty(dpy, w, A_NET_WM_NAME, 0, 256, False, A_UTF8, &at, &af, &n, &after, &d) == Success && d) { snprintf(out, max, "%s", (char *)d); XFree(d); return; }
  char *nm = 0; if (XFetchName(dpy, w, &nm) && nm) { snprintf(out, max, "%s", nm); XFree(nm); }
}
static int lc_eq(const char *a, const char *b) { while (*a && *b) { char x = *a, y = *b; if (x >= 'A' && x <= 'Z') x += 32; if (y >= 'A' && y <= 'Z') y += 32; if (x != y) return 0; a++; b++; } return *a == *b; }
/* --- window -> app matching. Order: launched pid (or an ancestor of the window's pid), exact
   command line == apps.json exec, a path token unique to one exec, then WM_CLASS heuristics.
   Ambiguous class guesses (several apps run "st ...") return -1 instead of mislabelling. */
static int pid_ppid(int pid) {
  char p[64], b[256]; snprintf(p, sizeof p, "/proc/%d/stat", pid); FILE *f = fopen(p, "r"); if (!f) return 0;
  int n = fread(b, 1, sizeof b - 1, f); fclose(f); if (n <= 0) return 0; b[n] = 0;
  char *e = strrchr(b, ')'); int pp = 0; if (e && sscanf(e + 2, "%*c %d", &pp) == 1) return pp; return 0;
}
static int cmdline_of(int pid, char *out, int max) {
  char p[64]; snprintf(p, sizeof p, "/proc/%d/cmdline", pid); FILE *f = fopen(p, "r"); if (!f) return 0;
  int n = fread(out, 1, max - 1, f); fclose(f); if (n <= 0) return 0;
  for (int i = 0; i < n; i++) if (!out[i]) out[i] = ' ';
  while (n > 0 && out[n - 1] == ' ') n--; out[n] = 0; return n;
}
static void norm_exec(const char *in, char *out, int max) { /* drop quotes, collapse blanks, strip a leading "exec " */
  int n = 0, sp = 1; if (!strncmp(in, "exec ", 5)) in += 5;
  for (; *in && n < max - 1; in++) { char ch = *in; if (ch == '\'' || ch == '"') continue; if (ch == ' ' || ch == '\t') { if (sp) continue; sp = 1; out[n++] = ' '; continue; } sp = 0; out[n++] = ch; }
  while (n > 0 && out[n - 1] == ' ') n--; out[n] = 0;
}
static int match_app(Client *c) {
  if (c->pid > 1) {
    for (int p = c->pid, d = 0; p > 1 && d < 8; d++, p = pid_ppid(p))
      for (int i = 0; i < napps; i++) if (apps[i].pid == p) return i;
    char cmd[512];
    if (cmdline_of(c->pid, cmd, sizeof cmd)) {
      for (int i = 0; i < napps; i++) { char ne[300]; norm_exec(apps[i].exec, ne, sizeof ne); if (!strcmp(ne, cmd)) return i; }
      int best = -1; size_t bl = 0;
      for (int i = 0; i < napps; i++) { /* longest path-like token of exec that no other app uses */
        char ne[300]; norm_exec(apps[i].exec, ne, sizeof ne);
        for (char *t = strtok(ne, " "); t; t = strtok(0, " ")) {
          if (!strchr(t, '/') || !strncmp(t, "/usr/", 5) || !strncmp(t, "/bin/", 5) || strlen(t) <= bl || !strstr(cmd, t)) continue;
          int uniq = 1; for (int j = 0; j < napps; j++) if (j != i && strstr(apps[j].exec, t)) uniq = 0;
          if (uniq) { best = i; bl = strlen(t); }
        }
      }
      if (best >= 0) return best;
    }
  }
  for (int i = 0; i < napps; i++) if (lc_eq(apps[i].id, c->cls) || lc_eq(apps[i].name, c->cls)) return i;
  int hit = -1, nhit = 0;
  for (int i = 0; i < napps; i++) {
    char ex[64]; sscanf(apps[i].exec, "%63s", ex); char *b = strrchr(ex, '/'); b = b ? b + 1 : ex;
    size_t bl = strlen(b); /* "st" matches "st-256color" */
    if (lc_eq(b, c->cls) || (bl && !strncasecmp(b, c->cls, bl) && (c->cls[bl] == '-' || c->cls[bl] == '.'))) { hit = i; nhit++; }
  }
  return nhit == 1 ? hit : -1;
}
static struct { Window w; int app; } mcache[MAXCLI]; static int nmcache;
static void mcache_clear(void) { nmcache = 0; }
/* launched pids survive a shell restart (respawn wrapper) so windows keep their app identity */
#define PIDFILE "/tmp/tshell.pids"
static void save_pids(void) {
  FILE *f = fopen(PIDFILE, "w"); if (!f) return;
  for (int i = 0; i < napps; i++) if (apps[i].pid > 0) fprintf(f, "%d %s\n", apps[i].pid, apps[i].id);
  fclose(f);
}
static void load_pids(void) {
  FILE *f = fopen(PIDFILE, "r"); if (!f) return; int pid; char id[64];
  while (fscanf(f, "%d %63s", &pid, id) == 2) if (pid > 1 && kill(pid, 0) == 0) for (int i = 0; i < napps; i++) if (!strcmp(apps[i].id, id)) apps[i].pid = pid;
  fclose(f);
}
static Window mru[MAXCLI]; static int nmru; /* most recently used app windows, front first */
static void mru_touch(Window w) {
  int k = 0; for (int i = 0; i < nmru; i++) if (mru[i] != w) mru[k++] = mru[i];
  nmru = k; if (nmru >= MAXCLI) nmru = MAXCLI - 1;
  memmove(mru + 1, mru, nmru * sizeof(Window)); mru[0] = w; nmru++;
}
static void refresh_clients(void) {
  unsigned long n; long *l = get_prop(root, A_NET_CLIENT_LIST, XA_WINDOW, &n);
  ncl = 0;
  for (unsigned long i = 0; i < n && ncl < MAXCLI; i++) {
    Window w = (Window)l[i]; Client c; memset(&c, 0, sizeof c); c.w = w;
    if (w == S_desk.win || w == S_bar.win) continue;
    unsigned long k; long *t = get_prop(w, A_NET_WM_TYPE, XA_ATOM, &k);
    c.normal = 1;
    if (t) { for (unsigned long j = 0; j < k; j++) if ((Atom)t[j] == A_NET_WM_TYPE_DOCK || (Atom)t[j] == A_NET_WM_TYPE_DESKTOP) c.normal = 0; XFree(t); }
    long *s = get_prop(w, A_NET_WM_STATE, XA_ATOM, &k);
    if (s) { for (unsigned long j = 0; j < k; j++) { if ((Atom)s[j] == A_NET_WM_STATE_HIDDEN) c.hidden = 1; if ((Atom)s[j] == A_NET_WM_STATE_SKIP_TB) c.normal = 0; } XFree(s); }
    long *p = get_prop(w, A_NET_WM_PID, XA_CARDINAL, &k); if (p) { c.pid = (int)p[0]; XFree(p); }
    XClassHint ch; if (XGetClassHint(dpy, w, &ch)) { snprintf(c.cls, sizeof c.cls, "%s", ch.res_class ? ch.res_class : ""); if (ch.res_name) { if (!c.cls[0]) snprintf(c.cls, sizeof c.cls, "%s", ch.res_name); } XFree(ch.res_name); XFree(ch.res_class); }
    get_title(w, c.title, sizeof c.title);
    if (!strncasecmp(c.cls, "svkbd", 5)) c.normal = 0; /* on-screen keyboard is not an app */
    { Window tf = 0; if (XGetTransientForHint(dpy, w, &tf) && tf) c.normal = 0; } /* dialogs follow their parent */
    if (!c.normal) continue;
    XSelectInput(dpy, w, PropertyChangeMask);
    int cached = -2; for (int j = 0; j < nmcache; j++) if (mcache[j].w == w) cached = mcache[j].app;
    if (cached != -2) c.app = cached;
    else {
      c.app = match_app(&c);
      if (c.app < 0) { /* try res_name too */
        XClassHint ch2; if (XGetClassHint(dpy, w, &ch2)) { Client t2 = c; snprintf(t2.cls, sizeof t2.cls, "%s", ch2.res_name ? ch2.res_name : ""); c.app = match_app(&t2); XFree(ch2.res_name); XFree(ch2.res_class); }
      }
      if (nmcache < MAXCLI) { mcache[nmcache].w = w; mcache[nmcache].app = c.app; nmcache++; }
    }
    cl[ncl++] = c;
  }
  if (l) XFree(l);
  { int k = 0; for (int j = 0; j < nmcache; j++) { int alive = 0; for (int i = 0; i < ncl; i++) if (cl[i].w == mcache[j].w) alive = 1; if (alive) mcache[k++] = mcache[j]; } nmcache = k; }
  { int k = 0; for (int j = 0; j < nmru; j++) { int alive = 0; for (int i = 0; i < ncl; i++) if (cl[i].w == mru[j]) alive = 1; if (alive) mru[k++] = mru[j]; } nmru = k; }
  /* "front" app = top-most visible normal client (what the user sees), not just the focused one */
  unsigned long k; active = 0;
  long *st = get_prop(root, XInternAtom(dpy, "_NET_CLIENT_LIST_STACKING", False), XA_WINDOW, &k);
  for (long i = (long)k - 1; st && i >= 0 && !active; i--) for (int j = 0; j < ncl; j++) if (cl[j].w == (Window)st[i] && !cl[j].hidden) { active = cl[j].w; break; }
  if (st) XFree(st);
  if (!active) { long *a = get_prop(root, A_NET_ACTIVE, XA_WINDOW, &k); active = a && k ? (Window)a[0] : 0; if (a) XFree(a); }
  for (int j = 0; j < ncl; j++) if (cl[j].w == active && !cl[j].hidden && (!nmru || mru[0] != active)) mru_touch(active);
  for (int j = 0; j < ncl; j++) { int known = 0; for (int i = 0; i < nmru; i++) if (mru[i] == cl[j].w) known = 1; if (!known && nmru < MAXCLI) mru[nmru++] = cl[j].w; }
}
static App xapps[16]; static int nxapps; /* pseudo-apps for windows that are not in apps.json */
static App *xapp_for(Client *c) {
  const char *key = c->cls[0] ? c->cls : c->title;
  for (int i = 0; i < nxapps; i++) if (!strcmp(xapps[i].id, key)) return &xapps[i];
  App *a = &xapps[nxapps < 16 ? nxapps++ : 15]; free_icons(a); memset(a, 0, sizeof *a);
  snprintf(a->id, sizeof a->id, "%s", key); snprintf(a->name, sizeof a->name, "%s", key);
  char *dot = strchr(a->name, '.'); if (dot && dot != a->name) *dot = 0;
  if (a->name[0] >= 'a' && a->name[0] <= 'z') a->name[0] -= 32;
  return a;
}
static int app_running(int ai) { for (int i = 0; i < ncl; i++) if (cl[i].app == ai) return i; return -1; }
static void send_cm(Window w, Atom type, long d0, long d1, long d2) {
  XEvent e; memset(&e, 0, sizeof e); e.xclient.type = ClientMessage; e.xclient.window = w; e.xclient.message_type = type; e.xclient.format = 32;
  e.xclient.data.l[0] = d0; e.xclient.data.l[1] = d1; e.xclient.data.l[2] = d2;
  XSendEvent(dpy, root, False, SubstructureRedirectMask | SubstructureNotifyMask, &e);
}
static void activate(Window w) { send_cm(w, A_NET_ACTIVE, 2, CurrentTime, 0); }
static void iconify(Window w) { send_cm(w, A_WM_CHANGE_STATE, IconicState, 0, 0); }
static void close_win(Window w) { send_cm(w, A_NET_CLOSE, CurrentTime, 2, 0); }

/* ------------------------------------------------------------------ system state */
static int bat_pct = -1, bat_chg, wifi_up, bright = 128, bright_max = 255, volume = 60, bt_on, airplane, rotlock;
static const char *sysp(const char *rel) { static char b[256]; snprintf(b, sizeof b, "/sys/%s", rel); if (access(b, F_OK)) snprintf(b, sizeof b, "/proc/1/root/sys/%s", rel); return b; }
static int read_int(const char *path, int def) { FILE *f = fopen(path, "r"); if (!f) return def; int v = def; if (fscanf(f, "%d", &v) != 1) v = def; fclose(f); return v; }
static void read_str(const char *path, char *out, int n) { out[0] = 0; FILE *f = fopen(path, "r"); if (!f) return; if (fgets(out, n, f)) out[strcspn(out, "\n")] = 0; fclose(f); }
static int run_hook_int(const char *cmd, int def) { FILE *p = popen(cmd, "r"); if (!p) return def; int v = def; if (fscanf(p, "%d", &v) != 1) v = def; pclose(p); return v; }
static void poll_system(int full) {
  bat_pct = read_int(sysp("class/power_supply/battery/capacity"), -1);
  char st[32]; read_str(sysp("class/power_supply/battery/status"), st, sizeof st); bat_chg = !strcmp(st, "Charging") || !strcmp(st, "Full");
  read_str(sysp("class/net/wlan0/operstate"), st, sizeof st); wifi_up = !strcmp(st, "up");
  if (full) {
    bright = read_int(sysp("class/leds/lcd-backlight/brightness"), bright);
    bright_max = read_int(sysp("class/leds/lcd-backlight/max_brightness"), 255);
    volume = run_hook_int(UI "/hooks/volume get 2>/dev/null", volume);
    bt_on = run_hook_int(UI "/hooks/bluetooth get 2>/dev/null", bt_on);
    airplane = run_hook_int(UI "/hooks/airplane get 2>/dev/null", airplane);
    rotlock = run_hook_int(UI "/hooks/rotation get 2>/dev/null", rotlock);
  }
}
static void spawn(const char *cmd) {
  pid_t p = fork();
  if (p == 0) { setsid(); for (int fd = 3; fd < 256; fd++) close(fd); execl("/bin/sh", "sh", "-c", cmd, (char *)0); _exit(127); }
}
static void set_brightness(int v) {
  v = clampi(v, 8, bright_max); bright = v;
  FILE *f = fopen(sysp("class/leds/lcd-backlight/brightness"), "w"); if (f) { fprintf(f, "%d\n", v); fclose(f); }
}

static void close_lib(void); static void close_menu(void); static void close_cc(void);
/* ------------------------------------------------------------------ launching */
static void render_dock(void); static void render_desk(int); static void update_mode(void);
/* "running" for the dock dot: has a window, or was launched < 15 s ago and is still starting */
static int app_starting(int ai) { App *a = &apps[ai]; return a->pid > 0 && now_ms() - a->t_launch < 15000 && kill(a->pid, 0) == 0; }
static int app_is_running(int ai) { return app_running(ai) >= 0 || app_starting(ai); }
static void spawn_app(int ai) {
  apps[ai].t_launch = now_ms();
  pid_t p = fork();
  if (p == 0) {
    setsid(); for (int fd = 3; fd < 256; fd++) close(fd);
    int nul = open("/dev/null", O_RDWR); if (nul >= 0) { dup2(nul, 0); }
    char log[128]; snprintf(log, sizeof log, "/tmp/app-%s.log", apps[ai].id);
    int lf = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (lf >= 0) { dup2(lf, 1); dup2(lf, 2); }
    char cmd[300]; snprintf(cmd, sizeof cmd, "exec %s", apps[ai].exec);
    execl("/bin/sh", "sh", "-c", cmd, (char *)0); _exit(127);
  }
  apps[ai].pid = p; save_pids();
}
typedef struct { float x, y, w, h; } RF;
static void launch_app_from(int ai, RF *from);
static void launch_app(int ai) { launch_app_from(ai, 0); }

/* ------------------------------------------------------------------ layout constants */
#define ICON 76
#define COLS 6
#define ROWS 4
#define GRID_X0 125
#define GRID_PX 175
#define GRID_Y0 64
#define GRID_PY 146
#define DOCK_IC 64
#define DOCK_PAD 14
#define DOCK_GAP 18
#define DOCK_H 92
#define DOCK_Y (SH - 12 - DOCK_H)
static int page, npages = 1;
static int press_kind, press_idx = -1; static double press_t; static int press_x, press_y, moved, longfired;

/* "%a %b" + day without zero/space padding */
static void fmt_day(char *out, int n, const char *pre, struct tm *tm) { char b[48]; strftime(b, sizeof b, pre, tm); snprintf(out, n, "%s%d", b, tm->tm_mday); }
/* ------------------------------------------------------------------ status bar */
static void draw_battery(Canvas *c, int x, int cy, u32 col, int pct, int chg) {
  float bw = 27, bh = 13, y = cy - bh / 2;
  stroke_rr(c, x, y, bw, bh, 4, 1.1f, col, .45f);
  fill_rr(c, x + bw + 1, cy - 2.5f, 2, 5, 1, col, .45f);
  u32 fc = chg ? 0x34C759 : (pct >= 0 && pct < 20 ? 0xFF383C : col);
  float fw = (bw - 4) * clampf((pct < 0 ? 50 : pct) / 100.f, .08f, 1);
  fill_rr(c, x + 2, y + 2, fw, bh - 4, 2.2f, fc, 1);
  if (chg) draw_glyph(c, "bolt", 12, (int)(x + bw / 2), cy, col == 0xFFFFFF ? 0x000000 : 0xFFFFFF, .9f);
}
static int bar_controls_x; /* x of close dot in app mode, for hit testing */
static u32 bar_col = 0xEFF2F7, hb_col = 0xEFF2F7; static double sample_at;
static u32 sample_px(int x, int y) { /* colour of the app content right under the bar / above the home bar */
  XImage *im = XGetImage(dpy, root, x, y, 1, 1, AllPlanes, ZPixmap); if (!im) return 0xEFF2F7;
  unsigned long p = XGetPixel(im, 0, 0); XDestroyImage(im);
  int r = (p & vis->red_mask) >> 11, g = (p & vis->green_mask) >> 5, b = p & vis->blue_mask;
  return RGBA((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2), 0);
}
static int is_dark(u32 c) { return .3f * CR(c) + .59f * CG(c) + .11f * CB(c) < 140; }
static int sw_on;          /* App Switcher visible */
static int bar_force = -1; /* -1 auto, 0 home style, 1 app style (used to pre-render cross-fade sources) */
static void render_bar(void) {
  Surf *s = &S_bar; Canvas *c = &s->cv;
  int light = bar_force >= 0 ? bar_force : mode_app && !S_lock.mapped && !sw_on;
  if (light) { for (int i = 0; i < c->w * c->h; i++) c->px[i] = bar_col | 0xFF000000u; }
  else cv_copy_from(c, wallpx, SW, 0, 0);
  u32 fg = light && !is_dark(bar_col) ? 0x000000 : 0xFFFFFF;
  /* right cluster: wifi, %, battery */
  int bx = SW - 20 - 30;
  draw_battery(c, bx, BAR_H / 2, fg, bat_pct, bat_chg);
  char pct[16]; snprintf(pct, sizeof pct, "%d%%", bat_pct < 0 ? 0 : bat_pct);
  int pw = text_w(F_barR, pct);
  int wx = bx - 8 - pw - 10 - 9;
  draw_glyph(c, "wifi", 18, wx, BAR_H / 2 + 1, fg, wifi_up ? 1 : .35f);
  /* app pill (traffic lights + title) */
  char title[200] = "";
  if (light) {
    for (int i = 0; i < ncl; i++) if (cl[i].w == active) {
      const char *t = cl[i].app >= 0 ? apps[cl[i].app].name : cl[i].title; ellipsize(F_bar, t, title, 360); }
    if (!title[0] && ncl) ellipsize(F_bar, cl[0].app >= 0 ? apps[cl[0].app].name : cl[0].title, title, 360);
    int tw = text_w(F_bar, title), pwid = 14 + 12 + 8 + 12 + 12 + tw + 16;
    int px = SW / 2 - pwid / 2; bar_controls_x = px;
    fill_rr(c, px, 3, pwid, BAR_H - 6, 12, fg == 0 ? 0x787880 : 0xFFFFFF, fg == 0 ? .14f : .16f);
    fill_rr(c, px + 12, BAR_H / 2 - 6, 12, 12, 6, 0xFF5F57, 1);
    fill_rr(c, px + 12 + 12 + 8, BAR_H / 2 - 6, 12, 12, 6, 0xFEBC2E, 1);
  }
  surf_push(s, 0, 0, s->w, s->h);
  /* text */
  time_t t = time(0); struct tm *tm = localtime(&t); char tb[32], db[48];
  strftime(tb, sizeof tb, "%H:%M", tm); fmt_day(db, sizeof db, "%a %b ", tm);
  int base = BAR_H / 2 + 5;
  text(s, F_bar, 22, base, fg, 1, tb);
  text(s, F_barR, 22 + text_w(F_bar, tb) + 8, base, fg, 1, db);
  text(s, F_barR, bx - 8 - pw, base, fg, 1, pct);
  if (light && title[0]) text(s, F_bar, bar_controls_x + 12 + 12 + 8 + 12 + 12, base, fg, .85f, title);
  surf_refresh(s, 0, 0, s->w, s->h);
}

/* ------------------------------------------------------------------ home indicator */
static void render_hbar(void) {
  Surf *s = &S_hbar; Canvas *c = &s->cv;
  for (int i = 0; i < c->w * c->h; i++) c->px[i] = 0;
  for (int i = 0; i < c->w * c->h; i++) c->px[i] = hb_col | 0xFF000000u;
  fill_rr(c, SW / 2 - 70, HOMEBAR_H / 2 - 2.5f, 140, 5, 2.5f, is_dark(hb_col) ? 0xFFFFFF : 0x000000, .8f);
  surf_push(s, 0, 0, s->w, s->h); surf_refresh(s, 0, 0, s->w, s->h);
}

/* ------------------------------------------------------------------ dock */
static Window dock_win[16]; static App *dock_xa[16]; static int dock_items[16], dock_n, dock_lib_x, dock_x0, dock_w, dock_sep_x; /* items = app indices */
static void dock_layout(void) {
  dock_n = 0;
  for (int i = 0; i < ndock; i++) { dock_win[dock_n] = 0; dock_items[dock_n++] = dockids[i]; }
  int npinned = dock_n, recents = 0;
  for (int i = ncl - 1; i >= 0 && dock_n < 12 && recents < 4; i--) { /* newest first */
    int a = cl[i].app; int dup = 0;
    if (a >= 0) { for (int j = 0; j < dock_n; j++) if (dock_items[j] == a) dup = 1; }
    else { App *xa = xapp_for(&cl[i]); for (int j = 0; j < dock_n; j++) if (dock_items[j] < 0 && dock_xa[j] == xa) dup = 1; dock_xa[dock_n] = xa; }
    if (!dup) { dock_win[dock_n] = cl[i].w; dock_items[dock_n++] = a; recents++; }
  }
  int n = dock_n + 1; /* + app library */
  dock_w = DOCK_PAD * 2 + n * DOCK_IC + (n - 1) * DOCK_GAP + 18;
  dock_x0 = SW / 2 - dock_w / 2;
  dock_sep_x = dock_x0 + DOCK_PAD + dock_n * (DOCK_IC + DOCK_GAP) + 9 - DOCK_GAP / 2;
  (void)npinned;
}
static int dock_item_x(int i) { return DOCK_PAD + i * (DOCK_IC + DOCK_GAP) + (i >= dock_n ? 18 : 0); }
static void draw_library_icon(Canvas *c, int x, int y, int S, const u32 *bg, int ox, int oy) {
  glass_rr(c, bg, ox, oy, x, y, S, S, S * .2237f * 1.15f, &G_LIGHT);
  int m = 9, g = 6, s2 = (S - 2 * m - g) / 2;
  for (int k = 0; k < 4 && k < napps; k++) {
    int ix = x + m + (k % 2) * (s2 + g), iy = y + m + (k / 2) * (s2 + g);
    u32 *ic = app_icon(&apps[k], 18); (void)s2;
    blit_argb(c, ic, 18, 18, ix + (s2 - 18) / 2, iy + (s2 - 18) / 2, 1);
  }
}
static void render_dock_pressed(int pressed) {
  Surf *s = &S_dock; Canvas *c = &s->cv;
  int W = dock_w + 40, H = DOCK_H + 40;
  if (s->w != W) surf_resize(s, dock_x0 - 20, DOCK_Y - 20, W, H);
  cv_copy_from(c, wallpx, SW, s->x, s->y);
  shadow_rr(c, 20, 24, dock_w, DOCK_H, 34, 10, .10f);
  glass_rr(c, wallblur, s->x, s->y, 20, 20, dock_w, DOCK_H, 34, &G_LIGHT);
  for (int i = 0; i < dock_n; i++) {
    int x = 20 + dock_item_x(i), y = 20 + (DOCK_H - DOCK_IC) / 2;
    App *ap = 0; int run = 0;
    if (dock_items[i] >= 0) { ap = &apps[dock_items[i]]; run = app_is_running(dock_items[i]); }
    else { for (int k = 0; k < ncl; k++) if (cl[k].w == dock_win[i]) ap = xapp_for(&cl[k]); run = 1; }
    if (!ap) continue;
    icon_draw(c, app_icon(ap, DOCK_IC), DOCK_IC, x, y, pressed == i);
    if (run) fill_rr(c, x + DOCK_IC / 2 - 2.5f, 20 + DOCK_H - 9, 5, 5, 2.5f, 0x000000, .55f);
  }
  /* separator + app library */
  fill_rr(c, 20 + DOCK_PAD + dock_n * (DOCK_IC + DOCK_GAP) - DOCK_GAP / 2 + 9 - 1, 20 + 18, 1.2f, DOCK_H - 36, .6f, 0x000000, .16f);
  int lx = 20 + dock_item_x(dock_n), ly = 20 + (DOCK_H - DOCK_IC) / 2;
  shadow_rr(c, lx + 2, ly + 3, DOCK_IC - 4, DOCK_IC - 4, 16, 4, .12f);
  draw_library_icon(c, lx, ly, DOCK_IC, wallblur, s->x, s->y);
  if (pressed == dock_n) fill_rr(c, lx, ly, DOCK_IC, DOCK_IC, 16, 0x000000, .25f);
  surf_push(s, 0, 0, s->w, s->h); surf_refresh(s, 0, 0, s->w, s->h);
}
static int dock_stale = 1; static unsigned dock_sig;
static unsigned dock_signature(void) { /* pinned + running state + recents: re-render only when it changes */
  unsigned h = 2166136261u; for (int i = 0; i < ndock; i++) h = (h ^ (dockids[i] * 2 + app_is_running(dockids[i]))) * 16777619u;
  for (int i = 0; i < ncl; i++) h = (h ^ (unsigned)cl[i].w ^ (cl[i].app + 7)) * 16777619u;
  return h ^ napps;
}
static void render_dock(void) { double t0 = now_ms(); dock_layout(); render_dock_pressed(-1); dock_stale = 0; dock_sig = dock_signature(); if (prof) fprintf(stderr, "dock render %.1fms\n", now_ms() - t0); }
static void dock_fresh(void) { if (dock_stale || dock_sig != dock_signature()) render_dock(); }
static int dock_hit(int x, int y) {
  for (int i = 0; i <= dock_n; i++) { int ix = 20 + dock_item_x(i); if (x >= ix - DOCK_GAP / 2 && x < ix + DOCK_IC + DOCK_GAP / 2 && y >= 20 && y < 20 + DOCK_H) return i; }
  return -1;
}

/* ------------------------------------------------------------------ desktop / home grid */
static int grid_icon_xy(int slot, int *x, int *y) { int c = slot % COLS, r = slot / COLS; *x = GRID_X0 + c * GRID_PX + (GRID_PX - ICON) / 2; *y = GRID_Y0 + r * GRID_PY; return 1; }
static void render_desk(int pressed) {
  Surf *s = &S_desk; Canvas *c = &s->cv;
  int per = COLS * ROWS; npages = (napps + per - 1) / per; if (npages < 1) npages = 1; if (page >= npages) page = npages - 1;
  memcpy(c->px, wallpx, (size_t)SW * SH * 4);
  int first = page * per;
  for (int k = 0; k < per && first + k < napps; k++) {
    int x, y; grid_icon_xy(k, &x, &y);
    icon_draw(c, app_icon(&apps[first + k], ICON), ICON, x, y, pressed == first + k);
  }
  if (npages > 1) for (int p = 0; p < npages; p++) {
    float cx = SW / 2 - (npages - 1) * 8 + p * 16;
    fill_rr(c, cx - 3.5f, DOCK_Y - 22, 7, 7, 3.5f, 0xFFFFFF, p == page ? .95f : .4f);
  }
  surf_push(s, 0, 0, SW, SH);
  for (int k = 0; k < per && first + k < napps; k++) {
    int x, y; grid_icon_xy(k, &x, &y);
    char nm[80]; ellipsize(F_label, apps[first + k].name, nm, GRID_PX - 16);
    text_shadow_c(s, F_label, x + ICON / 2, y + ICON + 17, nm);
  }
  surf_refresh(s, 0, 0, SW, SH);
}
static void desk_press_icon(int idx, int on) { /* partial redraw of one icon */
  double t0 = now_ms();
  Surf *s = &S_desk; Canvas *c = &s->cv; int per = COLS * ROWS; int k = idx - page * per; if (k < 0 || k >= per) return;
  int x, y; grid_icon_xy(k, &x, &y);
  /* restore background under icon then redraw */
  for (int j = y - 4; j < y + ICON + 8; j++) memcpy(c->px + j * SW + x - 6, wallpx + j * SW + x - 6, (ICON + 12) * 4);
  icon_draw(c, app_icon(&apps[idx], ICON), ICON, x, y, on);
  surf_push(s, x - 6, y - 4, ICON + 12, ICON + 12); surf_refresh(s, x - 6, y - 4, ICON + 12, ICON + 12);
  if (prof) { XSync(dpy, False); fprintf(stderr, "icon press frame %.1fms\n", now_ms() - t0); }
}
static int desk_hit(int x, int y) {
  int per = COLS * ROWS;
  for (int k = 0; k < per && page * per + k < napps; k++) { int ix, iy; grid_icon_xy(k, &ix, &iy); if (x >= ix - 20 && x < ix + ICON + 20 && y >= iy - 8 && y < iy + ICON + 26) return page * per + k; }
  return -1;
}

/* ------------------------------------------------------------------ quick-action menu */
typedef struct { char label[40]; int act; const char *glyph; int destructive; } MItem;
static MItem mitems[6]; static int nmi, menu_app;
enum { ACT_OPEN = 1, ACT_CLOSE, ACT_DOCK_ADD, ACT_DOCK_DEL, ACT_HIDE };
#define MENU_W 240
#define MENU_ROW 46
static void open_menu(int ai, int ax, int ay) {
  menu_app = ai; nmi = 0;
  #define ADD(l, a, g, d) do { snprintf(mitems[nmi].label, 40, "%s", l); mitems[nmi].act = a; mitems[nmi].glyph = g; mitems[nmi].destructive = d; nmi++; } while (0)
  ADD("Open", ACT_OPEN, "chevron", 0);
  int indock = 0; for (int i = 0; i < ndock; i++) if (dockids[i] == ai) indock = 1;
  if (indock) ADD("Remove from Dock", ACT_DOCK_DEL, "minus", 0); else if (ndock < 8) ADD("Keep in Dock", ACT_DOCK_ADD, "grid", 0);
  if (app_running(ai) >= 0) { ADD("Hide", ACT_HIDE, "minus", 0); ADD("Quit", ACT_CLOSE, "xmark", 1); }
  int H = 16 + nmi * MENU_ROW, W = MENU_W, M = 24;
  int x = clampi(ax - W / 2, 12, SW - W - 12), y = ay + 8; if (y + H > SH - 20) y = ay - H - ICON - 16; y = clampi(y, BAR_H + 6, SH - H - 10);
  surf_resize(&S_menu, x - M, y - M, W + 2 * M, H + 2 * M);
  Canvas *c = &S_menu.cv;
  /* backdrop = what is on screen there (desk/dock are static wallpaper based) */
  Imlib_Image grab; imlib_context_set_drawable(root);
  grab = imlib_create_image_from_drawable(0, S_menu.x, S_menu.y, S_menu.w, S_menu.h, 1);
  imlib_context_set_image(grab);
  memcpy(c->px, imlib_image_get_data_for_reading_only(), (size_t)c->w * c->h * 4);
  imlib_free_image();
  shadow_rr(c, M, M + 6, W, H, 24, 14, .16f);
  glass_rr(c, wallblur, S_menu.x, S_menu.y, M, M, W, H, 24, &G_MENU);
  for (int i = 1; i < nmi; i++) fill_rr(c, M + 16, M + 8 + i * MENU_ROW, W - 32, 1, 0, 0x3C3C43, .14f);
  for (int i = 0; i < nmi; i++) draw_glyph(c, mitems[i].glyph, 18, M + W - 30, M + 8 + i * MENU_ROW + MENU_ROW / 2, mitems[i].destructive ? 0xFF383C : 0x000000, .8f);
  surf_push(&S_menu, 0, 0, S_menu.w, S_menu.h);
  for (int i = 0; i < nmi; i++) text(&S_menu, F_menu, M + 18, M + 8 + i * MENU_ROW + MENU_ROW / 2 + 6, mitems[i].destructive ? 0xFF383C : 0x000000, .92f, mitems[i].label);
  surf_show(&S_menu);
  XGrabPointer(dpy, S_menu.win, False, ButtonPressMask | ButtonReleaseMask, GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
}
static void close_menu(void) { XUngrabPointer(dpy, CurrentTime); surf_hide(&S_menu); }
static void menu_action(int act) {
  int ai = menu_app; close_menu();
  switch (act) {
  case ACT_OPEN: launch_app(ai); break;
  case ACT_CLOSE: { int c = app_running(ai); if (c >= 0) close_win(cl[c].w); break; }
  case ACT_HIDE: { int c = app_running(ai); if (c >= 0) iconify(cl[c].w); break; }
  case ACT_DOCK_ADD: if (ndock < 8) { dockids[ndock++] = ai; save_dock_list(); } break;
  case ACT_DOCK_DEL: { int k = 0; for (int i = 0; i < ndock; i++) if (dockids[i] != ai) dockids[k++] = dockids[i]; ndock = k; save_dock_list(); break; }
  }
  if (!mode_app) render_dock();
}

/* ------------------------------------------------------------------ control center */
#define CCU 68
#define CCG 14
#define CC_W (4 * CCU + 3 * CCG)
#define CC_X (SW - 28 - CC_W)
#define CC_Y 92
static u32 *cc_back; static int cc_drag = -1;
static int ccx(int col) { return CC_X + col * (CCU + CCG); }
static int ccy(int row) { return CC_Y + row * (CCU + CCG); }
static void cc_module(Canvas *c, int x, int y, int w, int h, float r) { glass_rr(c, cc_back, 0, 0, x, y, w, h, r, &G_DARK); }
static void cc_toggle(Canvas *c, int cx, int cy, int on, u32 oncol, const char *g, int R) {
  if (on) fill_rr(c, cx - R, cy - R, 2 * R, 2 * R, R, oncol, 1);
  else fill_rr(c, cx - R, cy - R, 2 * R, 2 * R, R, 0xFFFFFF, .16f);
  draw_glyph(c, g, R, cx, cy, 0xFFFFFF, 1);
}
static void cc_slider(Canvas *c, int x, int y, int w, int h, float v, const char *g) {
  glass_rr(c, cc_back, 0, 0, x, y, w, h, 30, &G_DARK);
  int fh = (int)(h * clampf(v, 0, 1));
  /* white fill clipped to the capsule */
  for (int yy = y + h - fh; yy < y + h; yy++) for (int xx = x; xx < x + w; xx++) {
    float d = sdf_rr(xx + .5f, yy + .5f, x, y, w, h, 30); float cov = clampf(.5f - d, 0, 1);
    if (cov > 0) blend_px(&c->px[yy * c->w + xx], 255, 255, 255, cov * .96f);
  }
  draw_glyph(c, g, 26, x + w / 2, y + h - 30, fh > 44 ? 0x2A6F8A : 0xFFFFFF, 1);
}
static void render_cc(void) {
  Surf *s = &S_cc; surf_need(s); Canvas *c = &s->cv;
  memcpy(c->px, cc_back, (size_t)SW * SH * 4);
  /* connectivity 2x2 */
  int bx = ccx(0), by = ccy(0), bw = 2 * CCU + CCG;
  cc_module(c, bx, by, bw, bw, 36);
  int q = bw / 4;
  cc_toggle(c, bx + q + 2, by + q + 2, airplane, 0xFF8D28, "airplane", 28);
  cc_toggle(c, bx + 3 * q - 2, by + q + 2, bt_on, 0x0088FF, "bluetooth", 28);
  cc_toggle(c, bx + q + 2, by + 3 * q - 2, wifi_up, 0x0088FF, "wifi", 28);
  cc_toggle(c, bx + 3 * q - 2, by + 3 * q - 2, rotlock, 0xFF383C, "rotation", 28);
  /* battery 2x2 */
  int ax = ccx(2);
  cc_module(c, ax, by, bw, bw, 36);
  draw_battery(c, ax + 22, by + 32, 0xFFFFFF, bat_pct, bat_chg);
  /* row 2: lock + keyboard 1x1 circles, wide "Appearance" pill, sliders */
  int r2 = ccy(2);
  cc_module(c, ccx(0), r2, CCU, CCU, CCU / 2); draw_glyph(c, "lock", 28, ccx(0) + CCU / 2, r2 + CCU / 2, 0xFFFFFF, 1);
  cc_module(c, ccx(1), r2, CCU, CCU, CCU / 2); draw_glyph(c, "keyboard", 32, ccx(1) + CCU / 2, r2 + CCU / 2, 0xFFFFFF, 1);
  int r3 = ccy(3);
  cc_module(c, ccx(0), r3, bw, CCU, CCU / 2);
  fill_rr(c, ccx(0) + 10, r3 + 10, CCU - 20, CCU - 20, (CCU - 20) / 2, 0xFFFFFF, .16f);
  draw_glyph(c, "gear", 26, ccx(0) + CCU / 2, r3 + CCU / 2, 0xFFFFFF, 1);
  cc_slider(c, ccx(2), r2, CCU, 2 * CCU + CCG, (float)bright / bright_max, "sun");
  cc_slider(c, ccx(3), r2, CCU, 2 * CCU + CCG, volume / 100.f, volume ? "speaker" : "speaker-mute");
  surf_push(s, 0, 0, SW, SH);
  /* texts */
  char pct[16]; snprintf(pct, sizeof pct, "%d%%", bat_pct < 0 ? 0 : bat_pct);
  text(s, F_ccBig, ax + 22, by + bw - 46, 0xFFFFFF, 1, pct);
  text(s, F_ccS, ax + 22, by + bw - 22, 0xFFFFFF, .7f, bat_chg ? "Charging" : "Battery");
  text(s, F_ccT, ccx(0) + CCU + 2, r3 + CCU / 2 - 2, 0xFFFFFF, 1, "Settings");
  text(s, F_ccS, ccx(0) + CCU + 2, r3 + CCU / 2 + 16, 0xFFFFFF, .7f, "Display");
  /* header: big date at left of the panel area, status at right */
  time_t t = time(0); struct tm *tm = localtime(&t); char tb[16], db[48];
  strftime(tb, sizeof tb, "%H:%M", tm); fmt_day(db, sizeof db, "%A, %B ", tm);
  text(s, F_head, CC_X, CC_Y - 22, 0xFFFFFF, 1, tb);
  text(s, F_ccS, CC_X + text_w(F_head, tb) + 12, CC_Y - 24, 0xFFFFFF, .8f, db);
  surf_refresh(s, 0, 0, SW, SH);
}
static Pixmap cc_grab_small(void);
static void cc_prepare(void) { /* grab + blur + render into S_cc's pixmap (not shown yet) */
  if (S_menu.mapped) close_menu();
  if (S_lib.mapped) close_lib();
  poll_system(1);
  double t0 = now_ms();
  /* scale the screen down on the server (XRender, 3 ms) and fetch only the small image */
  Pixmap sm = cc_grab_small();
  imlib_context_set_drawable(sm);
  Imlib_Image g = imlib_create_image_from_drawable(0, 0, 0, SW / 4, SH / 4, 1);
  XFreePixmap(dpy, sm);
  imlib_context_set_image(g);
  int w = SW / 4, h = SH / 4; u32 *d = imlib_image_get_data();
  box_blur(d, w, h, 4);
  for (int i = 0; i < w * h; i++) { u32 p = d[i]; d[i] = RGBA(CR(p) * 7 / 10, CG(p) * 7 / 10, CB(p) * 7 / 10, 255); }
  imlib_image_put_back_data(d);
  imlib_context_set_anti_alias(1);
  Imlib_Image big = imlib_create_cropped_scaled_image(0, 0, w, h, SW, SH);
  imlib_free_image(); imlib_context_set_image(big);
  if (!cc_back) cc_back = malloc((size_t)SW * SH * 4);
  memcpy(cc_back, imlib_image_get_data_for_reading_only(), (size_t)SW * SH * 4);
  imlib_free_image();
  double t1 = now_ms();
  render_cc();
  XSync(dpy, False);
  if (prof) fprintf(stderr, "cc: grab+blur %.0fms render %.0fms\n", t1 - t0, now_ms() - t1);
}
static int cc_hit(int x, int y) { /* returns element id */
  int bw = 2 * CCU + CCG, q = bw / 4;
  int cx[4] = {ccx(0) + q + 2, ccx(0) + 3 * q - 2, ccx(0) + q + 2, ccx(0) + 3 * q - 2}, cy[4] = {ccy(0) + q + 2, ccy(0) + q + 2, ccy(0) + 3 * q - 2, ccy(0) + 3 * q - 2};
  for (int i = 0; i < 4; i++) if ((x - cx[i]) * (x - cx[i]) + (y - cy[i]) * (y - cy[i]) < 34 * 34) return 1 + i; /* 1 air 2 bt 3 wifi 4 rot */
  int r2 = ccy(2), r3 = ccy(3);
  if (x >= ccx(0) && x < ccx(0) + CCU && y >= r2 && y < r2 + CCU) return 10; /* lock */
  if (x >= ccx(1) && x < ccx(1) + CCU && y >= r2 && y < r2 + CCU) return 11; /* keyboard */
  if (x >= ccx(0) && x < ccx(0) + bw && y >= r3 && y < r3 + CCU) return 12;  /* settings */
  if (x >= ccx(2) && x < ccx(2) + CCU && y >= r2 && y < r2 + 2 * CCU + CCG) return 20; /* brightness */
  if (x >= ccx(3) && x < ccx(3) + CCU && y >= r2 && y < r2 + 2 * CCU + CCG) return 21; /* volume */
  if (x >= ccx(2) && x < ccx(2) + bw && y >= ccy(0) && y < ccy(0) + bw) return 30;
  return 0;
}
static void cc_slider_set(int id, int y) {
  double t0 = now_ms();
  int r2 = ccy(2), h = 2 * CCU + CCG; float v = clampf((float)(r2 + h - y) / h, 0, 1);
  if (id == 20) set_brightness((int)(v * bright_max));
  else volume = (int)(v * 100);
  /* partial redraw of the slider only */
  Canvas *c = &S_cc.cv; int x = id == 20 ? ccx(2) : ccx(3);
  for (int j = r2 - 2; j < r2 + h + 2; j++) memcpy(c->px + j * SW + x - 2, cc_back + j * SW + x - 2, (CCU + 4) * 4);
  cc_slider(c, x, r2, CCU, h, id == 20 ? (float)bright / bright_max : volume / 100.f, id == 20 ? "sun" : (volume ? "speaker" : "speaker-mute"));
  surf_push(&S_cc, x - 2, r2 - 2, CCU + 4, h + 4); surf_refresh(&S_cc, x - 2, r2 - 2, CCU + 4, h + 4);
  if (prof) { XSync(dpy, False); fprintf(stderr, "slider frame %.1fms\n", now_ms() - t0); }
}
static void close_cc(void) { surf_hide(&S_cc); XMoveWindow(dpy, S_cc.win, 0, 0); surf_drop(&S_cc); free(cc_back); cc_back = 0; }

/* ------------------------------------------------------------------ lock screen */
static void render_lock(void) {
  Surf *s = &S_lock; surf_need(s); Canvas *c = &s->cv;
  memcpy(c->px, wallpx, (size_t)SW * SH * 4);
  darken(c, 0, 0, SW, SH, .08f);
  /* widgets column (glass): battery ring + date */
  int wx = 48, wy = 250;
  glass_rr(c, wallblur, 0, 0, wx, wy, 160, 160, 34, &G_CLEAR);
  { /* battery ring */
    float cx = wx + 80, cy = wy + 70, R = 40, th = 7; float frac = clampf((bat_pct < 0 ? 0 : bat_pct) / 100.f, 0, 1);
    for (int y = (int)(cy - R - 2); y < cy + R + 2; y++) for (int x = (int)(cx - R - 2); x < cx + R + 2; x++) {
      float dx = x + .5f - cx, dy = y + .5f - cy, d = sqrtf(dx * dx + dy * dy);
      float cov = clampf(.5f - fabsf(d - (R - th / 2)) + th / 2, 0, 1); if (cov <= 0) continue;
      float ang = atan2f(dx, -dy); if (ang < 0) ang += 2 * (float)M_PI;
      int on = ang / (2 * (float)M_PI) <= frac;
      blend_px(&c->px[y * SW + x], on ? (bat_chg ? 0x34 : 255) : 255, on ? (bat_chg ? 0xC7 : 255) : 255, on ? (bat_chg ? 0x59 : 255) : 255, cov * (on ? 1 : .25f));
    }
    draw_glyph(c, bat_chg ? "bolt" : "power", 26, (int)cx, (int)cy, 0xFFFFFF, 1);
  }
  fill_rr(c, SW / 2 - 70, SH - 14, 140, 5, 2.5f, 0xFFFFFF, .9f);
  draw_battery(c, SW - 50, BAR_H / 2, 0xFFFFFF, bat_pct, bat_chg);
  draw_glyph(c, "wifi", 18, SW - 50 - 8 - text_w(F_barR, "100%") - 18, BAR_H / 2 + 1, 0xFFFFFF, wifi_up ? 1 : .35f);
  draw_glyph(c, "lock", 18, SW / 2, 28, 0xFFFFFF, .95f);
  surf_push(s, 0, 0, SW, SH);
  { char p2[16]; snprintf(p2, sizeof p2, "%d%%", bat_pct < 0 ? 0 : bat_pct); text(s, F_barR, SW - 58 - text_w(F_barR, p2), BAR_H / 2 + 5, 0xFFFFFF, 1, p2); }
  time_t t = time(0); struct tm *tm = localtime(&t); char tb[16], db[64], mb[16], dd[8];
  strftime(tb, sizeof tb, "%H:%M", tm); fmt_day(db, sizeof db, "%A, %B ", tm); strftime(mb, sizeof mb, "%a %b", tm); strftime(dd, sizeof dd, "%e", tm);
  char *d2 = dd; while (*d2 == ' ') d2++;
  text_c(s, F_date, SW / 2, 92, 0xFFFFFF, .92f, db);
  /* big clock with a subtle 'glass' look: soft shadow + slightly translucent white */
  int cw = text_w(F_clock, tb);
  text(s, F_clock, SW / 2 - cw / 2, 214 + 2, 0x0A2A6E, .25f, tb);
  text(s, F_clock, SW / 2 - cw / 2, 214, 0xF4F8FF, .96f, tb);
  text(s, F_ccT, 48, 92, 0xFFFFFF, .9f, mb);
  text(s, F_lockday, 44, 196, 0xFFFFFF, .95f, d2);
  char pct[16]; snprintf(pct, sizeof pct, "%d%%", bat_pct < 0 ? 0 : bat_pct);
  text_c(s, F_ccT, wx + 80, wy + 140, 0xFFFFFF, .95f, pct);
  text_c(s, F_ccS, SW / 2, SH - 32, 0xFFFFFF, .75f, "Swipe up to unlock");
  /* status (right) */
  surf_refresh(s, 0, 0, SW, SH);
}
static void show_lock(void) { poll_system(0); render_lock(); XMoveWindow(dpy, S_lock.win, 0, 0); surf_show(&S_lock); XRaiseWindow(dpy, S_bar.win); render_bar(); }
static void hide_lock(void) { surf_hide(&S_lock); XMoveWindow(dpy, S_lock.win, 0, 0); surf_drop(&S_lock); render_bar(); }

/* ------------------------------------------------------------------ App Library + search + keyboard */
static char query[64]; static int kbd_on, lib_shift, lib_res[MAXAPPS], nres;
#define LIB_COLS 8
#define LIB_PX 136
#define LIB_PY 132
#define LIB_X0 ((SW - LIB_COLS * LIB_PX) / 2)
#define LIB_Y0 128
#define KB_H 286
#define KB_Y (SH - KB_H)
static const char *krows[3] = {"qwertyuiop", "asdfghjkl", "zxcvbnm"};
static u32 *lib_back;
static void lib_filter(void) {
  nres = 0;
  int idx[MAXAPPS]; for (int i = 0; i < napps; i++) idx[i] = i;
  for (int i = 0; i < napps; i++) for (int j = i + 1; j < napps; j++) if (strcasecmp(apps[idx[j]].name, apps[idx[i]].name) < 0) { int t = idx[i]; idx[i] = idx[j]; idx[j] = t; }
  /* prefix matches of the name first, then other name/id substrings, then category hits */
  for (int pass = 0; pass < (query[0] ? 3 : 1); pass++)
    for (int k = 0; k < napps; k++) {
      App *a = &apps[idx[k]];
      if (query[0]) {
        int pre = !strncasecmp(a->name, query, strlen(query)) || !strncasecmp(a->id, query, strlen(query));
        int sub = strcasestr(a->name, query) || strcasestr(a->id, query);
        int cat = strlen(query) >= 3 && !strncasecmp(a->cat, query, strlen(query));
        if (pass == 0 && !pre) continue;
        if (pass == 1 && (pre || !sub)) continue;
        if (pass == 2 && (pre || sub || !cat)) continue;
      }
      lib_res[nres++] = idx[k];
    }
}
typedef struct { int x, y, w, h; char ch; int special; } Key; /* special: 1 shift 2 back 3 space 4 return 5 hide */
static Key keys[40]; static int nkeys;
static void kb_layout(void) {
  nkeys = 0; int kw = 92, kh = 58, g = 10, top = KB_Y + 18;
  for (int r = 0; r < 3; r++) {
    int n = strlen(krows[r]); int rw = n * kw + (n - 1) * g; int x0 = (SW - rw) / 2 + (r == 2 ? 0 : 0);
    for (int i = 0; i < n; i++) { Key k = {x0 + i * (kw + g), top + r * (kh + g), kw, kh, krows[r][i], 0}; keys[nkeys++] = k; }
  }
  int r2y = top + 2 * (kh + g);
  Key sh = {keys[19].x - g - 128, r2y, 128, kh, 0, 1}; keys[nkeys++] = sh;
  Key bk = {keys[25].x + kw + g, r2y, 128, kh, 0, 2}; keys[nkeys++] = bk;
  int r3y = top + 3 * (kh + g);
  Key sp = {SW / 2 - 300, r3y, 600, kh, ' ', 3}; keys[nkeys++] = sp;
  Key rt = {SW / 2 + 300 + g, r3y, 180, kh, 0, 4}; keys[nkeys++] = rt;
  Key hd = {SW / 2 - 300 - g - 180, r3y, 180, kh, 0, 5}; keys[nkeys++] = hd;
}
static int lib_ready; /* S_lib's pixmap holds the default (no query, no keyboard) page */
static void render_lib(void) {
  Surf *s = &S_lib; surf_need(s); Canvas *c = &s->cv;
  if (!lib_back) {
    lib_back = malloc((size_t)SW * SH * 4);
    for (int i = 0; i < SW * SH; i++) { u32 p = wallblur[i]; lib_back[i] = RGBA(CR(p) * 6 / 10, CG(p) * 6 / 10, CB(p) * 6 / 10, 255); }
  }
  lib_ready = !query[0] && !kbd_on;
  lib_filter();
  memcpy(c->px, lib_back, (size_t)SW * SH * 4);
  /* search field: glass capsule */
  int fw = 520, fx = SW / 2 - fw / 2, fy = 52, fh = 46;
  glass_rr(c, lib_back, 0, 0, fx, fy, fw, fh, fh / 2, &G_CLEAR);
  draw_glyph(c, "search", 20, fx + 26, fy + fh / 2, 0xFFFFFF, .85f);
  int maxrows = kbd_on ? 2 : 5;
  for (int k = 0; k < nres && k < LIB_COLS * maxrows; k++) {
    int x = LIB_X0 + (k % LIB_COLS) * LIB_PX + (LIB_PX - 64) / 2, y = LIB_Y0 + (k / LIB_COLS) * LIB_PY;
    icon_draw(c, app_icon(&apps[lib_res[k]], 64), 64, x, y, 0);
  }
  if (kbd_on) {
    glass_rr(c, lib_back, 0, 0, -30, KB_Y, SW + 60, KB_H + 40, 30, &G_KBD);
    kb_layout();
    for (int i = 0; i < nkeys; i++) {
      Key *k = &keys[i];
      fill_rr(c, k->x, k->y + 1, k->w, k->h, 9, 0x000000, .10f);
      int alt = k->special == 1 || k->special == 2 || k->special == 5;
      fill_rr(c, k->x, k->y, k->w, k->h, 9, alt ? 0xB6BAC4 : 0xFFFFFF, k->special == 4 ? 0 : 1);
      if (k->special == 4) fill_rr(c, k->x, k->y, k->w, k->h, 9, 0x0088FF, 1);
      const char *g = k->special == 1 ? "shift" : k->special == 2 ? "backspace" : k->special == 4 ? "return" : k->special == 5 ? "keyboard" : 0;
      if (g) draw_glyph(c, g, 24, k->x + k->w / 2, k->y + k->h / 2, k->special == 4 ? 0xFFFFFF : 0x000000, lib_shift && k->special == 1 ? 1 : .8f);
    }
  }
  surf_push(s, 0, 0, SW, SH);
  if (query[0]) text(s, F_search, fx + 46, fy + fh / 2 + 6, 0xFFFFFF, 1, query);
  else text(s, F_search, fx + 46, fy + fh / 2 + 6, 0xFFFFFF, .6f, "Search apps");
  if (query[0]) { int qw = text_w(F_search, query); text(s, F_search, fx + 46 + qw + 1, fy + fh / 2 + 6, 0x0088FF, 1, "|"); }
  for (int k = 0; k < nres && k < LIB_COLS * maxrows; k++) {
    int x = LIB_X0 + (k % LIB_COLS) * LIB_PX, y = LIB_Y0 + (k / LIB_COLS) * LIB_PY;
    char nm[80]; ellipsize(F_label, apps[lib_res[k]].name, nm, LIB_PX - 14);
    text_shadow_c(s, F_label, x + LIB_PX / 2, y + 64 + 18, nm);
  }
  if (!nres) text_c(s, F_title, SW / 2, LIB_Y0 + 60, 0xFFFFFF, .8f, "No Results");
  if (kbd_on) for (int i = 0; i < nkeys; i++) {
    Key *k = &keys[i]; char t[16] = "";
    if (!k->special) { t[0] = lib_shift ? k->ch - 32 : k->ch; t[1] = 0; }
    else if (k->special == 3) strcpy(t, "space");
    if (t[0]) text_c(s, k->special == 3 ? F_menu : F_key, k->x + k->w / 2, k->y + k->h / 2 + (k->special == 3 ? 6 : 8), 0x000000, k->special == 3 ? .6f : 1, t);
  }
  surf_refresh(s, 0, 0, SW, SH);
}
static void lib_prepare(void) { /* the default page is cached in S_lib's pixmap: opening costs nothing */
  query[0] = 0; kbd_on = 0; lib_shift = 0;
  if (lib_ready) return;
  double t0 = now_ms();
  render_lib(); XSync(dpy, False);
  surf_drop(&S_lib); free(lib_back); lib_back = 0; /* keep only the server pixmap */
  if (prof) fprintf(stderr, "library render %.0fms\n", now_ms() - t0);
}
static void close_lib(void) {
  surf_hide(&S_lib); XMoveWindow(dpy, S_lib.win, 0, 0);
  if (!lib_ready) { query[0] = 0; kbd_on = 0; lib_shift = 0; render_lib(); } /* reset the cache to the default page */
  surf_drop(&S_lib); free(lib_back); lib_back = 0;
}
static int lib_hit_icon(int x, int y) {
  int maxrows = kbd_on ? 2 : 5;
  for (int k = 0; k < nres && k < LIB_COLS * maxrows; k++) { int ix = LIB_X0 + (k % LIB_COLS) * LIB_PX, iy = LIB_Y0 + (k / LIB_COLS) * LIB_PY; if (x >= ix && x < ix + LIB_PX && y >= iy - 6 && y < iy + LIB_PY - 20) return lib_res[k]; }
  return -1;
}
static void lib_key(int special, char ch) {
  int n = strlen(query);
  if (special == 2) { if (n) query[n - 1] = 0; }
  else if (special == 1) { lib_shift = !lib_shift; }
  else if (special == 4) { lib_filter(); if (nres) { int a = lib_res[0]; close_lib(); launch_app(a); return; } }
  else if (special == 5) { kbd_on = 0; }
  else if (n < 40) { query[n] = special == 3 ? ' ' : (lib_shift ? ch - 32 : ch); query[n + 1] = 0; lib_shift = 0; }
  render_lib();
}

/* ------------------------------------------------------------------ window rounding (SHAPE) */
typedef struct { Window w; int sw, sh; } Shaped; static Shaped shp[128]; static int nshp;
static void round_frame(Window w) {
  XWindowAttributes wa; if (!XGetWindowAttributes(dpy, w, &wa) || wa.override_redirect) return;
  if (w == S_desk.win || w == S_bar.win) return;
  int slot = -1; for (int i = 0; i < nshp; i++) if (shp[i].w == w) slot = i;
  if (slot >= 0 && shp[slot].sw == wa.width && shp[slot].sh == wa.height) return;
  if (slot < 0) { if (nshp >= 128) nshp = 0; slot = nshp++; shp[slot].w = w; }
  shp[slot].sw = wa.width; shp[slot].sh = wa.height;
  int full = wa.width >= SW - 2 && wa.height >= SH - BAR_H - HOMEBAR_H - 2;
  if (full || wa.width < 60 || wa.height < 40) { XShapeCombineMask(dpy, w, ShapeBounding, 0, 0, None, ShapeSet); return; }
  int R = 22, W = wa.width, H = wa.height;

  Pixmap m = XCreatePixmap(dpy, w, W, H, 1); GC gc = XCreateGC(dpy, m, 0, 0);
  XSetForeground(dpy, gc, 0); XFillRectangle(dpy, m, gc, 0, 0, W, H); XSetForeground(dpy, gc, 1);
  XFillRectangle(dpy, m, gc, R, 0, W - 2 * R, H); XFillRectangle(dpy, m, gc, 0, R, W, H - 2 * R);
  for (int y = 0; y < R; y++) { /* continuous-ish corner rows */
    float dy = R - y - .5f; float dx = R * powf(1 - powf(dy / R, 2.6f), 1 / 2.6f); int off = (int)(R - dx + .5f);
    XDrawLine(dpy, m, gc, off, y, W - 1 - off, y); XDrawLine(dpy, m, gc, off, H - 1 - y, W - 1 - off, H - 1 - y);
  }
  XShapeCombineMask(dpy, w, ShapeBounding, 0, 0, m, ShapeSet);
  XFreeGC(dpy, gc); XFreePixmap(dpy, m);
}

/* ------------------------------------------------------------------ modal dimming
   iOS dims the app behind an alert. No compositor, so: grab the screen once, darken it,
   show it as an override-redirect layer and raise the dialog's frame above it. */
static Window dim_frame; static double dim_at;
static Window frame_of(Window w) { Window r, p = w, *ch; unsigned n; Window cur = w;
  for (;;) { if (!XQueryTree(dpy, cur, &r, &p, &ch, &n)) return w; if (ch) XFree(ch); if (p == r || !p) return cur; cur = p; } }
static void update_dim(void) {
  unsigned long n; long *l = get_prop(root, A_NET_CLIENT_LIST, XA_WINDOW, &n); Window modal = 0;
  for (unsigned long i = 0; i < n; i++) {
    Window w = (Window)l[i], tf = 0; unsigned long k; int m = 0, hid = 0;
    if (!XGetTransientForHint(dpy, w, &tf) || !tf) continue;
    long *st = get_prop(w, A_NET_WM_STATE, XA_ATOM, &k);
    for (unsigned long j = 0; st && j < k; j++) { if ((Atom)st[j] == A_NET_WM_STATE_MODAL) m = 1; if ((Atom)st[j] == A_NET_WM_STATE_HIDDEN) hid = 1; }
    if (st) XFree(st);
    if (m && !hid) modal = w;
  }
  if (l) XFree(l);
  if (!modal) { if (S_dim.mapped) { surf_hide(&S_dim); surf_drop(&S_dim); } dim_frame = 0; return; }
  Window f = frame_of(modal);
  XWindowAttributes fa;
  if (f == modal || !XGetWindowAttributes(dpy, f, &fa) || fa.map_state != IsViewable) { dim_at = now_ms() + 500; return; }
  XWindowChanges wc; wc.sibling = f; wc.stack_mode = Below; /* our own window: not redirected by the WM */
  if (S_dim.mapped && f == dim_frame) { XConfigureWindow(dpy, S_dim.win, CWSibling | CWStackMode, &wc); return; }
  dim_frame = f;
  XWindowAttributes wa; XGetWindowAttributes(dpy, f, &wa);
  surf_need(&S_dim); Canvas *c = &S_dim.cv;
  imlib_context_set_drawable(root);
  Imlib_Image g = imlib_create_image_from_drawable(0, 0, 0, SW, SH, 1);
  imlib_context_set_image(g);
  const u32 *d = imlib_image_get_data_for_reading_only();
  for (int i = 0; i < SW * SH; i++) { u32 p = d[i]; c->px[i] = RGBA(CR(p) * 66 / 100, CG(p) * 66 / 100, CB(p) * 66 / 100, 255); }
  imlib_free_image();
  /* soft shadow under the dialog */
  shadow_rr(c, wa.x, wa.y + 8, wa.width, wa.height, 22, 18, .22f);
  surf_push(&S_dim, 0, 0, SW, SH);
  XClearWindow(dpy, S_dim.win);
  XConfigureWindow(dpy, S_dim.win, CWSibling | CWStackMode, &wc);
  if (!S_dim.mapped) { XMapWindow(dpy, S_dim.win); S_dim.mapped = 1; }
}
/* ------------------------------------------------------------------ mode & misc */
static int dock_revealed; static double snap_at; static void dock_unreveal(int animate); static void motion_on_clients(void);
static void update_mode(void) {
  refresh_clients();
  int vis_app = 0; for (int i = 0; i < ncl; i++) if (!cl[i].hidden) vis_app = 1;
  int old = mode_app; mode_app = vis_app;
  if (mode_app) {
    if (dock_revealed) dock_fresh(); else { surf_hide(&S_dock); dock_stale = 1; }
    if (!S_hbar.mapped) { render_hbar(); surf_show(&S_hbar); } sample_at = now_ms() + 500;
    if (!old) snap_at = now_ms() + 1500; /* first thumbnail once the app has painted */
  } else {
    if (dock_revealed) dock_unreveal(0);
    surf_hide(&S_hbar); dock_fresh(); if (!S_dock.mapped) surf_show(&S_dock); else restack();
  }
  render_bar();
  dim_at = now_ms() + 700; /* let the dialog and its parent paint first */
  restack();
  motion_on_clients();
}
static void go_home(void) { for (int i = 0; i < ncl; i++) if (!cl[i].hidden) iconify(cl[i].w); }
static void motion_invalidate(void);
static void reload_all(void) { load_apps(); refresh_clients(); lib_ready = 0; motion_invalidate(); render_desk(-1); dock_stale = 1; update_mode(); }
static void open_cc(void); static void open_lib(void); static void cmd_home(void); static void cmd_switcher(void);
static void handle_cmd(char *l) {
  l[strcspn(l, "\r\n")] = 0;
  if (!strcmp(l, "home")) cmd_home();
  else if (!strcmp(l, "cc")) { if (S_cc.mapped) close_cc(); else open_cc(); }
  else if (!strcmp(l, "lock")) show_lock();
  else if (!strcmp(l, "unlock")) hide_lock();
  else if (!strcmp(l, "library")) open_lib();
  else if (!strcmp(l, "switcher")) cmd_switcher();
  else if (!strcmp(l, "reload")) reload_all();
  else if (!strncmp(l, "launch ", 7)) { int i = app_by_id(l + 7); if (i < 0) { load_apps(); i = app_by_id(l + 7); } if (i >= 0) launch_app(i); }
  else if (!strcmp(l, "quit")) exit(0);
}
static int ctl(int argc, char **argv) {
  char msg[256] = ""; for (int i = 2; i < argc; i++) { strcat(msg, argv[i]); strcat(msg, i + 1 < argc ? " " : "\n"); }
  int fd = open(FIFO, O_WRONLY | O_NONBLOCK); if (fd < 0) return 1;
  int r = write(fd, msg, strlen(msg)); close(fd); return r > 0 ? 0 : 1;
}

/* ================================================================== motion
   No compositor, no GPU: every animation is a sequence of server-side blits of cached pixmaps.
   * zooms (app open / close / switch) and the App Switcher are drawn into P_back (16 bpp pixmap
     on the server) with XRender (nearest-neighbour scaled snapshots, rounded corners through
     clip rectangles) and only the dirty rectangle is copied into anim_win, an override-redirect
     window with background None that starts below the status bar (mapping it changes nothing
     on screen, so there is no flash).
   * slides (Control Center, App Library, lock screen, dock reveal) move the already rendered
     override-redirect window itself (XMoveWindow: the server just moves its bits, ~5 ms).
   * home page drag composites per-page ARGB icon layers over the static wallpaper.
   The panel is rotated in software by the X server (ShadowFB + Rotate CW): every damaged pixel
   costs ~15-25 ns, a full 1280x800 update ~16-25 ms, so dirty areas are kept small.
   CLOCK_MONOTONIC timing: timed animations drop frames instead of slowing down. */
static XRenderPictFormat *F16, *F32, *FA8;
static Picture mask_pic, solid_white, solid_shadow, pic_barwin;
static Pixmap P_back, P_grab, P_bd, P_dim, P_barhome, wall_pm;
static Picture pic_back, pic_grab, pic_bd, pic_dim, pic_barhome;
static XftDraw *xd_back; static GC gcc; static Window grab_win; static double back_used, dim_used;
static int gest; /* active finger gesture (G_*) */
static int noanim;
#define AY BAR_H            /* the overlay covers y >= AY: the real status bar stays visible */
#define APP_H (SH - AY)
#define IPS 128             /* server-side icon size */
#define SNW 640             /* half-res snapshot of the app area (1280x770) */
#define SNH 385
#define CW 440              /* App Switcher card */
#define CH 265

static float ease_out(float p) { p = clampf(p, 0, 1); float q = 1 - p; return 1 - q * q * q; }
static float ease_out4(float p) { p = clampf(p, 0, 1); float q = 1 - p; return 1 - q * q * q * q; }
static float lerpf(float a, float b, float t) { return a + (b - a) * t; }
typedef struct { int x0, y0, x1, y1; } IR;
static RF rf(float x, float y, float w, float h) { RF r = {x, y, w, h}; return r; }
static RF rf_lerp(RF a, RF b, float t) { return rf(lerpf(a.x, b.x, t), lerpf(a.y, b.y, t), lerpf(a.w, b.w, t), lerpf(a.h, b.h, t)); }
static IR ir_mk(int x, int y, int w, int h) { IR i = {x, y, x + w, y + h}; return i; }
static IR ir_of(RF r) { IR i = {(int)floorf(r.x), (int)floorf(r.y), (int)ceilf(r.x + r.w), (int)ceilf(r.y + r.h)}; return i; }
static int ir_empty(IR a) { return a.x1 <= a.x0 || a.y1 <= a.y0; }
static IR ir_union(IR a, IR b) {
  if (ir_empty(a)) return b; if (ir_empty(b)) return a;
  IR r = {a.x0 < b.x0 ? a.x0 : b.x0, a.y0 < b.y0 ? a.y0 : b.y0, a.x1 > b.x1 ? a.x1 : b.x1, a.y1 > b.y1 ? a.y1 : b.y1}; return r;
}
static IR ir_isect(IR a, IR b) { IR r = {a.x0 > b.x0 ? a.x0 : b.x0, a.y0 > b.y0 ? a.y0 : b.y0, a.x1 < b.x1 ? a.x1 : b.x1, a.y1 < b.y1 ? a.y1 : b.y1}; return r; }
static IR ir_screen(IR a) { return ir_isect(a, ir_mk(0, AY, SW, APP_H)); }
static IR ir_pad(IR a, int p) { a.x0 -= p; a.y0 -= p; a.x1 += p; a.y1 += p; return a; }

/* ---- frame statistics (TSHELL_PROF=1 / TSHELL_DEBUG=1 -> /tmp/tshell.log) */
typedef struct { const char *name; int n; double sum, max, t0; short ft[48]; } FStat;
static FStat fs_drag;
static void fs_start(FStat *f, const char *nm) { f->name = nm; f->n = 0; f->sum = f->max = 0; f->t0 = now_ms(); }
static void fs_add(FStat *f, double ms) { if (f->n < 48) f->ft[f->n] = (short)(ms + .5); f->n++; f->sum += ms; if (ms > f->max) f->max = ms; }
static void fs_end(FStat *f) {
  if (prof && f->n && f->name) {
    fprintf(stderr, "anim %-15s %3d frames %5.0f ms  avg %5.1f  max %5.1f ms/frame (%.0f fps) [", f->name, f->n, now_ms() - f->t0, f->sum / f->n, f->max, f->n * 1000.0 / fmax(1, now_ms() - f->t0));
    for (int i = 0; i < f->n && i < 48; i++) fprintf(stderr, i ? " %d" : "%d", f->ft[i]);
    fprintf(stderr, "]\n");
  }
  f->name = 0;
}
/* TSHELL_DUMP=1: every animation frame is read back from the screen into /tmp/frames/NNNN.raw
   (RGB565 1280x800) for frame strips; TSHELL_SLOWMO=n stretches timed animations (debug only) */
static int dump_on, dump_n; static float slowmo = 1;
static void dump_frame(void) {
  if (!dump_on) return;
  XImage *im = XGetImage(dpy, root, 0, 0, SW, SH, AllPlanes, ZPixmap); if (!im) return;
  char p[64]; snprintf(p, sizeof p, "/tmp/frames/%04d.raw", dump_n++); FILE *f = fopen(p, "w");
  if (f) { for (int y = 0; y < SH; y++) fwrite(im->data + y * im->bytes_per_line, 2, SW, f); fclose(f); }
  XDestroyImage(im);
}
typedef void (*AnimFn)(void *ctx, float p);
static int fskip; /* set by a frame function that had nothing to draw */
static void run_anim(const char *name, double dur, AnimFn fn, void *ctx) {
  FStat fs; fs_start(&fs, name); dur *= slowmo;
  double t0 = now_ms() - 16; /* first frame already shows motion */
  for (;;) {
    double f0 = now_ms(); float p = (float)((f0 - t0) / dur); if (p > 1) p = 1;
    fskip = 0; fn(ctx, p);
    if (fskip) { if (p >= 1) break; usleep(4000); continue; }
    XSync(dpy, False);
    double f1 = now_ms(); fs_add(&fs, f1 - f0); dump_frame();
    if (p >= 1) break;
    if (f1 - f0 < 15) usleep((useconds_t)((15 - (f1 - f0)) * 1000)); /* cap ~60 fps */
  }
  fs_end(&fs);
}
/* ---- velocity of the finger (px/ms) over the last ~90 ms */
typedef struct { double t; float x, y; } VS; static VS vs[16]; static int vsn;
static void vel_reset(void) { vsn = 0; }
static void vel_add(float x, float y) { if (vsn == 16) { memmove(vs, vs + 1, 15 * sizeof(VS)); vsn = 15; } vs[vsn].t = now_ms(); vs[vsn].x = x; vs[vsn].y = y; vsn++; }
static void vel_get(float *vx, float *vy) {
  *vx = *vy = 0; if (vsn < 2) return;
  int i = vsn - 1, j = i; while (j > 0 && vs[i].t - vs[j - 1].t < 90) j--;
  double dt = vs[i].t - vs[j].t; if (now_ms() - vs[i].t > 120 || dt < 8) return;
  *vx = (float)((vs[i].x - vs[j].x) / dt); *vy = (float)((vs[i].y - vs[j].y) / dt);
}

/* ---- XRender helpers */
static Picture alpha_mask(float a) {
  XRenderColor c = {0, 0, 0, (unsigned short)(clampf(a, 0, 1) * 65535)};
  XRenderFillRectangle(dpy, PictOpSrc, mask_pic, &c, 0, 0, 1, 1); return mask_pic;
}
static void xform(Picture p, double sx, double sy, double tx, double ty, int bilinear) {
  XTransform t = {{{XDoubleToFixed(sx), 0, XDoubleToFixed(tx)}, {0, XDoubleToFixed(sy), XDoubleToFixed(ty)}, {0, 0, XDoubleToFixed(1)}}};
  XRenderSetPictureTransform(dpy, p, &t); XRenderSetPictureFilter(dpy, p, bilinear ? "bilinear" : "nearest", 0, 0);
}
static void xform_id(Picture p) { xform(p, 1, 1, 0, 0, 0); }
static int rr_rects(XRectangle *o, int x, int y, int w, int h, int r) { /* rounded rect as row spans */
  int n = 0; if (r * 2 > w) r = w / 2; if (r * 2 > h) r = h / 2;
  if (r < 1) { o[0].x = x; o[0].y = y; o[0].width = w; o[0].height = h; return 1; }
  for (int k = 0; k < r; k++) {
    float dy = r - k - .5f, dx = r * powf(1 - powf(dy / r, 2.6f), 1 / 2.6f); int off = (int)(r - dx + .5f);
    o[n].x = x + off; o[n].y = y + k; o[n].width = w - 2 * off; o[n].height = 1; n++;
    o[n].x = x + off; o[n].y = y + h - 1 - k; o[n].width = w - 2 * off; o[n].height = 1; n++;
  }
  o[n].x = x; o[n].y = y + r; o[n].width = w; o[n].height = h - 2 * r; n++;
  return n;
}
static void clip_rr(Picture p, IR d, int r) { XRectangle rr[140]; if (r > 64) r = 64; int n = rr_rects(rr, d.x0, d.y0, d.x1 - d.x0, d.y1 - d.y0, r); XRenderSetPictureClipRectangles(dpy, p, 0, 0, rr, n); }
static void clip_none(Picture p) { XRenderPictureAttributes pa; pa.clip_mask = None; XRenderChangePicture(dpy, p, CPClipMask, &pa); }
static Picture mkpic(Pixmap pm, XRenderPictFormat *f) { return XRenderCreatePicture(dpy, pm, f, 0, 0); }
static void mkpix16(Pixmap *pm, Picture *pic, int w, int h) { if (!*pm) { *pm = XCreatePixmap(dpy, root, w, h, depth); *pic = mkpic(*pm, F16); } }
static void freepix(Pixmap *pm, Picture *pic) { if (*pic) XRenderFreePicture(dpy, *pic); if (*pm) XFreePixmap(dpy, *pm); *pic = 0; *pm = 0; }

static void motion_init(void) {
  noanim = getenv("TSHELL_NOANIM") != 0;
  dump_on = getenv("TSHELL_DUMP") != 0; if (dump_on) mkdir("/tmp/frames", 0755);
  if (getenv("TSHELL_SLOWMO")) slowmo = clampf(atof(getenv("TSHELL_SLOWMO")), .1f, 20);
  F16 = XRenderFindVisualFormat(dpy, vis); F32 = XRenderFindStandardFormat(dpy, PictStandardARGB32); FA8 = XRenderFindStandardFormat(dpy, PictStandardA8);
  XSetWindowAttributes wa; wa.override_redirect = 1; wa.background_pixmap = None; wa.border_pixel = 0; wa.colormap = cmap;
  wa.event_mask = ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
  anim_win = XCreateWindow(dpy, root, 0, AY, SW, APP_H, 0, depth, InputOutput, vis, CWOverrideRedirect | CWBackPixmap | CWBorderPixel | CWColormap | CWEventMask, &wa);
  XClassHint ch = {"tshell", "TShell"}; XSetClassHint(dpy, anim_win, &ch);
  XGCValues gv; gv.graphics_exposures = False; gcc = XCreateGC(dpy, root, GCGraphicsExposures, &gv);
  { XSetWindowAttributes ia; ia.override_redirect = 1; ia.event_mask = ButtonPressMask | ButtonReleaseMask | PointerMotionMask;
    bar_in = XCreateWindow(dpy, root, 0, 0, SW, BAR_H, 0, 0, InputOnly, CopyFromParent, CWOverrideRedirect | CWEventMask, &ia);
    XSetClassHint(dpy, bar_in, &ch); XMapRaised(dpy, bar_in); }
  Pixmap m = XCreatePixmap(dpy, root, 1, 1, 8); XRenderPictureAttributes pa; pa.repeat = RepeatNormal;
  mask_pic = XRenderCreatePicture(dpy, m, FA8, CPRepeat, &pa);
  XRenderColor w = {0xffff, 0xffff, 0xffff, 0xffff}, sh = {0, 0, 0, 0x5999};
  solid_white = XRenderCreateSolidFill(dpy, &w); solid_shadow = XRenderCreateSolidFill(dpy, &sh);
  pic_barwin = mkpic(S_bar.win, F16);
  if (!wall_pm) { /* root background missing: own wallpaper pixmap */
    wall_pm = XCreatePixmap(dpy, root, SW, SH, depth);
    imlib_context_set_image(wall_img); imlib_context_set_drawable(wall_pm); imlib_context_set_dither(1); imlib_render_image_on_drawable(0, 0);
  }
}
static void back_need(void) {
  if (!P_back) { mkpix16(&P_back, &pic_back, SW, SH); xd_back = XftDrawCreate(dpy, P_back, vis, cmap); }
  back_used = now_ms();
}
static void bd_need(void) { mkpix16(&P_bd, &pic_bd, SW, SH); }
static void anim_show(void) { if (!anim_mapped) { XMapRaised(dpy, anim_win); anim_mapped = 1; } restack(); }
static void anim_hide(void) {
  if (anim_mapped) { XUnmapWindow(dpy, anim_win); anim_mapped = 0; }
  XMoveWindow(dpy, anim_win, 0, AY); XSetWindowBackgroundPixmap(dpy, anim_win, None); back_used = now_ms();
}
static void present(IR r) {
  r = ir_screen(r); if (ir_empty(r)) return;
  XCopyArea(dpy, P_back, anim_win, gcc, r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0, r.x0, r.y0 - AY);
}
static void grab_screen(Window owner) { /* what is on screen now, incl. override-redirect layers (2.7 ms) */
  mkpix16(&P_grab, &pic_grab, SW, SH);
  XSetSubwindowMode(dpy, gcc, IncludeInferiors); XCopyArea(dpy, root, P_grab, gcc, 0, 0, SW, SH, 0, 0); XSetSubwindowMode(dpy, gcc, ClipByChildren);
  grab_win = owner;
}
static Pixmap cc_grab_small(void) { /* screen scaled to 1/4 on the server, for the Control Center blur */
  Pixmap sm = XCreatePixmap(dpy, root, SW / 4, SH / 4, depth); Picture ps = mkpic(sm, F16);
  XRenderPictureAttributes pa; pa.subwindow_mode = IncludeInferiors;
  Picture pr = XRenderCreatePicture(dpy, root, F16, CPSubwindowMode, &pa);
  xform(pr, 4, 4, 0, 0, 1);
  XRenderComposite(dpy, PictOpSrc, pr, None, ps, 0, 0, 0, 0, 0, 0, SW / 4, SH / 4);
  XRenderFreePicture(dpy, pr); XRenderFreePicture(dpy, ps);
  return sm;
}

/* ---- server-side icons (premultiplied ARGB, 128 px) and splash colours */
static Picture icon_pic(App *a) {
  if (a->ipic) return a->ipic;
  u32 *px = make_icon(a, IPS);
  for (int i = 0; i < IPS * IPS; i++) { u32 p = px[i], A = CA(p); px[i] = RGBA(CR(p) * A / 255, CG(p) * A / 255, CB(p) * A / 255, A); }
  XImage *im = XCreateImage(dpy, vis, 32, ZPixmap, 0, (char *)px, IPS, IPS, 32, 0);
  a->ipm = XCreatePixmap(dpy, root, IPS, IPS, 32); GC g = XCreateGC(dpy, a->ipm, 0, 0);
  XPutImage(dpy, a->ipm, g, im, 0, 0, 0, 0, IPS, IPS); XFreeGC(dpy, g); XDestroyImage(im);
  a->ipic = mkpic(a->ipm, F32);
  return a->ipic;
}
static u32 app_splash(App *a) { /* launch "screen": dark for dark icons (terminal), light otherwise */
  if (a->splash) return a->splash & 0xFFFFFF;
  u32 *ic = app_icon(a, 76); double l = 0, w = 0;
  for (int i = 0; i < 76 * 76; i++) { float al = CA(ic[i]) / 255.f; l += (.3f * CR(ic[i]) + .59f * CG(ic[i]) + .11f * CB(ic[i])) * al; w += al; }
  a->splash = (w > 0 && l / w < 90 ? 0x1C1C1E : 0xEFF2F7) | 0x1000000;
  return a->splash & 0xFFFFFF;
}
static XRenderColor xrc(u32 c) { XRenderColor r = {CR(c) * 257, CG(c) * 257, CB(c) * 257, 0xffff}; return r; }

/* ---- per-window snapshots: half-res app area + status bar strip + switcher card (cached) */
typedef struct { Window w; Pixmap half, bar, card; Picture hpic, bpic, cpic; double t, ct, used; } Snap;
#define NSNAP 6
static Snap snaps[NSNAP];
static Snap *snap_find(Window w) { if (!w) return 0; for (int i = 0; i < NSNAP; i++) if (snaps[i].w == w && snaps[i].half) return &snaps[i]; return 0; }
static void snap_free(Snap *s) { freepix(&s->half, &s->hpic); freepix(&s->bar, &s->bpic); freepix(&s->card, &s->cpic); memset(s, 0, sizeof *s); }
static void snap_drop(Window w) { for (int i = 0; i < NSNAP; i++) if (snaps[i].w == w) snap_free(&snaps[i]); if (grab_win == w) grab_win = 0; }
static Snap *snap_slot(Window w) {
  Snap *s = 0;
  for (int i = 0; i < NSNAP && !s; i++) if (snaps[i].w == w) s = &snaps[i];
  for (int i = 0; i < NSNAP && !s; i++) if (!snaps[i].w) s = &snaps[i];
  if (!s) { s = &snaps[0]; for (int i = 1; i < NSNAP; i++) if (snaps[i].used < s->used) s = &snaps[i]; snap_free(s); }
  s->w = w; mkpix16(&s->half, &s->hpic, SNW, SNH); mkpix16(&s->bar, &s->bpic, SW, BAR_H);
  return s;
}
static void snap_from_grab(void) { /* P_grab -> 2x2 box-filtered half-res snapshot of grab_win */
  if (!grab_win || !P_grab) return;
  double t0 = now_ms();
  Snap *s = snap_slot(grab_win);
  xform(pic_grab, 2, 2, 0, AY, 1); /* bilinear sampling exactly between 4 pixels = box filter */
  XRenderComposite(dpy, PictOpSrc, pic_grab, None, s->hpic, 0, 0, 0, 0, 0, 0, SNW, SNH);
  xform_id(pic_grab);
  XCopyArea(dpy, P_grab, s->bar, gcc, 0, 0, SW, BAR_H, 0, 0);
  s->t = s->used = now_ms();
  if (prof) { XSync(dpy, False); fprintf(stderr, "snapshot %.1fms\n", now_ms() - t0); }
}
static Picture snap_card(Snap *s) {
  if (!s->card) { mkpix16(&s->card, &s->cpic, CW, CH); s->ct = 0; }
  if (s->ct < s->t) {
    xform(s->hpic, (double)SNW / CW, (double)SNH / CH, 0, 0, 1);
    XRenderComposite(dpy, PictOpSrc, s->hpic, None, s->cpic, 0, 0, 0, 0, 0, 0, CW, CH);
    xform_id(s->hpic); s->ct = s->t;
  }
  return s->cpic;
}
static Window front_win(void) {
  for (int i = 0; i < ncl; i++) if (cl[i].w == active && !cl[i].hidden) return active;
  for (int i = ncl - 1; i >= 0; i--) if (!cl[i].hidden) return cl[i].w;
  return 0;
}
static App *app_of_win(Window w, int *ai) {
  *ai = -1;
  for (int i = 0; i < ncl; i++) if (cl[i].w == w) { if (cl[i].app >= 0) { *ai = cl[i].app; return &apps[cl[i].app]; } return xapp_for(&cl[i]); }
  return 0;
}
static int snap_allowed(void) {
  return mode_app && !anim_mapped && !S_cc.mapped && !S_lib.mapped && !S_lock.mapped && !S_dim.mapped && !S_menu.mapped && !dock_revealed && !press_kind;
}
static void snap_now(void) { Window w = front_win(); if (w) { grab_screen(w); snap_from_grab(); } }

/* ---- status bar cross-fade: S_bar's pixmap below, 'top' blended over it, drawn into the window */
static void bar_snap_style(int style) { /* render the bar in 'style' into P_barhome, then restore */
  mkpix16(&P_barhome, &pic_barhome, SW, BAR_H);
  bar_force = style; render_bar(); XCopyArea(dpy, S_bar.pm, P_barhome, gcc, 0, 0, SW, BAR_H, 0, 0);
  bar_force = -1; render_bar();
}
static void bar_blend(Picture top, float a) {
  XCopyArea(dpy, S_bar.pm, S_bar.win, gcc, 0, 0, SW, BAR_H, 0, 0);
  if (top && a > .01f) XRenderComposite(dpy, PictOpOver, top, a >= .99f ? None : alpha_mask(a), pic_barwin, 0, 0, 0, 0, 0, 0, SW, BAR_H);
}

/* ---- backdrops */
enum { BD_HOME, BD_PIX, BD_GRAB };
static IR dock_box(void) { return ir_mk(S_dock.x, S_dock.y, S_dock.w, S_dock.h); }
static void comp_home(IR r, float dock_a) { /* desktop + dock (dock faded by dock_a) */
  XCopyArea(dpy, S_desk.pm, P_back, gcc, r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0, r.x0, r.y0);
  IR d = ir_isect(r, dock_box());
  if (dock_a > .01f && !ir_empty(d)) {
    if (dock_a > .99f) XCopyArea(dpy, S_dock.pm, P_back, gcc, d.x0 - S_dock.x, d.y0 - S_dock.y, d.x1 - d.x0, d.y1 - d.y0, d.x0, d.y0);
    else { Picture dp = mkpic(S_dock.pm, F16); XRenderComposite(dpy, PictOpOver, dp, alpha_mask(dock_a), pic_back, d.x0 - S_dock.x, d.y0 - S_dock.y, 0, 0, d.x0, d.y0, d.x1 - d.x0, d.y1 - d.y0); XRenderFreePicture(dpy, dp); }
  }
}
static void draw_bd(int bd, IR r, float dock_a) {
  r = ir_screen(r); if (ir_empty(r)) return;
  if (bd == BD_HOME) comp_home(r, dock_a);
  else XCopyArea(dpy, bd == BD_PIX ? P_bd : P_grab, P_back, gcc, r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0, r.x0, r.y0);
}

/* ---- cards: a window snapshot (cropped to the card's aspect, top aligned) or a splash */
typedef struct { int kind; Picture src; float sw, sh, sy0; App *app; u32 col; } CardSrc;
static void card_src(CardSrc *cs, Window w, App *a) {
  memset(cs, 0, sizeof *cs); cs->app = a; Snap *s;
  if (w && w == grab_win && P_grab) { cs->src = pic_grab; cs->sw = SW; cs->sh = APP_H; cs->sy0 = AY; }
  else if ((s = snap_find(w))) { cs->src = s->hpic; cs->sw = SNW; cs->sh = SNH; s->used = now_ms(); }
  else { cs->kind = 1; cs->col = a ? app_splash(a) : 0xEFF2F7; }
}
static void draw_card(CardSrc *cs, RF r, float rad, float alpha, float ia, float isz) {
  IR d = ir_of(r); int w = d.x1 - d.x0, h = d.y1 - d.y0; if (w < 2 || h < 2 || alpha < .01f) return;
  clip_rr(pic_back, d, (int)(rad + .5f));
  Picture mk = alpha >= .99f ? None : alpha_mask(alpha);
  if (cs->kind == 0) {
    float asp = (float)w / h, sasp = cs->sw / cs->sh, cw = cs->sw, chh = cs->sh, cx = 0;
    if (asp < sasp) { cw = cs->sh * asp; cx = (cs->sw - cw) / 2; } else chh = cs->sw / asp;
    xform(cs->src, cw / w, chh / h, cx, cs->sy0, 0);
    XRenderComposite(dpy, mk ? PictOpOver : PictOpSrc, cs->src, mk, pic_back, 0, 0, 0, 0, d.x0, d.y0, w, h);
    xform_id(cs->src);
  } else {
    XRenderColor c = xrc(cs->col);
    if (mk) { c.red = c.red * alpha; c.green = c.green * alpha; c.blue = c.blue * alpha; c.alpha = 65535 * alpha; }
    XRenderFillRectangle(dpy, mk ? PictOpOver : PictOpSrc, pic_back, &c, d.x0, d.y0, w, h);
  }
  clip_none(pic_back);
  if (ia > .01f && cs->app && isz > 4) {
    Picture ip = icon_pic(cs->app); int s = (int)(isz + .5f);
    xform(ip, (double)IPS / s, (double)IPS / s, 0, 0, 1);
    XRenderComposite(dpy, PictOpOver, ip, ia * alpha >= .99f ? None : alpha_mask(ia * alpha), pic_back, 0, 0, 0, 0,
                     (int)(r.x + r.w / 2 - s / 2.f), (int)(r.y + r.h / 2 - s / 2.f), s, s);
  }
}

/* ---- one zoom (rect morph) */
typedef struct {
  CardSrc cs; RF from, to; float r0, r1, a0, a1, a_t0;
  int bd; float dock0, dock1;
  float ia0, ia1, ia_t0, ia_t1, is0, is1; int icon_fit;
  Picture bar_top; int bar_own; float bar0, bar1;
  int raise; IR prev; int nprev; unsigned key;
} Zoom;
static void zoom_fn(void *ctx, float p) {
  Zoom *z = ctx; float e = ease_out4(p);
  RF r = rf_lerp(z->from, z->to, e);
  IR cur = ir_pad(ir_of(r), 1);
  float da = lerpf(z->dock0, z->dock1, clampf(p / .45f, 0, 1));
  float ip = clampf((p - z->ia_t0) / fmaxf(.01f, z->ia_t1 - z->ia_t0), 0, 1);
  float alpha = p < z->a_t0 ? z->a0 : lerpf(z->a0, z->a1, clampf((p - z->a_t0) / fmaxf(.01f, 1 - z->a_t0), 0, 1));
  /* the ease-out tail barely moves: skip frames whose geometry and blend values are unchanged
     (each one would cost a full-screen rotate in the X server for nothing) */
  unsigned key = (unsigned)(cur.x0 * 7919 + cur.y0 * 104729 + cur.x1 * 31 + cur.y1 * 131) ^ ((unsigned)(alpha * 32) << 20) ^ ((unsigned)(lerpf(z->ia0, z->ia1, ip) * 32) << 14)
               ^ ((unsigned)(da * 32) << 8) ^ ((unsigned)(lerpf(z->bar0, z->bar1, e) * 32) << 26);
  if (z->nprev && key == z->key && p < 1) { fskip = 1; return; }
  z->key = key;
  IR dirty = z->nprev ? ir_union(z->prev, cur) : cur;
  if (z->bd == BD_HOME && z->dock0 != z->dock1 && p < .5f) dirty = ir_union(dirty, dock_box());
  double q0 = 0, q1 = 0, q2 = 0, q3 = 0; if (prof > 1) { XSync(dpy, False); q0 = now_ms(); }
  int grow = z->nprev && z->prev.x0 >= cur.x0 && z->prev.y0 >= cur.y0 && z->prev.x1 <= cur.x1 && z->prev.y1 <= cur.y1 && alpha >= .99f;
  if (grow && !(z->bd == BD_HOME && z->dock0 != z->dock1 && p < .5f)) { /* card covers the dirty rect: backdrop only in its corners */
    int c = (int)lerpf(z->r0, z->r1, e) + 3;
    draw_bd(z->bd, ir_mk(cur.x0, cur.y0, c, c), da); draw_bd(z->bd, ir_mk(cur.x1 - c, cur.y0, c, c), da);
    draw_bd(z->bd, ir_mk(cur.x0, cur.y1 - c, c, c), da); draw_bd(z->bd, ir_mk(cur.x1 - c, cur.y1 - c, c, c), da);
  } else draw_bd(z->bd, dirty, da);
  if (prof > 1) { XSync(dpy, False); q1 = now_ms(); }
  draw_card(&z->cs, r, lerpf(z->r0, z->r1, e), alpha, lerpf(z->ia0, z->ia1, ip), z->icon_fit ? fminf(r.w, r.h) : lerpf(z->is0, z->is1, e));
  if (prof > 1) { XSync(dpy, False); q2 = now_ms(); }
  present(dirty);
  if (prof > 1) { XSync(dpy, False); q3 = now_ms(); }
  if (z->bar_top) bar_blend(z->bar_top, lerpf(z->bar0, z->bar1, e));
  if (prof > 1) { XSync(dpy, False); fprintf(stderr, "  zoom p=%.2f dirty %dx%d: bd %.1f card %.1f present %.1f bar %.1f\n", p, dirty.x1 - dirty.x0, dirty.y1 - dirty.y0, q1 - q0, q2 - q1, q3 - q2, now_ms() - q3); }
  if (z->raise) XRaiseWindow(dpy, anim_win);
  z->prev = cur; z->nprev = 1;
}
static void zoom_init(Zoom *z) { memset(z, 0, sizeof *z); z->a0 = z->a1 = 1; z->a_t0 = 1; }
static void zoom_run(Zoom *z, const char *name, double dur) {
  /* the start rect is what is on screen now: include it in the first frame's dirty area */
  back_need(); z->prev = ir_pad(ir_of(z->from), 2); z->nprev = 1; z->key = 0; run_anim(name, dur, zoom_fn, z);
  if (z->bar_own) XRenderFreePicture(dpy, z->bar_top);
}

/* ---- event pumping while waiting for the window manager (input is dropped) */
static void handle_xevent(XEvent *e, int input);
static Window cond_w;
static int cond_viewable(void) { XWindowAttributes wa; return cond_w && XGetWindowAttributes(dpy, cond_w, &wa) && wa.map_state == IsViewable; }
static int cond_home(void) { return !mode_app; }
static void pump_until(int (*cond)(void), double ms) {
  double end = now_ms() + ms;
  for (;;) {
    XSync(dpy, False);
    while (XPending(dpy)) { XEvent e; XNextEvent(dpy, &e); handle_xevent(&e, 0); }
    if ((cond && cond()) || now_ms() >= end) return;
    usleep(8000);
  }
}

/* ---- launch splash: stays up until the app's window maps */
static int wait_on, wait_ai; static double wait_deadline, wait_hide_at; static Window wait_known[MAXCLI]; static int nwait_known;
static void wait_begin(int ai) {
  wait_on = 1; wait_ai = ai; wait_deadline = now_ms() + 9000; wait_hide_at = 0;
  nwait_known = 0; for (int i = 0; i < ncl; i++) wait_known[nwait_known++] = cl[i].w;
}
static void wait_end(void) { if (wait_on) { wait_on = 0; anim_hide(); render_bar(); } }

static RF APP_RECT(void) { return rf(0, AY, SW, APP_H); }
static int icon_rect_for(App *a, int ai, RF *out) { /* where the app's icon is on the home screen */
  for (int i = 0; i < dock_n; i++) {
    App *ap = dock_items[i] >= 0 ? &apps[dock_items[i]] : dock_xa[i];
    if (ap == a) { *out = rf(S_dock.x + 20 + dock_item_x(i), S_dock.y + 20 + (DOCK_H - DOCK_IC) / 2, DOCK_IC, DOCK_IC); return 1; }
  }
  int k = ai - page * COLS * ROWS;
  if (ai >= 0 && k >= 0 && k < COLS * ROWS) { int x, y; grid_icon_xy(k, &x, &y); *out = rf(x, y, ICON, ICON); return 1; }
  return 0;
}

/* open (or switch to) an app: zoom from 'from' to full screen over backdrop 'bd' */
static void open_app_anim(App *a, int ai, Window w, RF *from, float r0, int bd) {
  back_need();
  RF f = from ? *from : rf(SW / 2 - 38, SH / 2 - 38, 76, 76);
  Zoom z; zoom_init(&z); card_src(&z.cs, w, a);
  z.from = f; z.to = APP_RECT(); z.r0 = r0 >= 0 ? r0 : f.w * .23f; z.r1 = 0;
  z.bd = bd; z.dock0 = 1; z.dock1 = bd == BD_HOME ? 0 : 1;
  if (z.cs.kind == 0) { z.ia0 = from && r0 < 0 ? 1 : 0; z.ia1 = 0; z.ia_t0 = 0; z.ia_t1 = .4f; z.is0 = f.w; z.is1 = f.w * 3; }
  else { z.ia0 = z.ia1 = 1; z.is0 = fminf(f.w, f.h); z.is1 = 112; }
  if (!mode_app || sw_on || bd != BD_GRAB) { /* status bar: home style -> the app's bar */
    Snap *s = snap_find(w);
    if (w && w == grab_win && P_grab) z.bar_top = pic_grab;
    else if (s) z.bar_top = s->bpic;
    else { XRenderColor c = xrc(z.cs.kind ? z.cs.col : 0xEFF2F7); z.bar_top = XRenderCreateSolidFill(dpy, &c); z.bar_own = 1; }
    z.bar0 = 0; z.bar1 = 1;
  }
  if (bd == BD_HOME) dock_fresh();
  anim_show();
  if (!w && ai >= 0) { spawn_app(ai); z.raise = 1; } /* process start-up is slow: start it right away */
  if (a) icon_pic(a);
  zoom_run(&z, w ? "open-running" : "open-launch", 260);
  if (w) { /* map/raise the window only now: the X server is single threaded, the zoom gets it alone */
    activate(w); XSync(dpy, False); XRaiseWindow(dpy, anim_win);
    cond_w = w; pump_until(cond_viewable, 600); pump_until(0, 60);
    anim_hide(); render_bar();
  } else wait_begin(ai);
}
static void open_app_auto(App *a, int ai, Window w, RF *from) {
  int bd = BD_HOME;
  if (S_lib.mapped || S_cc.mapped || mode_app) {
    int over = S_lib.mapped || S_cc.mapped;
    grab_screen(over ? 0 : front_win()); if (grab_win) snap_from_grab(); bd = BD_GRAB;
  }
  back_need(); anim_show();
  if (S_lib.mapped) close_lib();
  if (S_cc.mapped) close_cc();
  if (dock_revealed) dock_unreveal(0);
  open_app_anim(a, ai, w, from, -1, bd);
}
static void launch_app_from(int ai, RF *from) {
  if (ai < 0 || ai >= napps) return;
  App *a = &apps[ai]; int ci = app_running(ai);
  if (ci < 0 && app_starting(ai)) return; /* still starting: no second copy */
  if (ci >= 0 && mode_app && cl[ci].w == front_win() && !S_lib.mapped && !S_cc.mapped) { activate(cl[ci].w); return; }
  if (noanim || S_lock.mapped || wait_on || strstr(a->exec, "kbd-toggle")) { if (ci >= 0) activate(cl[ci].w); else spawn_app(ai); return; }
  open_app_auto(a, ai, ci >= 0 ? cl[ci].w : 0, from);
}

/* close to home: the app card shrinks into its icon (dock or grid), dock + status bar fade in */
static void zoom_home(RF from, float rad, float dock_a) {
  Window w = grab_win; int ai = -1; App *a = app_of_win(w, &ai);
  dock_fresh(); back_need(); bar_snap_style(0);
  RF to; int has = a && icon_rect_for(a, ai, &to);
  if (!has) to = rf(SW / 2 - 60, SH / 2 - 40, 120, 75);
  Zoom z; zoom_init(&z); card_src(&z.cs, w, a);
  z.from = from; z.to = to; z.r0 = rad; z.r1 = has ? to.w * .23f : 12; z.bd = BD_HOME; z.dock0 = dock_a; z.dock1 = 1;
  if (has) { z.ia0 = 0; z.ia1 = 1; z.ia_t0 = .3f; z.ia_t1 = .8f; z.icon_fit = 1; }
  else { z.a1 = 0; z.a_t0 = .4f; }
  z.bar_top = pic_barhome; z.bar0 = dock_a; z.bar1 = 1;
  zoom_run(&z, "close-home", 280);
  go_home();
  pump_until(cond_home, 700);
  anim_hide(); render_bar();
  snap_from_grab();
}
static void zoom_back(RF from, float rad, float dock_a) { /* gesture cancelled: back to the app */
  Zoom z; zoom_init(&z); card_src(&z.cs, grab_win, 0);
  z.from = from; z.to = APP_RECT(); z.r0 = rad; z.r1 = 0; z.bd = BD_HOME; z.dock0 = dock_a; z.dock1 = 0;
  z.bar_top = pic_barhome; z.bar0 = dock_a; z.bar1 = 0;
  zoom_run(&z, "cancel", 180);
  anim_hide(); surf_refresh(&S_bar, 0, 0, SW, BAR_H);
}

/* ---- slides of whole override-redirect windows */
typedef struct { Window w; int x; float y0, y1; } Slide;
static void slide_fn(void *c, float p) { Slide *s = c; XMoveWindow(dpy, s->w, s->x, (int)lerpf(s->y0, s->y1, ease_out(p))); }
static void slide(Window w, int x, float y0, float y1, double dur, const char *nm) {
  if (noanim) { XMoveWindow(dpy, w, x, (int)y1); return; }
  Slide s = {w, x, y0, y1}; run_anim(nm, dur, slide_fn, &s);
}
static void open_cc(void) {
  if (S_cc.mapped) return;
  cc_prepare(); XMoveWindow(dpy, S_cc.win, 0, -SH); surf_show(&S_cc);
  slide(S_cc.win, 0, -SH, 0, 280, "cc-in");
}
static void close_cc_anim(float from_y) { slide(S_cc.win, 0, from_y, -SH, 220, "cc-out"); close_cc(); }
static void open_lib(void) {
  if (S_lib.mapped) return;
  lib_prepare(); XMoveWindow(dpy, S_lib.win, 0, SH); surf_show(&S_lib);
  slide(S_lib.win, 0, SH, 0, 280, "library-in");
  XSetInputFocus(dpy, S_lib.win, RevertToPointerRoot, CurrentTime);
}
static void close_lib_anim(float from_y) { slide(S_lib.win, 0, from_y, SH, 240, "library-out"); close_lib(); }

/* ---- dock reveal over an app (short swipe up from the home indicator) */
static double dock_hide_at;
static void dock_shape(int on) {
  if (!on) { XShapeCombineMask(dpy, S_dock.win, ShapeBounding, 0, 0, None, ShapeSet); return; }
  int W = S_dock.w, H = S_dock.h; Pixmap m = XCreatePixmap(dpy, S_dock.win, W, H, 1); GC g = XCreateGC(dpy, m, 0, 0);
  XSetForeground(dpy, g, 0); XFillRectangle(dpy, m, g, 0, 0, W, H); XSetForeground(dpy, g, 1);
  XRectangle rr[140]; int n = rr_rects(rr, 20, 20, dock_w, DOCK_H, 34); XFillRectangles(dpy, m, g, rr, n);
  XShapeCombineMask(dpy, S_dock.win, ShapeBounding, 0, 0, m, ShapeSet); XFreeGC(dpy, g); XFreePixmap(dpy, m);
}
static void dock_reveal(void) {
  dock_fresh(); dock_shape(1); dock_revealed = 1;
  XMoveWindow(dpy, S_dock.win, S_dock.x, SH); surf_show(&S_dock);
  slide(S_dock.win, S_dock.x, SH, S_dock.y, 240, "dock-in");
  dock_hide_at = now_ms() + 4000;
}
static void dock_unreveal(int animate) {
  if (!dock_revealed) return;
  dock_revealed = 0;
  if (animate && S_dock.mapped) slide(S_dock.win, S_dock.x, S_dock.y, SH, 200, "dock-out");
  if (mode_app) surf_hide(&S_dock);
  XMoveWindow(dpy, S_dock.win, S_dock.x, S_dock.y); dock_shape(0);
}

/* ---- home indicator gesture: the app follows the finger (home / switcher / dock / cancel) */
static int g_app; static RF g_rect; static float g_rad, g_dock; static IR g_prev; static CardSrc g_cs; static double g_still;
static void gapp_begin(void) {
  Window w = front_win(); if (!w) return;
  if (dock_revealed) dock_unreveal(0);
  grab_screen(w); back_need(); dock_fresh(); bar_snap_style(0);
  int ai; card_src(&g_cs, w, app_of_win(w, &ai));
  comp_home(ir_mk(0, AY, SW, APP_H), 0); /* P_back = home without dock (refreshed per dirty rect anyway) */
  anim_show();
  g_app = 1; g_rect = APP_RECT(); g_rad = 0; g_dock = 0; g_prev = ir_of(g_rect); g_still = now_ms();
}
static void gapp_move(int x, int y) {
  float up = clampf(press_y - y, 0, SH), dx = x - press_x;
  float k = clampf(up / 560.f, 0, 1), s = 1 - .58f * (1 - (1 - k) * (1 - k));
  float w = SW * s, h = APP_H * s, cx = SW / 2 + dx * .8f, cy = AY + APP_H / 2 - up * .62f;
  g_rect = rf(cx - w / 2, cy - h / 2, w, h); g_rad = 26 * clampf((1 - s) * 6, 0, 1);
  float nd = clampf(up / 260.f, 0, 1); int dock_changed = nd != g_dock; g_dock = nd;
  IR cur = ir_pad(ir_of(g_rect), 1), dirty = ir_union(g_prev, cur);
  if (dock_changed) dirty = ir_union(dirty, dock_box());
  draw_bd(BD_HOME, dirty, g_dock); draw_card(&g_cs, g_rect, g_rad, 1, 0, 0); present(dirty);
  bar_blend(pic_barhome, g_dock);
  g_prev = cur;
  float vx, vy; vel_get(&vx, &vy);
  if (fabsf(vx) + fabsf(vy) > .12f || up < 130) g_still = now_ms();
}
static void sw_open(RF *from, float rad);
static void gapp_end(int x, int y) {
  float up = press_y - y, vx, vy; vel_get(&vx, &vy); g_app = 0;
  if (up > 200 || (vy < -.45f && up > 50)) zoom_home(g_rect, g_rad, g_dock);
  else if (up >= 16 && up < 120 && vy > -.45f) { zoom_back(g_rect, g_rad, g_dock); dock_reveal(); }
  else zoom_back(g_rect, g_rad, g_dock);
}

/* ---- App Switcher: horizontal strip of cards (most recent first) */
typedef struct { Window w; App *a; int ai; float yoff, xoff; } SwCard;
static SwCard swc[16]; static int swn; static float sw_scroll; static IR sw_prev;
#define SW_GAP 40
#define SW_PITCH (CW + SW_GAP)
#define SW_TOP 300
static float sw_total(void) { return swn * SW_PITCH - SW_GAP; }
static float sw_maxscroll(void) { float m = sw_total() - (SW - 140); return m > 0 ? m : 0; }
static float sw_base_x(void) { return sw_total() <= SW - 140 ? (SW - sw_total()) / 2 : 70; }
static float sw_vis_scroll(void) { float s = sw_scroll, m = sw_maxscroll(); if (s < 0) return s * .35f; if (s > m) return m + (s - m) * .35f; return s; }
static RF sw_rect(int i) { return rf(sw_base_x() - sw_vis_scroll() + i * SW_PITCH + swc[i].xoff, SW_TOP + swc[i].yoff, CW, CH); }
static void dim_need(void) { /* switcher background: blurred wallpaper, darkened (cached on the server) */
  dim_used = now_ms(); if (P_dim) return;
  double t0 = now_ms();
  u32 *b = malloc((size_t)SW * SH * 4);
  for (int i = 0; i < SW * SH; i++) { u32 p = wallblur[i]; b[i] = RGBA(CR(p) * 55 / 100, CG(p) * 55 / 100, CB(p) * 55 / 100, 255); }
  mkpix16(&P_dim, &pic_dim, SW, SH);
  Imlib_Image im = imlib_create_image_using_data(SW, SH, b); imlib_context_set_image(im); imlib_context_set_drawable(P_dim);
  imlib_context_set_blend(0); imlib_context_set_dither(1); imlib_render_image_on_drawable(0, 0); imlib_free_image(); free(b);
  if (prof) fprintf(stderr, "switcher bg %.0fms\n", now_ms() - t0);
}
static void sw_build(void) {
  refresh_clients(); swn = 0;
  for (int m = 0; m < nmru && swn < 16; m++) for (int i = 0; i < ncl; i++) if (cl[i].w == mru[m]) {
    swc[swn].w = cl[i].w; swc[swn].a = app_of_win(cl[i].w, &swc[swn].ai); swc[swn].yoff = swc[swn].xoff = 0; swn++;
  }
}
static int sw_hit(int x, int y) { for (int i = 0; i < swn; i++) { RF r = sw_rect(i); if (x >= r.x && x < r.x + r.w && y >= r.y - 50 && y < r.y + r.h) return i; } return -1; }
static void sw_draw_card(int i, RF r, float rad) {
  IR d = ir_of(r); if (d.x1 < 0 || d.x0 > SW || d.y1 < AY) return;
  Snap *s = snap_find(swc[i].w);
  if (s && (int)r.w == CW && (int)r.h == CH) {
    Picture cp = snap_card(s); clip_rr(pic_back, d, (int)rad);
    XRenderComposite(dpy, PictOpSrc, cp, None, pic_back, 0, 0, 0, 0, d.x0, d.y0, CW, CH); clip_none(pic_back);
  } else { CardSrc cs; card_src(&cs, swc[i].w, swc[i].a); draw_card(&cs, r, rad, 1, cs.kind ? 1 : 0, 72); }
  App *a = swc[i].a;
  if (a) {
    Picture ip = icon_pic(a); xform(ip, IPS / 34.0, IPS / 34.0, 0, 0, 1);
    XRenderComposite(dpy, PictOpOver, ip, None, pic_back, 0, 0, 0, 0, d.x0 + 2, d.y0 - 46, 34, 34);
    char nm[80]; ellipsize(F_title, a->name, nm, CW - 60); xtext(xd_back, F_title, d.x0 + 46, d.y0 - 23, 0xFFFFFF, 1, nm);
  }
}
static IR sw_extent(void) {
  IR e = {0, 0, 0, 0};
  for (int i = 0; i < swn; i++) { RF r = sw_rect(i); e = ir_union(e, ir_mk((int)r.x - 2, (int)r.y - 52, (int)r.w + 4, (int)r.h + 56)); }
  if (!swn) e = ir_mk(0, SH / 2 - 40, SW, 80);
  return ir_screen(e);
}
static void sw_render(int skip, IR d) {
  d = ir_screen(d); if (ir_empty(d)) return;
  XCopyArea(dpy, P_dim, P_back, gcc, d.x0, d.y0, d.x1 - d.x0, d.y1 - d.y0, d.x0, d.y0);
  for (int i = 0; i < swn; i++) if (i != skip) sw_draw_card(i, sw_rect(i), 18);
  if (!swn) { int w = text_w(F_title, "No Recent Apps"); xtext(xd_back, F_title, SW / 2 - w / 2, SH / 2 + 6, 0xFFFFFF, .75f, "No Recent Apps"); }
}
static void sw_frame(void) { IR cur = sw_extent(), d = ir_union(sw_prev, cur); sw_render(-1, d); present(d); sw_prev = cur; }
typedef struct { RF from; float rad; int idx, first; IR prev; CardSrc cs; } SwIn;
static void sw_in_fn(void *c, float p) { /* the app card flies into its slot, the others slide in */
  SwIn *s = c; float e = ease_out4(p);
  for (int i = 0; i < swn; i++) { swc[i].xoff = i != s->idx ? (1 - e) * 260 : 0; swc[i].yoff = 0; }
  RF r = rf_lerp(s->from, sw_rect(s->idx), e);
  IR cur = ir_union(ir_pad(sw_extent(), 2), ir_pad(ir_of(r), 2));
  IR d = s->first ? ir_mk(0, AY, SW, APP_H) : ir_union(s->prev, cur);
  sw_render(s->idx, d);
  if (p >= 1) sw_draw_card(s->idx, r, 18); else draw_card(&s->cs, r, lerpf(s->rad, 18, e), 1, 0, 0);
  present(d); s->first = 0; s->prev = cur;
}
/* the switcher as a sheet: rendered once into P_bd = the overlay's background, then the
   window itself is moved (finger-following from the dock edge, or timed) */
static void sw_sheet_prepare(void) {
  sw_build(); dim_need(); back_need(); bd_need(); sw_scroll = 0;
  sw_render(-1, ir_mk(0, AY, SW, APP_H));
  XCopyArea(dpy, P_back, P_bd, gcc, 0, AY, SW, APP_H, 0, 0);
  XSetWindowBackgroundPixmap(dpy, anim_win, P_bd); XMoveWindow(dpy, anim_win, 0, SH); anim_show();
}
static void sw_sheet_finish(float y0) {
  slide(anim_win, 0, y0, AY, 260, "switcher-in");
  XSetWindowBackgroundPixmap(dpy, anim_win, None);
  sw_on = 1; render_bar(); sw_prev = ir_mk(0, AY, SW, APP_H);
}
static void sw_open(RF *from, float rad) {
  if (from && grab_win) snap_from_grab();
  Window fw = from ? grab_win : 0;
  sw_build(); dim_need(); back_need();
  sw_on = 1; sw_scroll = 0; render_bar();
  if (dock_revealed) dock_unreveal(0);
  SwIn s; memset(&s, 0, sizeof s); s.idx = -1; s.rad = rad; s.first = 1;
  for (int i = 0; i < swn; i++) if (from && swc[i].w == fw) s.idx = i;
  if (s.idx < 0) { sw_on = 0; sw_sheet_prepare(); sw_sheet_finish(SH); return; }
  anim_show();
  s.from = *from; card_src(&s.cs, fw, swc[s.idx].a);
  run_anim("switcher-in", 300, sw_in_fn, &s);
  sw_prev = ir_mk(0, AY, SW, APP_H);
}
static void sw_close_home(void) {
  sw_on = 0; go_home(); dock_fresh();
  pump_until(cond_home, 600); /* apps are iconified underneath first, so nothing has to repaint */
  slide(anim_win, 0, AY, SH, 240, "switcher-out");
  anim_hide(); render_bar();
}
static void sw_switch_to(int i) {
  RF r = sw_rect(i); Window w = swc[i].w; App *a = swc[i].a; int ai = swc[i].ai;
  bd_need(); sw_render(i, ir_mk(0, AY, SW, APP_H)); XCopyArea(dpy, P_back, P_bd, gcc, 0, AY, SW, APP_H, 0, AY);
  sw_on = 0;
  open_app_anim(a, ai, w, &r, 18, BD_PIX);
}
/* close an app: WM_DELETE_WINDOW, then SIGTERM + XKillClient after 2.5 s, SIGKILL after 4 s */
typedef struct { Window w; int pid, stage; double t; } Kill; static Kill kills[8]; static int nkills;
static void close_app(Window w) {
  static Atom A_PROT, A_DEL; if (!A_PROT) { A_PROT = XInternAtom(dpy, "WM_PROTOCOLS", False); A_DEL = XInternAtom(dpy, "WM_DELETE_WINDOW", False); }
  int pid = 0; unsigned long n; long *p = get_prop(w, A_NET_WM_PID, XA_CARDINAL, &n); if (p) { pid = (int)p[0]; XFree(p); }
  Atom *pr; int np, del = 0; if (XGetWMProtocols(dpy, w, &pr, &np)) { for (int k = 0; k < np; k++) if (pr[k] == A_DEL) del = 1; XFree(pr); }
  if (del) {
    XEvent e; memset(&e, 0, sizeof e); e.xclient.type = ClientMessage; e.xclient.window = w; e.xclient.message_type = A_PROT; e.xclient.format = 32;
    e.xclient.data.l[0] = A_DEL; e.xclient.data.l[1] = CurrentTime; XSendEvent(dpy, w, False, NoEventMask, &e);
  } else XKillClient(dpy, w);
  snap_drop(w);
  if (nkills < 8) { kills[nkills].w = w; kills[nkills].pid = pid; kills[nkills].stage = 0; kills[nkills].t = now_ms() + 2500; nkills++; }
  if (prof) fprintf(stderr, "close app window 0x%lx pid %d (%s)\n", w, pid, del ? "WM_DELETE_WINDOW" : "XKillClient");
}
static void check_kills(void) {
  for (int i = 0; i < nkills; i++) {
    int alive = 0; for (int j = 0; j < ncl; j++) if (cl[j].w == kills[i].w) alive = 1;
    if (!alive || now_ms() < kills[i].t) { if (!alive) { kills[i] = kills[--nkills]; i--; } continue; }
    int pid = kills[i].pid, ok = pid > 1 && pid != getpid();
    if (kills[i].stage == 0) { if (ok) kill(pid, SIGTERM); XKillClient(dpy, kills[i].w); kills[i].stage = 1; kills[i].t = now_ms() + 1500; if (prof) fprintf(stderr, "force-close pid %d\n", pid); }
    else { if (ok) kill(pid, SIGKILL); kills[i] = kills[--nkills]; i--; }
  }
}
typedef struct { int i; float y0; } Fling;
static void fling_fn(void *c, float p) { Fling *f = c; swc[f->i].yoff = lerpf(f->y0, -(SW_TOP + CH + 80), p * p * (3 - 2 * p)); sw_frame(); }
typedef struct { int from; float s0, s1, d; } Gap;
static void gap_fn(void *c, float p) {
  Gap *g = c; float e = ease_out(p);
  for (int j = 0; j < swn; j++) swc[j].xoff = (j >= g->from ? SW_PITCH * (1 - e) : 0) + g->d * (1 - e);
  sw_scroll = lerpf(g->s0, g->s1, e); sw_frame();
}
static void sw_close_card(int i) {
  Fling f = {i, swc[i].yoff}; run_anim("card-fling", 170, fling_fn, &f);
  close_app(swc[i].w);
  float base0 = sw_base_x();
  memmove(swc + i, swc + i + 1, (swn - i - 1) * sizeof(SwCard)); swn--;
  if (!swn) { sw_frame(); sw_close_home(); return; }
  Gap g = {i, sw_scroll, clampf(sw_scroll, 0, sw_maxscroll()), base0 - sw_base_x()};
  run_anim("cards-gap", 240, gap_fn, &g);
}
typedef struct { float s0, s1; int card; float y0; } Settle;
static void sw_settle_fn(void *c, float p) { Settle *s = c; float e = ease_out(p); if (s->card >= 0) swc[s->card].yoff = lerpf(s->y0, 0, e); else sw_scroll = lerpf(s->s0, s->s1, e); sw_frame(); }
static void cmd_switcher(void) {
  if (sw_on) { sw_close_home(); return; }
  if (S_lock.mapped || noanim) return;
  if (S_lib.mapped) close_lib();
  if (S_cc.mapped) close_cc();
  if (mode_app) { Window w = front_win(); grab_screen(w); back_need(); dock_fresh(); RF full = APP_RECT(); anim_show(); sw_open(&full, 0); }
  else sw_open(0, 0);
}
static void cmd_home(void) {
  if (S_menu.mapped) close_menu();
  if (S_lib.mapped) { close_lib_anim(S_lib.y); return; }
  if (S_cc.mapped) { close_cc_anim(0); return; }
  if (sw_on) { sw_close_home(); return; }
  if (wait_on) { wait_end(); go_home(); return; }
  if (mode_app && !noanim && !S_lock.mapped) {
    Window w = front_win(); if (dock_revealed) dock_unreveal(0);
    grab_screen(w); back_need(); dock_fresh(); anim_show(); zoom_home(APP_RECT(), 0, 0);
  } else go_home();
}

/* ---- home page drag: per-page ARGB icon layers over the static wallpaper */
#define PL_Y0 (GRID_Y0 - 10)
#define PL_H (ROWS * GRID_PY - 28)
static Pixmap pl_pm[3]; static Picture pl_pic[3]; static int pl_page[3] = {-1, -1, -1}; static double pl_used[3];
static float pg_off;
static inline void pm_over(u32 *d, float r, float g, float b, float a) { /* premultiplied "over" */
  if (a <= 0) return; if (a > 1) a = 1; u32 q = *d; float ia = 1 - a;
  *d = RGBA((int)(CR(q) * ia + r * a + .5f), (int)(CG(q) * ia + g * a + .5f), (int)(CB(q) * ia + b * a + .5f), (int)(CA(q) * ia + 255 * a + .5f));
}
static Picture page_layer(int p) {
  for (int k = 0; k < 3; k++) if (pl_page[k] == p && pl_pic[k]) { pl_used[k] = now_ms(); return pl_pic[k]; }
  double t0 = now_ms();
  int k = 0; for (int j = 1; j < 3; j++) if (pl_used[j] < pl_used[k]) k = j;
  if (!pl_pm[k]) { pl_pm[k] = XCreatePixmap(dpy, root, SW, PL_H, 32); pl_pic[k] = mkpic(pl_pm[k], F32); }
  u32 *b = calloc((size_t)SW * PL_H, 4); int per = COLS * ROWS;
  for (int i = 0; i < per && p * per + i < napps; i++) {
    int x, y; grid_icon_xy(i, &x, &y); y -= PL_Y0;
    u32 *ic = app_icon(&apps[p * per + i], ICON); /* same recipe as icon_draw: soft shadow + squircle */
    float sx = x + 2, sy = y + 3, sw = ICON - 4, sig = ICON * .07f; int m = (int)(sig * 3) + 2;
    for (int yy = clampi((int)sy - m, 0, PL_H); yy < clampi((int)(sy + sw) + m, 0, PL_H); yy++)
      for (int xx = clampi((int)sx - m, 0, SW); xx < clampi((int)(sx + sw) + m, 0, SW); xx++) {
        float d = sdf_rr(xx + .5f, yy + .5f, sx, sy, sw, sw, ICON * .26f); float a = d <= 0 ? .16f : .16f * expf(-(d * d) / (2 * sig * sig));
        if (a > .004f) pm_over(&b[yy * SW + xx], 0, 0, 0, a);
      }
    for (int j = 0; j < ICON; j++) for (int i2 = 0; i2 < ICON; i2++) { u32 q = ic[j * ICON + i2]; if (CA(q) && y + j >= 0 && y + j < PL_H) pm_over(&b[(y + j) * SW + x + i2], CR(q), CG(q), CB(q), CA(q) / 255.f); }
  }
  XImage *im = XCreateImage(dpy, vis, 32, ZPixmap, 0, (char *)b, SW, PL_H, 32, 0);
  GC g = XCreateGC(dpy, pl_pm[k], 0, 0); XPutImage(dpy, pl_pm[k], g, im, 0, 0, 0, 0, SW, PL_H); XFreeGC(dpy, g); XDestroyImage(im);
  /* labels: Xft coverage into an A8 mask, then shadow + white through it (same as text_shadow_c) */
  Pixmap a8 = XCreatePixmap(dpy, root, SW, PL_H, 8); GC g8 = XCreateGC(dpy, a8, 0, 0);
  XSetForeground(dpy, g8, 0); XFillRectangle(dpy, a8, g8, 0, 0, SW, PL_H); XFreeGC(dpy, g8);
  XftDraw *xd = XftDrawCreateAlpha(dpy, a8, 8); XftColor c; memset(&c, 0, sizeof c); c.color.alpha = 0xffff; c.pixel = 0xff;
  for (int i = 0; i < per && p * per + i < napps; i++) {
    int x, y; grid_icon_xy(i, &x, &y); char nm[80]; ellipsize(F_label, apps[p * per + i].name, nm, GRID_PX - 16);
    XftDrawStringUtf8(xd, &c, F_label, x + ICON / 2 - text_w(F_label, nm) / 2, y + ICON + 17 - PL_Y0, (const FcChar8 *)nm, strlen(nm));
  }
  XftDrawDestroy(xd);
  Picture ap = mkpic(a8, FA8);
  XRenderComposite(dpy, PictOpOver, solid_shadow, ap, pl_pic[k], 0, 0, 0, 0, 0, 1, SW, PL_H - 1);
  XRenderComposite(dpy, PictOpOver, solid_white, ap, pl_pic[k], 0, 0, 0, 0, 0, 0, SW, PL_H);
  XRenderFreePicture(dpy, ap); XFreePixmap(dpy, a8);
  pl_page[k] = p; pl_used[k] = now_ms();
  if (prof) { XSync(dpy, False); fprintf(stderr, "page layer %d built %.0fms\n", p, now_ms() - t0); }
  return pl_pic[k];
}
static void page_frame(float off) {
  back_need();
  XCopyArea(dpy, wall_pm, P_back, gcc, 0, PL_Y0, SW, PL_H, 0, PL_Y0);
  for (int p = page - 1; p <= page + 1; p++) {
    if (p < 0 || p >= npages) continue;
    float x = (p - page) * SW + off; if (x <= -SW || x >= SW) continue;
    XRenderComposite(dpy, PictOpOver, page_layer(p), None, pic_back, 0, 0, 0, 0, (int)x, PL_Y0, SW, PL_H);
  }
  XCopyArea(dpy, P_back, S_desk.win, gcc, 0, PL_Y0, SW, PL_H, 0, PL_Y0);
}
static float page_rubber(float dx) { if ((page == 0 && dx > 0) || (page == npages - 1 && dx < 0)) return dx * .35f; return dx; }
static void page_drag_begin(void) { page_layer(page); if (page > 0) page_layer(page - 1); if (page < npages - 1) page_layer(page + 1); pg_off = 0; }
typedef struct { float o0, o1; } PgS;
static void page_fn(void *c, float p) { PgS *s = c; pg_off = lerpf(s->o0, s->o1, ease_out(p)); page_frame(pg_off); }
static void page_settle(float vx) {
  int target = page;
  if ((pg_off < -SW * .22f || vx < -.35f) && page < npages - 1) target = page + 1;
  else if ((pg_off > SW * .22f || vx > .35f) && page > 0) target = page - 1;
  PgS s = {pg_off, (float)(page - target) * SW};
  run_anim("page-settle", clampf(fabsf(s.o1 - s.o0) / 3.5f + 120, 160, 340), page_fn, &s);
  if (target != page) { page = target; render_desk(-1); } else surf_refresh(&S_desk, 0, PL_Y0, SW, PL_H);
}

/* ---- housekeeping */
static void motion_invalidate(void) { for (int k = 0; k < 3; k++) { freepix(&pl_pm[k], &pl_pic[k]); pl_page[k] = -1; } }
static void motion_on_clients(void) { /* called from update_mode() */
  if (wait_on && !wait_hide_at) {
    int appeared = wait_ai >= 0 && app_running(wait_ai) >= 0;
    for (int i = 0; i < ncl && !appeared; i++) { int known = 0; for (int j = 0; j < nwait_known; j++) if (wait_known[j] == cl[i].w) known = 1; if (!known) appeared = 1; }
    if (appeared) { wait_hide_at = now_ms() + 220; XRaiseWindow(dpy, anim_win); }
  }
  for (int i = 0; i < NSNAP; i++) if (snaps[i].w) { int alive = 0; for (int j = 0; j < ncl; j++) if (cl[j].w == snaps[i].w) alive = 1; if (!alive) snap_free(&snaps[i]); }
  if (grab_win) { int alive = 0; for (int j = 0; j < ncl; j++) if (cl[j].w == grab_win) alive = 1; if (!alive) grab_win = 0; }
  if (sw_on && !anim_mapped) sw_on = 0;
  if (sw_on) { /* an app quit by itself while the switcher is up */
    int k = 0; for (int i = 0; i < swn; i++) { int alive = 0; for (int j = 0; j < ncl; j++) if (cl[j].w == swc[i].w) alive = 1; if (alive) swc[k++] = swc[i]; }
    if (k != swn) { swn = k; sw_scroll = clampf(sw_scroll, 0, sw_maxscroll()); sw_render(-1, ir_mk(0, AY, SW, APP_H)); present(ir_mk(0, AY, SW, APP_H)); sw_prev = sw_extent(); }
  }
}
static int g_hold_armed(void) { return g_app && now_ms() - g_still > 260; }
static void motion_tick(void) {
  double t = now_ms();
  if (wait_on) {
    if (wait_hide_at && t >= wait_hide_at) wait_end();
    else if (!wait_hide_at && (t > wait_deadline || (wait_ai >= 0 && !apps[wait_ai].pid && app_running(wait_ai) < 0))) wait_end();
  }
  if (dock_revealed && mode_app && !press_kind && t > dock_hide_at) dock_unreveal(1);
  if (nkills) check_kills();
  if (snap_at && t > snap_at) { snap_at = 0; if (snap_allowed()) snap_now(); }
  static double last_snap; /* keep the front app's thumbnail live-ish */
  if (t - last_snap > 10000) { last_snap = t; if (snap_allowed()) snap_now(); }
  static double last_ipic; /* server-side icons for zooms, one per second while idle */
  if (t - last_ipic > 1000 && !press_kind && !anim_mapped) { last_ipic = t; for (int i = 0; i < napps; i++) if (!apps[i].ipic) { icon_pic(&apps[i]); break; } }
  static double stale_since; /* re-render a stale (hidden) dock while idle, not at gesture start */
  if (!dock_stale) stale_since = 0; else if (!stale_since) stale_since = t;
  else if (t - stale_since > 700 && !press_kind && !anim_mapped && !gest) { render_dock(); stale_since = 0; }
  static double last_sig;
  if (t - last_sig > 1000) { last_sig = t; if (dock_sig != dock_signature()) { if (S_dock.mapped) render_dock(); else dock_stale = 1; } }
  if (P_back && !anim_mapped && !sw_on && !press_kind && t - back_used > 8000) { XftDrawDestroy(xd_back); xd_back = 0; freepix(&P_back, &pic_back); freepix(&P_bd, &pic_bd); }
  if (!P_dim && t > 8000 + back_used && !press_kind && !anim_mapped) dim_need(); /* prebuilt once, kept (2 MB) */
  for (int k = 0; k < 3; k++) if (pl_pm[k] && t - pl_used[k] > 20000 && !press_kind) { freepix(&pl_pm[k], &pl_pic[k]); pl_page[k] = -1; }
}

/* ------------------------------------------------------------------ input */
enum { G_NONE, G_PAGE, G_LIB, G_CC, G_CCUP, G_LIBDOWN, G_LOCK, G_APP, G_SWSCROLL, G_SWCARD, G_SWEDGE };
static const char *gest_name[] = {"", "drag-page", "drag-library", "drag-cc", "drag-cc-close", "drag-lib-close", "drag-lock", "drag-app", "drag-switcher", "drag-card", "edge-swipe"};
static int sw_press_card; static float sw_scroll0, g_win_y;
static int tap(int x, int y) { return abs(x - press_x) < 14 && abs(y - press_y) < 14; }
static void on_press(Window w, int x, int y) {
  press_x = x; press_y = y; press_t = now_ms(); moved = 0; longfired = 0; press_idx = -1; press_kind = 0; gest = G_NONE;
  vel_reset(); vel_add(x, y);
  if (prof > 1) fprintf(stderr, "press 0x%lx at %d,%d (bar 0x%lx)\n", w, x, y, S_bar.win);
  if (w == anim_win) { if (sw_on) { press_kind = 10; sw_press_card = sw_hit(x, y); sw_scroll0 = sw_scroll; } else press_kind = 9; return; }
  if (w == S_dim.win) { dim_at = now_ms(); return; }
  if (w == S_menu.win) { press_kind = 7; return; }
  if (w == S_lock.win) { press_kind = 6; return; }
  if (w == S_cc.win) { press_kind = 5; int h = cc_hit(x, y); press_idx = h; if (h == 20 || h == 21) { cc_drag = h; cc_slider_set(h, y); } return; }
  if (w == S_lib.win) { press_kind = 4; return; }
  if (w == S_desk.win) { press_kind = 1; press_idx = desk_hit(x, y); if (press_idx >= 0) desk_press_icon(press_idx, 1); return; }
  if (w == S_dock.win) { press_kind = 2; dock_hide_at = now_ms() + 4000; press_idx = dock_hit(x - S_dock.x, y - S_dock.y); if (press_idx >= 0) render_dock_pressed(press_idx); return; }
  if (w == S_bar.win || w == bar_in) { press_kind = 3; return; }
  if (w == S_hbar.win) { press_kind = 8; return; }
}
static void gest_begin(int dx, int dy) {
  int horiz = abs(dx) > abs(dy);
  switch (press_kind) {
  case 1:
    if (horiz) { gest = G_PAGE; page_drag_begin(); }
    else if (dy < 0) { gest = G_LIB; lib_prepare(); g_win_y = SH; XMoveWindow(dpy, S_lib.win, 0, SH); surf_show(&S_lib); }
    else if (press_y < 200 && press_x > SW - 400) { gest = G_CC; cc_prepare(); g_win_y = -SH; XMoveWindow(dpy, S_cc.win, 0, -SH); surf_show(&S_cc); }
    break;
  case 2: if (dy < 0 && !horiz && !mode_app) { gest = G_SWEDGE; sw_sheet_prepare(); g_win_y = SH; } break;
  case 3: if (dy > 0 && press_x > SW / 2 && !S_cc.mapped) { gest = G_CC; cc_prepare(); g_win_y = -SH; XMoveWindow(dpy, S_cc.win, 0, -SH); surf_show(&S_cc); } break;
  case 4: if (dy > 0 && !horiz && !kbd_on) { gest = G_LIBDOWN; g_win_y = 0; } break;
  case 5: if (cc_drag < 0 && dy < 0 && !horiz) { gest = G_CCUP; g_win_y = 0; } break;
  case 6: if (dy < 0) { gest = G_LOCK; g_win_y = 0; } break;
  case 8: if (dy < 0) { gest = G_APP; gapp_begin(); if (!g_app) gest = G_NONE; } break;
  case 10: if (horiz) gest = G_SWSCROLL; else if (dy < 0 && sw_press_card >= 0) gest = G_SWCARD; break;
  }
  if (gest) fs_start(&fs_drag, gest_name[gest]);
}
static double last_vol_hook;
static void on_motion(int x, int y) {
  vel_add(x, y);
  int dx = x - press_x, dy = y - press_y;
  if (!moved && (abs(dx) > 14 || abs(dy) > 14)) {
    moved = 1;
    if (press_kind == 1 && press_idx >= 0) desk_press_icon(press_idx, 0);
    if (press_kind == 2 && press_idx >= 0) render_dock_pressed(-1);
    if (!noanim) gest_begin(dx, dy);
  }
  if (gest) {
    double f0 = now_ms();
    switch (gest) {
    case G_PAGE: pg_off = page_rubber(dx); page_frame(pg_off); break;
    case G_LIB: g_win_y = clampi(SH + dy, 0, SH); XMoveWindow(dpy, S_lib.win, 0, (int)g_win_y); break;
    case G_CC: g_win_y = clampi(y - SH + 20, -SH, 0); XMoveWindow(dpy, S_cc.win, 0, (int)g_win_y); break;
    case G_CCUP: g_win_y = dy < 0 ? dy : 0; XMoveWindow(dpy, S_cc.win, 0, (int)g_win_y); break;
    case G_LIBDOWN: g_win_y = dy > 0 ? dy : 0; XMoveWindow(dpy, S_lib.win, 0, (int)g_win_y); break;
    case G_LOCK: g_win_y = dy < 0 ? dy : 0; XMoveWindow(dpy, S_lock.win, 0, (int)g_win_y); break;
    case G_APP: gapp_move(x, y); break;
    case G_SWSCROLL: sw_scroll = sw_scroll0 - dx; sw_frame(); break;
    case G_SWCARD: swc[sw_press_card].yoff = dy < 0 ? dy : dy * .25f; sw_frame(); break;
    case G_SWEDGE: g_win_y = clampi(SH + dy * 1.4f, AY, SH); XMoveWindow(dpy, anim_win, 0, (int)g_win_y); break;
    }
    XSync(dpy, False); fs_add(&fs_drag, now_ms() - f0); dump_frame();
    return;
  }
  if (press_kind == 5 && cc_drag >= 0) {
    cc_slider_set(cc_drag, y);
    if (cc_drag == 21 && now_ms() - last_vol_hook > 200) { char cmd[96]; snprintf(cmd, sizeof cmd, UI "/hooks/volume set %d", volume); spawn(cmd); last_vol_hook = now_ms(); }
  }
}
static void gest_end(int g, int x, int y) {
  float vx, vy; vel_get(&vx, &vy); int dy = y - press_y;
  switch (g) {
  case G_PAGE: page_settle(vx); break;
  case G_LIB: if (dy < -120 || vy < -.35f) { slide(S_lib.win, 0, g_win_y, 0, 220, "library-in"); XSetInputFocus(dpy, S_lib.win, RevertToPointerRoot, CurrentTime); } else close_lib_anim(g_win_y); break;
  case G_CC: if (y > 240 || vy > .35f) slide(S_cc.win, 0, g_win_y, 0, 220, "cc-in"); else close_cc_anim(g_win_y); break;
  case G_CCUP: if (dy < -60 || vy < -.35f) close_cc_anim(g_win_y); else slide(S_cc.win, 0, g_win_y, 0, 160, "cc-back"); break;
  case G_LIBDOWN: if (dy > 100 || vy > .35f) close_lib_anim(g_win_y); else slide(S_lib.win, 0, g_win_y, 0, 160, "library-back"); break;
  case G_LOCK: if (dy < -90 || vy < -.5f) { slide(S_lock.win, 0, g_win_y, -SH, 220, "unlock"); hide_lock(); } else slide(S_lock.win, 0, g_win_y, 0, 180, "lock-back"); break;
  case G_APP: if (g_app) gapp_end(x, y); break;
  case G_SWSCROLL: { Settle s = {sw_vis_scroll(), 0, -1, 0}; s.s1 = clampf(s.s0 - vx * 260, 0, sw_maxscroll()); sw_scroll = s.s0;
    run_anim("switcher-settle", clampf(fabsf(s.s1 - s.s0) / 2.5f + 150, 150, 380), sw_settle_fn, &s); break; }
  case G_SWCARD: { int c = sw_press_card; if (dy < -140 || vy < -.7f) sw_close_card(c); else { Settle s = {0, 0, c, swc[c].yoff}; run_anim("card-back", 180, sw_settle_fn, &s); } break; }
  case G_SWEDGE: if (dy < -60 || vy < -.3f) sw_sheet_finish(g_win_y); else { slide(anim_win, 0, g_win_y, SH, 180, "switcher-back"); anim_hide(); } break;
  }
}
static int lib_hit_k(int x, int y) {
  int maxrows = kbd_on ? 2 : 5;
  for (int k = 0; k < nres && k < LIB_COLS * maxrows; k++) { int ix = LIB_X0 + (k % LIB_COLS) * LIB_PX, iy = LIB_Y0 + (k / LIB_COLS) * LIB_PY; if (x >= ix && x < ix + LIB_PX && y >= iy - 6 && y < iy + LIB_PY - 20) return k; }
  return -1;
}
static void on_release(Window w, int x, int y) {
  int k = press_kind; press_kind = 0; (void)w;
  vel_add(x, y);
  if (prof > 1) fprintf(stderr, "release kind %d gest %d at %d,%d longfired %d\n", k, gest, x, y, longfired);
  if (gest) { int g = gest; gest = G_NONE; fs_end(&fs_drag); gest_end(g, x, y); return; }
  if (longfired) return;
  int dx = x - press_x, dy = y - press_y;
  switch (k) {
  case 10: /* App Switcher */
    if (!tap(x, y)) break;
    if (sw_press_card >= 0) sw_switch_to(sw_press_card); else sw_close_home();
    break;
  case 9: /* launch splash: swipe up cancels */
    if (dy < -40) { wait_end(); go_home(); }
    break;
  case 7: { /* menu */
    int mx = x - S_menu.x - 24, my = y - S_menu.y - 24 - 8;
    if (mx >= 0 && mx < MENU_W && my >= 0 && my < nmi * MENU_ROW) menu_action(mitems[my / MENU_ROW].act); else close_menu();
    break; }
  case 6: if (dy < -90 || (tap(x, y) && y > SH - 90)) { slide(S_lock.win, 0, 0, -SH, 240, "unlock"); hide_lock(); } break;
  case 5: {
    if (cc_drag >= 0) { if (cc_drag == 21) { char cmd[96]; snprintf(cmd, sizeof cmd, UI "/hooks/volume set %d", volume); spawn(cmd); } cc_drag = -1; break; }
    if (!tap(x, y)) { if (dy < -60) close_cc_anim(0); break; }
    int h = cc_hit(x, y);
    if (h == 0) { close_cc_anim(0); break; }
    if (h >= 1 && h <= 4) {
      const char *nm[] = {"", "airplane", "bluetooth", "wifi", "rotation"}; int *st[] = {0, &airplane, &bt_on, &wifi_up, &rotlock};
      *st[h] = !*st[h]; char cmd[128]; snprintf(cmd, sizeof cmd, UI "/hooks/%s %s", nm[h], *st[h] ? "on" : "off"); spawn(cmd); render_cc();
    } else if (h == 10) { close_cc(); show_lock(); }
    else if (h == 11) { close_cc_anim(0); spawn(UI "/kbd-toggle.sh"); }
    else if (h == 12) { int a = app_by_id("settings"); if (a >= 0) launch_app(a); else close_cc_anim(0); }
    break; }
  case 4: { /* library */
    int fw = 520, fx = SW / 2 - fw / 2;
    if (!tap(x, y)) { if (dy < -80 && !kbd_on) close_lib_anim(0); break; }
    if (kbd_on && y >= KB_Y) { for (int i = 0; i < nkeys; i++) if (x >= keys[i].x - 5 && x < keys[i].x + keys[i].w + 5 && y >= keys[i].y - 5 && y < keys[i].y + keys[i].h + 5) { lib_key(keys[i].special, keys[i].ch); return; } break; }
    if (y >= 52 && y < 98 && x >= fx && x < fx + fw) { kbd_on = 1; render_lib(); break; }
    int kk = lib_hit_k(x, y);
    if (kk >= 0) { RF r = rf(LIB_X0 + (kk % LIB_COLS) * LIB_PX + (LIB_PX - 64) / 2, LIB_Y0 + (kk / LIB_COLS) * LIB_PY, 64, 64); launch_app_from(lib_res[kk], &r); if (S_lib.mapped) close_lib(); }
    else if (kbd_on) { kbd_on = 0; render_lib(); } else close_lib_anim(0);
    break; }
  case 1: /* desk */
    if (press_idx >= 0) desk_press_icon(press_idx, 0);
    if (tap(x, y) && press_idx >= 0) { int kx, ky; grid_icon_xy(press_idx - page * COLS * ROWS, &kx, &ky); RF r = rf(kx, ky, ICON, ICON); launch_app_from(press_idx, &r); break; }
    if (abs(dx) > 90 && abs(dx) > abs(dy) && npages > 1) { page = clampi(page + (dx < 0 ? 1 : -1), 0, npages - 1); render_desk(-1); }
    else if (dy < -100 && abs(dy) > abs(dx)) open_lib();
    else if (dy > 100 && press_y < 200 && press_x > SW - 400) open_cc();
    break;
  case 2: /* dock */
    render_dock_pressed(-1);
    if (!tap(x, y)) { if (dy < -60) { if (noanim) open_lib(); } break; }
    if (press_idx == dock_n) { if (dock_revealed) dock_unreveal(0); open_lib(); }
    else if (press_idx >= 0) {
      RF r = rf(S_dock.x + 20 + dock_item_x(press_idx), S_dock.y + 20 + (DOCK_H - DOCK_IC) / 2, DOCK_IC, DOCK_IC);
      if (dock_items[press_idx] >= 0) launch_app_from(dock_items[press_idx], &r);
      else if (dock_win[press_idx]) { int ai; App *a = app_of_win(dock_win[press_idx], &ai);
        if (noanim || (mode_app && dock_win[press_idx] == front_win())) activate(dock_win[press_idx]); else open_app_auto(a, -1, dock_win[press_idx], &r); }
      if (dock_revealed) dock_unreveal(0);
    }
    break;
  case 3: /* status bar */
    if (x > SW - 330 || (dy > 40 && press_x > SW / 2)) { open_cc(); break; }
    if (mode_app) {
      int px = bar_controls_x;
      if (x >= px && x < px + 28) { if (active) close_win(active); else if (ncl) close_win(cl[0].w); }
      else if (x >= px + 28 && x < px + 56) cmd_home();
    }
    break;
  case 8: if (tap(x, y) || dy < -8) cmd_home(); break;
  }
}
static void check_long_press(void) {
  if (press_kind == 8 && !moved && !longfired && now_ms() - press_t > 500) { longfired = 1; press_kind = 0; cmd_switcher(); return; } /* hold the home indicator */
  if (press_kind == 0 || moved || longfired || press_idx < 0) return;
  if (now_ms() - press_t < 550) return;
  if (press_kind == 1) { longfired = 1; desk_press_icon(press_idx, 0); int k = press_idx - page * COLS * ROWS, x, y; grid_icon_xy(k, &x, &y); open_menu(press_idx, x + ICON / 2, y + ICON + 24); press_kind = 0; }
  else if (press_kind == 2 && press_idx < dock_n && dock_items[press_idx] >= 0) { longfired = 1; render_dock_pressed(-1); int ai = dock_items[press_idx]; open_menu(ai, dock_x0 + dock_item_x(press_idx) + DOCK_IC / 2, DOCK_Y - 10 - 200); press_kind = 0; }
}

/* ------------------------------------------------------------------ main */
static int xerr(Display *d, XErrorEvent *e) { (void)d; (void)e; return 0; }
static void reap(int s) { (void)s; pid_t p; while ((p = waitpid(-1, 0, WNOHANG)) > 0) for (int i = 0; i < napps; i++) if (apps[i].pid == p) apps[i].pid = 0; }
static void load_wallpaper(void) {
  wall_img = imlib_load_image(UI "/wallpaper.png");
  if (!wall_img) { wall_img = imlib_create_image(SW, SH); imlib_context_set_image(wall_img); imlib_context_set_color(30, 70, 170, 255); imlib_image_fill_rectangle(0, 0, SW, SH); }
  imlib_context_set_image(wall_img);
  if (imlib_image_get_width() != SW || imlib_image_get_height() != SH) { imlib_context_set_anti_alias(1); Imlib_Image s = imlib_create_cropped_scaled_image(0, 0, imlib_image_get_width(), imlib_image_get_height(), SW, SH); imlib_free_image(); wall_img = s; imlib_context_set_image(s); }
  wallpx = malloc((size_t)SW * SH * 4); memcpy(wallpx, imlib_image_get_data_for_reading_only(), (size_t)SW * SH * 4);
  double t = now_ms();
  wallblur = blur_screen(wall_img, 4, 5);
  fprintf(stderr, "wall blur %.0fms\n", now_ms() - t);
  /* root background (so gaps show the wallpaper). Created on a throw-away connection
     with RetainPermanent so it survives; the previous one is freed with XKillClient. */
  Atom xr = XInternAtom(dpy, "_XROOTPMAP_ID", False), es = XInternAtom(dpy, "ESETROOT_PMAP_ID", False);
  unsigned long n; long *oldp = get_prop(root, xr, XA_PIXMAP, &n);
  Display *d2 = XOpenDisplay(0);
  if (d2) {
    Window r2 = DefaultRootWindow(d2);
    Pixmap rp = XCreatePixmap(d2, r2, SW, SH, depth);
    XSetCloseDownMode(d2, RetainPermanent); XSync(d2, False); XCloseDisplay(d2);
    /* XIDs are server-global: draw into it from our main connection */
    imlib_context_set_image(wall_img); imlib_context_set_drawable(rp); imlib_context_set_dither(1);
    imlib_render_image_on_drawable(0, 0);
    XSetWindowBackgroundPixmap(dpy, root, rp); XClearWindow(dpy, root); wall_pm = rp;
    XChangeProperty(dpy, root, xr, XA_PIXMAP, 32, PropModeReplace, (unsigned char *)&rp, 1);
    XChangeProperty(dpy, root, es, XA_PIXMAP, 32, PropModeReplace, (unsigned char *)&rp, 1);
    if (oldp && n && oldp[0] && (Pixmap)oldp[0] != rp) XKillClient(dpy, (XID)oldp[0]);
  }
  if (oldp) XFree(oldp);
}
static void kill_stale_shells(void) { /* windows left by a previous tshell (e.g. retained resources) */
  Window r, p, *ch; unsigned int nc;
  if (!XQueryTree(dpy, root, &r, &p, &ch, &nc)) return;
  for (unsigned i = 0; i < nc; i++) { XClassHint h; if (XGetClassHint(dpy, ch[i], &h)) { if (h.res_name && !strcmp(h.res_name, "tshell")) XKillClient(dpy, ch[i]); XFree(h.res_name); XFree(h.res_class); } }
  if (ch) XFree(ch); XSync(dpy, False);
}
static void handle_xevent(XEvent *ev, int input) {
  XEvent e = *ev;
  switch (e.type) {
  case ButtonPress: if (input && e.xbutton.button == 1) on_press(e.xbutton.window, e.xbutton.x_root, e.xbutton.y_root); break;
  case MotionNotify: if (input) { XEvent n; while (XCheckTypedEvent(dpy, MotionNotify, &n)) e = n; if (press_kind) on_motion(e.xmotion.x_root, e.xmotion.y_root); } break;
  case ButtonRelease: if (input && e.xbutton.button == 1) on_release(e.xbutton.window, e.xbutton.x_root, e.xbutton.y_root); break;
  case PropertyNotify:
    if (e.xproperty.window == root && (e.xproperty.atom == A_NET_CLIENT_LIST || e.xproperty.atom == A_NET_ACTIVE)) update_mode();
    else if (e.xproperty.window != root && (e.xproperty.atom == A_NET_WM_STATE || e.xproperty.atom == A_NET_WM_NAME || e.xproperty.atom == XA_WM_NAME)) update_mode();
    break;
  case MapNotify: if (e.xmap.event == root && !e.xmap.override_redirect) { round_frame(e.xmap.window); if (anim_mapped) restack(); } break;
  case ConfigureNotify: if (e.xconfigure.event == root && !e.xconfigure.override_redirect) round_frame(e.xconfigure.window); break;
  case KeyPress:
    if (input && S_lib.mapped) {
      char b[8] = ""; KeySym ks; int n = XLookupString(&e.xkey, b, sizeof b - 1, &ks, 0);
      if (ks == XK_Escape) close_lib_anim(0); else if (ks == XK_BackSpace) lib_key(2, 0); else if (ks == XK_Return) lib_key(4, 0);
      else if (n == 1 && b[0] >= 32 && b[0] < 127) { int l = strlen(query); if (l < 40) { query[l] = b[0]; query[l + 1] = 0; render_lib(); } }
    }
    break;
  }
}
int main(int argc, char **argv) {
  if (argc > 2 && !strcmp(argv[1], "ctl")) return ctl(argc, argv);
  int start_locked = argc > 1 && !strcmp(argv[1], "--lock");
  prof = getenv("TSHELL_PROF") ? atoi(getenv("TSHELL_PROF")) : getenv("TSHELL_DEBUG") != 0;
  setenv("LANG", "C.UTF-8", 0);
  dpy = XOpenDisplay(0); if (!dpy) { fprintf(stderr, "no display\n"); return 1; }
  XSetErrorHandler(xerr);
  signal(SIGCHLD, reap); signal(SIGPIPE, SIG_IGN);
  scr = DefaultScreen(dpy); root = RootWindow(dpy, scr); vis = DefaultVisual(dpy, scr); cmap = DefaultColormap(dpy, scr); depth = DefaultDepth(dpy, scr);
  imlib_context_set_display(dpy); imlib_context_set_visual(vis); imlib_context_set_colormap(cmap);
  imlib_set_cache_size(0); imlib_set_color_usage(256);
  imlib_add_path_to_font_path("/usr/share/fonts/inter");
#define AT(n) XInternAtom(dpy, n, False)
  A_NET_CLIENT_LIST = AT("_NET_CLIENT_LIST"); A_NET_ACTIVE = AT("_NET_ACTIVE_WINDOW"); A_NET_WM_STATE = AT("_NET_WM_STATE");
  A_NET_WM_STATE_HIDDEN = AT("_NET_WM_STATE_HIDDEN"); A_NET_WM_TYPE = AT("_NET_WM_WINDOW_TYPE"); A_NET_WM_TYPE_NORMAL = AT("_NET_WM_WINDOW_TYPE_NORMAL");
  A_NET_WM_TYPE_DIALOG = AT("_NET_WM_WINDOW_TYPE_DIALOG"); A_NET_WM_TYPE_DOCK = AT("_NET_WM_WINDOW_TYPE_DOCK"); A_NET_WM_TYPE_DESKTOP = AT("_NET_WM_WINDOW_TYPE_DESKTOP");
  A_NET_WM_NAME = AT("_NET_WM_NAME"); A_UTF8 = AT("UTF8_STRING"); A_NET_WM_PID = AT("_NET_WM_PID"); A_NET_CLOSE = AT("_NET_CLOSE_WINDOW");
  A_WM_CHANGE_STATE = AT("WM_CHANGE_STATE"); A_STRUT = AT("_NET_WM_STRUT"); A_STRUT_P = AT("_NET_WM_STRUT_PARTIAL"); A_NET_WORKAREA = AT("_NET_WORKAREA");
  A_NET_WM_STATE_ABOVE = AT("_NET_WM_STATE_ABOVE"); A_NET_WM_STATE_SKIP_TB = AT("_NET_WM_STATE_SKIP_TASKBAR"); A_NET_WM_STATE_SKIP_PG = AT("_NET_WM_STATE_SKIP_PAGER");
  A_WM_STATE = AT("WM_STATE"); A_NET_WM_STATE_MODAL = AT("_NET_WM_STATE_MODAL");

  F_bar = font("Inter Variable:pixelsize=15:weight=semibold"); F_barR = font("Inter Variable:pixelsize=15:weight=medium");
  F_label = font("Inter Variable:pixelsize=13:weight=medium"); F_title = font("Inter Variable:pixelsize=17:weight=semibold");
  F_clock = font("Inter Variable:pixelsize=124:weight=semibold"); F_date = font("Inter Variable:pixelsize=26:weight=semibold");
  F_ccT = font("Inter Variable:pixelsize=16:weight=semibold"); F_ccS = font("Inter Variable:pixelsize=14:weight=medium");
  F_ccBig = font("Inter Variable:pixelsize=36:weight=bold"); F_key = font("Inter Variable:pixelsize=24:weight=regular");
  F_search = font("Inter Variable:pixelsize=18:weight=regular"); F_menu = font("Inter Variable:pixelsize=17:weight=regular");
  F_head = font("Inter Variable:pixelsize=34:weight=bold"); F_lockday = font("Inter Variable:pixelsize=96:weight=bold");
  F_small = font("Inter Variable:pixelsize=12:weight=medium");

  kill_stale_shells();
  load_wallpaper();
  load_apps();

  /* desktop (managed, type DESKTOP => always at the bottom) */
  surf_create(&S_desk, 0, 0, SW, SH, 0); set_type(S_desk.win, A_NET_WM_TYPE_DESKTOP);
  /* status bar (managed DOCK, reserves top + home-indicator struts) */
  surf_create(&S_bar, 0, 0, SW, BAR_H, 0); set_type(S_bar.win, A_NET_WM_TYPE_DOCK);
  { long st[12] = {0, 0, BAR_H, HOMEBAR_H, 0, 0, 0, 0, 0, SW - 1, 0, SW - 1};
    XChangeProperty(dpy, S_bar.win, A_STRUT_P, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)st, 12);
    XChangeProperty(dpy, S_bar.win, A_STRUT, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)st, 4);
    Atom sa[3] = {A_NET_WM_STATE_ABOVE, A_NET_WM_STATE_SKIP_TB, A_NET_WM_STATE_SKIP_PG};
    XChangeProperty(dpy, S_bar.win, A_NET_WM_STATE, XA_ATOM, 32, PropModeReplace, (unsigned char *)sa, 3);
    XSizeHints sh; sh.flags = PPosition | PSize | PMinSize | PMaxSize; sh.x = 0; sh.y = 0; sh.width = sh.min_width = sh.max_width = SW; sh.height = sh.min_height = sh.max_height = BAR_H; XSetWMNormalHints(dpy, S_bar.win, &sh); }
  surf_create(&S_dock, 0, DOCK_Y, 200, DOCK_H, 1);
  surf_create(&S_hbar, 0, SH - HOMEBAR_H, SW, HOMEBAR_H, 1);
  surf_create(&S_cc, 0, 0, SW, SH, 1);
  surf_create(&S_lib, 0, 0, SW, SH, 1);
  surf_create(&S_lock, 0, 0, SW, SH, 1);
  surf_create(&S_menu, 0, 0, 100, 100, 1);
  surf_create(&S_dim, 0, 0, SW, SH, 1);
  motion_init();
  load_pids();

  XSelectInput(dpy, root, PropertyChangeMask | SubstructureNotifyMask);
  poll_system(1);
  double t0 = now_ms();
  render_desk(-1); XMapWindow(dpy, S_desk.win); S_desk.mapped = 1;
  render_bar(); XMapWindow(dpy, S_bar.win); S_bar.mapped = 1;
  update_mode();
  if (start_locked) show_lock();
  XSync(dpy, False);
  fprintf(stderr, "startup render %.0fms\n", now_ms() - t0);

  unlink(FIFO); mkfifo(FIFO, 0666);
  int ff = open(FIFO, O_RDWR | O_NONBLOCK);
  int xfd = ConnectionNumber(dpy);
  int last_min = -1; double last_poll = 0, last_apps = 0;
  char fbuf[512]; int flen = 0;
  for (;;) {
    while (XPending(dpy)) { XEvent e; XNextEvent(dpy, &e); handle_xevent(&e, 1); }
    check_long_press();
    if (gest == G_APP && g_hold_armed()) { /* swipe up and hold: App Switcher */
      gest = G_NONE; fs_end(&fs_drag); press_kind = 0; g_app = 0; sw_open(&g_rect, g_rad);
    }
    motion_tick();
    /* timers */
    double t = now_ms();
    time_t tt = time(0); struct tm *tm = localtime(&tt);
    if (tm->tm_min != last_min) { last_min = tm->tm_min; render_bar(); if (S_lock.mapped) render_lock(); }
    if (dim_at && t > dim_at) { dim_at = 0; if (!S_lock.mapped && !S_cc.mapped) update_dim(); }
    if (sample_at && t > sample_at) {
      sample_at = mode_app ? t + 4000 : 0;
      if (mode_app && !anim_mapped && !dock_revealed && !S_cc.mapped && !S_lib.mapped && !S_lock.mapped && !S_dim.mapped) {
        u32 b = sample_px(3, BAR_H + 1), h = sample_px(3, SH - HOMEBAR_H - 2);
        if (b != bar_col) { bar_col = b; render_bar(); }
        if (h != hb_col) { hb_col = h; render_hbar(); }
      }
    }
    if (t - last_poll > 20000) { last_poll = t; int ob = bat_pct, oc = bat_chg, ow = wifi_up; poll_system(0); if (ob != bat_pct || oc != bat_chg || ow != wifi_up) render_bar(); }
    if (t - last_apps > 4000) {
      last_apps = t; struct stat st, si; static time_t icons_mtime;
      int ch = !stat(UI "/apps.json", &st) && st.st_mtime != apps_mtime;
      if (!stat(UI "/icons", &si)) { if (icons_mtime && si.st_mtime != icons_mtime) ch = 1; icons_mtime = si.st_mtime; }
      if (ch) reload_all();
    }
    XFlush(dpy);
    fd_set fs; FD_ZERO(&fs); FD_SET(xfd, &fs); if (ff >= 0) FD_SET(ff, &fs);
    struct timeval tv = {0, (gest == G_APP || wait_on) ? 30000 : press_kind ? 100000 : 999000};
    if (select((xfd > ff ? xfd : ff) + 1, &fs, 0, 0, &tv) > 0 && ff >= 0 && FD_ISSET(ff, &fs)) {
      int n = read(ff, fbuf + flen, sizeof fbuf - 1 - flen);
      if (n > 0) { flen += n; fbuf[flen] = 0; char *nl; while ((nl = strchr(fbuf, '\n'))) { *nl = 0; handle_cmd(fbuf); memmove(fbuf, nl + 1, flen - (nl + 1 - fbuf) + 1); flen -= nl + 1 - fbuf; } if (flen > 400) flen = 0; }
    }
  }
}

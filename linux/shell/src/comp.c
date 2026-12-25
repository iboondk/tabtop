/* comp.c — XRender compositor: top-level window tracking, damage, occlusion-culled painting,
 * 9-slice shadows, rounded corners, window animations. Paints into a 16 bpp back buffer and copies
 * the damaged region to the Composite overlay window in one request. */

enum { T_NORMAL, T_DIALOG, T_UTILITY, T_SPLASH, T_DOCK, T_DESKTOP, T_NOTIF, T_TOOLBAR };
enum { AN_NONE, AN_OPEN, AN_MIN, AN_RESTORE, AN_ZOOM, AN_CLOSE };

struct Client {
  Window win, frame;
  int x, y, w, h;          /* client area, root coords */
  int tb, m;               /* title bar height, invisible margin */
  int type, decor;
  int minimized, maximized, fullscreen, above, modal, skip, hidden_by_app;
  Rect saved;              /* client rect before zoom/fullscreen */
  int app, pid;
  char title[200], cls[64], inst[64];
  Window transient;
  int minw, minh, maxw, maxh;
  int can_focus, take_focus, can_delete;
  int ignore_unmap;
  int tl_hover, tl_press;
  CW *cw;
  int opened;              /* open animation done/started */
  int osk_dy;              /* moved up for the on-screen keyboard */
  int urgent;
  long strut[4];
  double t_managed;
};

struct CW {
  Window id;
  int x, y, w, h, bw;
  int mapped, input_only, override, argb, popup, ours;
  Pixmap pm; Picture pic;
  Pixmap old_pm; Picture old_pic; int old_w, old_h;   /* retained contents (unmapped / resized) */
  Damage dmg; int has_content;
  unsigned long cfg_serial;
  Client *c;
  XserverRegion body, clip;
  int body_valid;
  Rect last_ext;           /* last painted content + shadow extent (so close/focus/unmap always erases shadow) */
  /* animation */
  int anim; double a_t0, a_dur; Rect a_from, a_to; float a_al0, a_al1; int a_unmap_after; Rect a_last;
};

static CW *stack[MAXW]; static int nstack;
static Client *focused;
static Window cow; static Picture root_pic, back_pic; static Pixmap back_pm;
static XserverRegion dmg_all; static int dirty;
static int damage_ev, damage_err, xfixes_ev, xfixes_err, shape_ev, shape_err;
static Pic wall, wall_blur, wall_mc; static u32 *wall_px, *wall_blur_px;
static double last_paint_ms; static int nframes; static double paint_ms_total;

/* --- shadows: 9-slice premultiplied black. styles: 0 active window, 1 inactive window, 2 popup/menu */
typedef struct { int E; Picture corner[4], edge[4]; int sigma, dy; } Shadow;
static Shadow shadows[3];
static Picture corner_mask[4]; /* A8 rounded-corner coverage, WIN_R x WIN_R: TL TR BL BR */

static void shadow_build(Shadow *s, float sigma, float alpha, int dy, int rs) {
  int E = (int)(3 * sigma) + rs, N = 2 * E + 1;
  s->E = E; s->sigma = (int)(3 * sigma); s->dy = dy;
  Canvas t = cv_new(N, N);
  float rx = 3 * sigma, rw = 2 * rs + 1;
  for (int y = 0; y < N; y++) for (int x = 0; x < N; x++) {
    float d = sdf_rr(x + .5f, y + .5f, rx, rx, rw, rw, rs);
    float a = d <= 0 ? alpha : alpha * expf(-(d * d) / (2 * sigma * sigma));
    int A = (int)(a * 255 + .5f); t.px[y * N + x] = (u32)A << 24;
  }
  /* corners: E x E; edges: 1 px strips (repeat) */
  int cx[4] = {0, E + 1, 0, E + 1}, cy[4] = {0, 0, E + 1, E + 1};
  for (int i = 0; i < 4; i++) {
    Canvas c = cv_new(E, E);
    for (int y = 0; y < E; y++) for (int x = 0; x < E; x++) c.px[y * E + x] = t.px[(cy[i] + y) * N + cx[i] + x];
    Pic p = {0}; pic_from_canvas(&p, &c, 1); s->corner[i] = p.pic; XFreePixmap(dpy, p.pm); cv_free(&c);
  }
  /* edges: 0 top, 1 bottom (L x E), 2 left, 3 right (E x L): long strips, so no RepeatNormal (pixman's general path) */
  for (int i = 0; i < 4; i++) {
    int L = (i < 2 ? SW : SH) + 2 * E, w = i < 2 ? L : E, h = i < 2 ? E : L;
    Canvas c = cv_new(w, h);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
      int sx = i < 2 ? E : (i == 2 ? x : E + 1 + x), sy = i < 2 ? (i == 0 ? y : E + 1 + y) : E;
      c.px[y * w + x] = t.px[sy * N + sx];
    }
    Pic p = {0}; pic_from_canvas(&p, &c, 1);
    s->edge[i] = p.pic; XFreePixmap(dpy, p.pm); cv_free(&c);
  }
  cv_free(&t);
}
static void corner_masks_build(void) {
  int R = WIN_R;
  for (int i = 0; i < 4; i++) {
    Pixmap pm = XCreatePixmap(dpy, root, R, R, 8);
    corner_mask[i] = XRenderCreatePicture(dpy, pm, fmt_a8, 0, 0);
    unsigned char *buf = calloc(4 * R * R, 1); /* 32-bit padded rows: R bytes padded to 4 */
    int stride = (R + 3) & ~3;
    for (int y = 0; y < R; y++) for (int x = 0; x < R; x++) {
      float px = i & 1 ? x + .5f : R - (x + .5f), py = i & 2 ? y + .5f : R - (y + .5f); /* distance from inner corner centre */
      float qx = px, qy = py; const float n = 2.6f;
      float d = powf(powf(qx, n) + powf(qy, n), 1.f / n) - R;
      buf[y * stride + x] = (unsigned char)(clampf(.5f - d, 0, 1) * 255);
    }
    XImage *im = XCreateImage(dpy, vis, 8, ZPixmap, 0, (char *)buf, R, R, 32, stride);
    GC g = XCreateGC(dpy, pm, 0, 0); XPutImage(dpy, pm, g, im, 0, 0, 0, 0, R, R); XFreeGC(dpy, g);
    im->data = 0; XFree(im); free(buf); XFreePixmap(dpy, pm);
  }
}

/* --- window list */
static CW *cw_find(Window id) { for (int i = 0; i < nstack; i++) if (stack[i]->id == id) return stack[i]; return 0; }
static int cw_index(CW *w) { for (int i = 0; i < nstack; i++) if (stack[i] == w) return i; return -1; }
static void cw_free_pic(CW *w) {
  if (w->pic) XRenderFreePicture(dpy, w->pic); if (w->pm) XFreePixmap(dpy, w->pm); w->pic = 0; w->pm = 0;
}
static void cw_free_old(CW *w) {
  if (w->old_pic) XRenderFreePicture(dpy, w->old_pic); if (w->old_pm) XFreePixmap(dpy, w->old_pm); w->old_pic = 0; w->old_pm = 0;
}
static void cw_retain(CW *w) { /* keep the current contents as "old" (for animations after unmap/resize) */
  if (!w->pic) return;
  cw_free_old(w); w->old_pm = w->pm; w->old_pic = w->pic; w->old_w = w->w; w->old_h = w->h; w->pm = 0; w->pic = 0;
}
static void cw_body_invalidate(CW *w) { if (w->body) { XFixesDestroyRegion(dpy, w->body); w->body = 0; } w->body_valid = 0; }

/* visible content rect of a top-level (root coords) and its offset inside the window pixmap */
static Rect cw_vis(CW *w) {
  if (w->c && w->c->frame == w->id) { int m = w->c->m; Rect r = {w->x + m, w->y + m, w->w - 2 * m, w->h - 2 * m}; return r; }
  Rect r = {w->x, w->y, w->w + 2 * w->bw, w->h + 2 * w->bw}; return r;
}
static int cw_srcoff(CW *w) { return (w->c && w->c->frame == w->id) ? w->c->m : 0; }
static int cw_rounded(CW *w) { return w->c && w->c->frame == w->id && w->c->decor && !w->c->fullscreen; }
static int shadow_style(CW *w);
static Rect cw_extent(CW *w) { /* everything a window paints: content + shadow */
  Rect v = cw_vis(w); int st = shadow_style(w);
  if (st < 0) return v;
  Shadow *s = &shadows[st]; int e = s->sigma + 2;
  Rect r = {v.x - e, v.y - e, v.w + 2 * e, v.h + 2 * e + s->dy}; return r;
}

static void cw_add(Window id, int top) {
  if (nstack >= MAXW || cw_find(id) || id == cow) return;
  XWindowAttributes wa; if (!XGetWindowAttributes(dpy, id, &wa)) return;
  CW *w = calloc(1, sizeof *w);
  w->id = id; w->x = wa.x; w->y = wa.y; w->w = wa.width; w->h = wa.height; w->bw = wa.border_width;
  w->mapped = wa.map_state == IsViewable; w->input_only = wa.class == InputOnly; w->override = wa.override_redirect;
  if (!w->input_only) {
    XRenderPictFormat *f = XRenderFindVisualFormat(dpy, wa.visual);
    w->argb = f && f->type == PictTypeDirect && f->direct.alphaMask;
    w->dmg = XDamageCreate(dpy, id, XDamageReportNonEmpty);
    if (w->mapped) w->has_content = 1;
  }
  if (top) stack[nstack++] = w;
  else { memmove(stack + 1, stack, nstack * sizeof(CW *)); stack[0] = w; nstack++; }
}
static void damage_cw(CW *w);
static void cw_remove(CW *w) {
  int i = cw_index(w); if (i < 0) return;
  if (w->mapped || w->last_ext.w > 0) damage_cw(w);
  memmove(stack + i, stack + i + 1, (nstack - i - 1) * sizeof(CW *)); nstack--;
  if (w->dmg) XDamageDestroy(dpy, w->dmg);
  cw_free_pic(w); cw_free_old(w); cw_body_invalidate(w);
  if (w->c && w->c->cw == w) w->c->cw = 0;
  free(w);
}
static void cw_restack(CW *w, Window above) { /* place w just above sibling `above` (None = bottom) */
  int i = cw_index(w); if (i < 0) return;
  memmove(stack + i, stack + i + 1, (nstack - i - 1) * sizeof(CW *)); nstack--;
  int j = 0;
  if (above) { for (j = 0; j < nstack; j++) if (stack[j]->id == above) { j++; break; } if (j > nstack) j = nstack; }
  memmove(stack + j + 1, stack + j, (nstack - j) * sizeof(CW *)); stack[j] = w; nstack++;
  if (w->mapped) { Rect e = cw_extent(w); damage_rect(e.x, e.y, e.w, e.h); }
}

static Picture cw_picture(CW *w) {
  if (w->pic) return w->pic;
  if (!w->mapped || w->input_only) return w->old_pic;
  XWindowAttributes wa; if (!XGetWindowAttributes(dpy, w->id, &wa)) return w->old_pic;
  w->pm = XCompositeNameWindowPixmap(dpy, w->id);
  XRenderPictFormat *f = XRenderFindVisualFormat(dpy, wa.visual);
  XRenderPictureAttributes pa; pa.subwindow_mode = IncludeInferiors;
  w->pic = XRenderCreatePicture(dpy, w->pm, f ? f : fmt_rgb, CPSubwindowMode, &pa);
  return w->pic;
}

/* --- damage */
static void damage_region(XserverRegion r) { XFixesUnionRegion(dpy, dmg_all, dmg_all, r); dirty = 1; }
static void damage_rect(int x, int y, int w, int h) {
  if (w <= 0 || h <= 0) return;
  XRectangle r = {(short)x, (short)y, (unsigned short)w, (unsigned short)h};
  XserverRegion t = XFixesCreateRegion(dpy, &r, 1); damage_region(t); XFixesDestroyRegion(dpy, t);
}
static void damage_all(void) { damage_rect(0, 0, SW, SH); }
static void damage_cw(CW *w) {
  Rect e = cw_extent(w); damage_rect(e.x, e.y, e.w, e.h);
  if (w->last_ext.w > 0 && w->last_ext.h > 0) damage_rect(w->last_ext.x, w->last_ext.y, w->last_ext.w, w->last_ext.h);
}

static void on_damage(XDamageNotifyEvent *e) {
  CW *w = cw_find(e->drawable); if (!w) return;
  XserverRegion parts = XFixesCreateRegion(dpy, 0, 0);
  XDamageSubtract(dpy, w->dmg, None, parts);
  if (!w->mapped) { XFixesDestroyRegion(dpy, parts); return; }
  int first = !w->has_content; w->has_content = 1;
  if (prof) LOG("damage %lx area %d,%d %dx%d serial %lu cfg %lu (win %dx%d)\n", w->id, e->area.x, e->area.y, e->area.width, e->area.height, e->serial, w->cfg_serial, w->w, w->h);
  if (!first && e->serial == w->cfg_serial && e->area.width == w->w + 2 * w->bw && e->area.height == w->h + 2 * w->bw) { XFixesDestroyRegion(dpy, parts); return; }
  if (w->anim) { XFixesDestroyRegion(dpy, parts); return; } /* animated windows are repainted whole every frame */
  if (first) { cw_free_old(w); damage_cw(w); XFixesDestroyRegion(dpy, parts); return; }
  XFixesTranslateRegion(dpy, parts, w->x + w->bw, w->y + w->bw);
  damage_region(parts); XFixesDestroyRegion(dpy, parts);
}

/* --- painting */
static int shadow_style(CW *w) {
  if (w->c && w->c->frame == w->id) {
    if (w->c->fullscreen || (!w->c->decor && w->c->type == T_SPLASH)) return -1;
    return w->c == focused ? 0 : 1;
  }
  return w->popup ? 2 : -1;
}
static void paint_shadow(CW *w, Rect v, Picture dst) {
  int st = shadow_style(w); if (st < 0) return;
  Shadow *s = &shadows[st];
  int E = s->E, sg = s->sigma;
  int x0 = v.x - sg, y0 = v.y - sg + s->dy, x1 = v.x + v.w + sg, y1 = v.y + v.h + sg + s->dy;
  int mw = (x1 - x0) - 2 * E, mh = (y1 - y0) - 2 * E;
  if (mw < 0 || mh < 0) { /* tiny window: corners only, clipped */
    mw = maxi(mw, 0); mh = maxi(mh, 0);
  }
  XRenderComposite(dpy, PictOpOver, s->corner[0], None, dst, 0, 0, 0, 0, x0, y0, E, E);
  XRenderComposite(dpy, PictOpOver, s->corner[1], None, dst, 0, 0, 0, 0, x1 - E, y0, E, E);
  XRenderComposite(dpy, PictOpOver, s->corner[2], None, dst, 0, 0, 0, 0, x0, y1 - E, E, E);
  XRenderComposite(dpy, PictOpOver, s->corner[3], None, dst, 0, 0, 0, 0, x1 - E, y1 - E, E, E);
  if (mw > 0) {
    XRenderComposite(dpy, PictOpOver, s->edge[0], None, dst, 0, 0, 0, 0, x0 + E, y0, mw, E);
    XRenderComposite(dpy, PictOpOver, s->edge[1], None, dst, 0, 0, 0, 0, x0 + E, y1 - E, mw, E);
  }
  if (mh > 0) {
    XRenderComposite(dpy, PictOpOver, s->edge[2], None, dst, 0, 0, 0, 0, x0, y0 + E, E, mh);
    XRenderComposite(dpy, PictOpOver, s->edge[3], None, dst, 0, 0, 0, 0, x1 - E, y0 + E, E, mh);
  }
}
static XserverRegion cw_body(CW *w) {
  if (w->body_valid) return w->body;
  Rect v = cw_vis(w);
  if (cw_rounded(w) && v.w > 2 * WIN_R && v.h > 2 * WIN_R) {
    int R = WIN_R;
    XRectangle r[3] = {{(short)(v.x + R), (short)v.y, (unsigned short)(v.w - 2 * R), (unsigned short)v.h},
                       {(short)v.x, (short)(v.y + R), (unsigned short)R, (unsigned short)(v.h - 2 * R)},
                       {(short)(v.x + v.w - R), (short)(v.y + R), (unsigned short)R, (unsigned short)(v.h - 2 * R)}};
    w->body = XFixesCreateRegion(dpy, r, 3);
  } else {
    XRectangle r = {(short)v.x, (short)v.y, (unsigned short)v.w, (unsigned short)v.h};
    w->body = XFixesCreateRegion(dpy, &r, 1);
  }
  w->body_valid = 1; return w->body;
}
static int cw_paintable(CW *w) {
  if (w->input_only || w->ours) return 0;
  if (w->anim) return 1;
  if (!w->mapped || !w->has_content) return 0;
  if (w->c && w->c->frame == w->id && w->c->minimized) return 0;
  Rect v = cw_vis(w); if (v.w <= 0 || v.h <= 0) return 0;
  return 1;
}
static void set_xform(Picture p, double sx, double sy, int ox, int oy) {
  XTransform t = {{{XDoubleToFixed(1 / sx), 0, XDoubleToFixed(ox)}, {0, XDoubleToFixed(1 / sy), XDoubleToFixed(oy)}, {0, 0, XDoubleToFixed(1)}}};
  XRenderSetPictureTransform(dpy, p, &t);
}
static void reset_xform(Picture p) {
  XTransform t = {{{XDoubleToFixed(1), 0, 0}, {0, XDoubleToFixed(1), 0}, {0, 0, XDoubleToFixed(1)}}};
  XRenderSetPictureTransform(dpy, p, &t);
}
/* draw a window's content scaled into rect r with opacity a (animations, Mission Control) */
static void paint_scaled(CW *w, Picture src, int src_w, int src_h, int off, Rect r, float a, int good) {
  if (r.w <= 0 || r.h <= 0 || !src) return;
  double sx = (double)r.w / src_w, sy = (double)r.h / src_h;
  int same = fabs(sx - 1) < 1e-3 && fabs(sy - 1) < 1e-3;
  if (!same) { set_xform(src, sx, sy, off, off); XRenderSetPictureFilter(dpy, src, good ? "bilinear" : "fast", 0, 0); }
  XRenderComposite(dpy, a >= .99f && !w->argb ? PictOpSrc : PictOpOver, src, a >= .99f ? None : alpha_mask(a), back_pic,
                   same ? off : 0, same ? off : 0, 0, 0, r.x, r.y, r.w, r.h);
  if (!same) { reset_xform(src); XRenderSetPictureFilter(dpy, src, "fast", 0, 0); }
}

static void shell_paint_under(XserverRegion clip);  /* desktop-level shell drawing (none yet) */
static void shell_paint_over(XserverRegion clip);   /* menu bar, dock, overlays */
static int mc_paint(XserverRegion region);          /* Mission Control takes over the scene */
static void anim_step_cw(CW *w, double t);

static XserverRegion screen_region;
static void paint(void) {
  if (!dirty) return;
  double t0 = now_ms();
  dirty = 0;
  XserverRegion region = dmg_all; dmg_all = XFixesCreateRegion(dpy, 0, 0);
  XFixesIntersectRegion(dpy, region, region, screen_region);
  long area = 0; int nrect = 0;
  if (prof) { XRectangle *rs = XFixesFetchRegion(dpy, region, &nrect); for (int i = 0; i < nrect; i++) area += rs[i].width * rs[i].height; if (rs) XFree(rs); XSync(dpy, False); t0 = now_ms(); }
  if (!mc_paint(region)) {
    XserverRegion cur = XFixesCreateRegion(dpy, 0, 0), tmp = XFixesCreateRegion(dpy, 0, 0);
    XFixesCopyRegion(dpy, cur, region);
    /* top-down: opaque bodies with occlusion culling */
    for (int i = nstack - 1; i >= 0; i--) {
      CW *w = stack[i]; if (!cw_paintable(w)) continue;
      w->clip = XFixesCreateRegion(dpy, 0, 0); XFixesCopyRegion(dpy, w->clip, cur);
      if (w->anim || w->argb) continue;
      Picture p = cw_picture(w); if (!p) continue;
      Rect v = cw_vis(w); int off = cw_srcoff(w);
      XserverRegion body = cw_body(w);
      XFixesIntersectRegion(dpy, tmp, cur, body);
      XFixesSetPictureClipRegion(dpy, back_pic, 0, 0, tmp);
      XRenderComposite(dpy, PictOpSrc, p, None, back_pic, off, off, 0, 0, v.x, v.y, v.w, v.h);
      XFixesSubtractRegion(dpy, cur, cur, body);
    }
    XFixesSetPictureClipRegion(dpy, back_pic, 0, 0, cur);
    XRenderComposite(dpy, PictOpSrc, wall.pic, None, back_pic, 0, 0, 0, 0, 0, 0, SW, SH);
    shell_paint_under(cur);
    /* bottom-up: shadows, corners, translucent and animated windows */
    for (int i = 0; i < nstack; i++) {
      CW *w = stack[i]; if (!w->clip) continue;
      Rect v = cw_vis(w); int off = cw_srcoff(w);
      if (w->anim) {
        XFixesSetPictureClipRegion(dpy, back_pic, 0, 0, w->clip);
        double t = (now_ms() - w->a_t0) / w->a_dur; anim_step_cw(w, t);
      } else {
        Picture p = cw_picture(w);
        if (!w->argb) XFixesSubtractRegion(dpy, tmp, w->clip, cw_body(w)); else XFixesCopyRegion(dpy, tmp, w->clip);
        XFixesSetPictureClipRegion(dpy, back_pic, 0, 0, tmp);
        paint_shadow(w, v, back_pic);
        w->last_ext = cw_extent(w);
        if (p && w->argb) XRenderComposite(dpy, PictOpOver, p, None, back_pic, off, off, 0, 0, v.x, v.y, v.w, v.h);
        else if (p && cw_rounded(w) && v.w > 2 * WIN_R && v.h > 2 * WIN_R) {
          int R = WIN_R;
          XRenderComposite(dpy, PictOpOver, p, corner_mask[0], back_pic, off, off, 0, 0, v.x, v.y, R, R);
          XRenderComposite(dpy, PictOpOver, p, corner_mask[1], back_pic, off + v.w - R, off, 0, 0, v.x + v.w - R, v.y, R, R);
          XRenderComposite(dpy, PictOpOver, p, corner_mask[2], back_pic, off, off + v.h - R, 0, 0, v.x, v.y + v.h - R, R, R);
          XRenderComposite(dpy, PictOpOver, p, corner_mask[3], back_pic, off + v.w - R, off + v.h - R, 0, 0, v.x + v.w - R, v.y + v.h - R, R, R);
        }
      }
      XFixesDestroyRegion(dpy, w->clip); w->clip = 0;
    }
    XFixesDestroyRegion(dpy, cur); XFixesDestroyRegion(dpy, tmp);
  }
  XFixesSetPictureClipRegion(dpy, back_pic, 0, 0, region);
  shell_paint_over(region);
  /* no back buffer: we paint straight into the overlay window. The display shim only picks damage up in X's
     block handler, i.e. after the whole flushed batch of paint requests, so frames stay atomic, and every
     damaged pixel is copied once less (the copies are DRAM-bound on this SoC: ~1.5 ms per MB). */
  XFixesDestroyRegion(dpy, region);
  XFixesSetPictureClipRegion(dpy, back_pic, 0, 0, None);
  if (prof) { XSync(dpy, False); LOG("paint %ld px in %d rects: %.2f ms (X side incl.)\n", area, nrect, now_ms() - t0); }
  last_paint_ms = now_ms() - t0; nframes++; paint_ms_total += last_paint_ms;
}

/* --- window animations (open / minimise / restore / zoom) */
static int anim_count;
static float anim_speed = 1; /* 0 = instant (frame budget guard) */
static void cw_anim(CW *w, int kind, Rect from, Rect to, float al0, float al1, double dur, int unmap_after) {
  if (anim_speed <= 0 || dur <= 0) { if (unmap_after) {} return; }
  if (!w->anim) anim_count++;
  w->anim = kind; w->a_t0 = now_ms(); w->a_dur = dur / anim_speed; w->a_from = from; w->a_to = to; w->a_al0 = al0; w->a_al1 = al1;
  w->a_unmap_after = unmap_after; w->a_last = r_union(from, to);
  damage_rect(w->a_last.x - 2, w->a_last.y - 2, w->a_last.w + 4, w->a_last.h + 4);
  anim_kick();
}
static void cw_anim_end(CW *w) {
  if (!w->anim) return;
  w->anim = 0; anim_count--;
  damage_rect(w->a_last.x - 2, w->a_last.y - 2, w->a_last.w + 4, w->a_last.h + 4);
  damage_cw(w);
  if (w->mapped && w->has_content && !(w->c && w->c->minimized)) cw_free_old(w);
}
static void anim_step_cw(CW *w, double t) {
  float k = w->anim == AN_OPEN ? ease_out((float)t) : ease_io((float)t);
  Rect r = {(int)(w->a_from.x + (w->a_to.x - w->a_from.x) * k), (int)(w->a_from.y + (w->a_to.y - w->a_from.y) * k),
            (int)(w->a_from.w + (w->a_to.w - w->a_from.w) * k), (int)(w->a_from.h + (w->a_to.h - w->a_from.h) * k)};
  float a = w->a_al0 + (w->a_al1 - w->a_al0) * k;
  Picture src = w->pic && w->mapped && w->has_content && w->anim != AN_MIN ? w->pic : (w->old_pic ? w->old_pic : cw_picture(w));
  int sw = src == w->old_pic ? w->old_w : w->w, sh = src == w->old_pic ? w->old_h : w->h, off = cw_srcoff(w);
  if (src) paint_scaled(w, src, sw - 2 * off, sh - 2 * off, off, r, a, 0);
  w->a_last = r_union(w->a_last, r);
}
/* called every animation frame before paint: damage the area animated windows cover, end finished ones */
static void anims_tick(double now) {
  for (int i = 0; i < nstack; i++) {
    CW *w = stack[i]; if (!w->anim) continue;
    Rect l = w->a_last; damage_rect(l.x - 2, l.y - 2, l.w + 4, l.h + 4);
    double t = (now - w->a_t0) / w->a_dur;
    float k = w->anim == AN_OPEN ? ease_out((float)t) : ease_io((float)t);
    Rect r = {(int)(w->a_from.x + (w->a_to.x - w->a_from.x) * k), (int)(w->a_from.y + (w->a_to.y - w->a_from.y) * k),
              (int)(w->a_from.w + (w->a_to.w - w->a_from.w) * k), (int)(w->a_from.h + (w->a_to.h - w->a_from.h) * k)};
    w->a_last = r; damage_rect(r.x - 2, r.y - 2, r.w + 4, r.h + 4);
    if (t >= 1) cw_anim_end(w);
  }
}

static void comp_init(void) {
  XCompositeRedirectSubwindows(dpy, root, CompositeRedirectManual);
  cow = XCompositeGetOverlayWindow(dpy, root);
  XserverRegion empty = XFixesCreateRegion(dpy, 0, 0);
  XFixesSetWindowShapeRegion(dpy, cow, ShapeInput, 0, 0, empty);
  XFixesDestroyRegion(dpy, empty);
  XRenderPictureAttributes pa; pa.subwindow_mode = IncludeInferiors;
  root_pic = XRenderCreatePicture(dpy, cow, fmt_rgb, CPSubwindowMode, &pa);
  back_pic = root_pic;
  dmg_all = XFixesCreateRegion(dpy, 0, 0);
  XRectangle sr = {0, 0, (unsigned short)SW, (unsigned short)SH};
  screen_region = XFixesCreateRegion(dpy, &sr, 1);
  shadow_build(&shadows[0], 13, .40f, 9, WIN_R);
  shadow_build(&shadows[1], 7, .26f, 4, WIN_R);
  shadow_build(&shadows[2], 5, .28f, 3, 6);
  corner_masks_build();
  /* existing windows, bottom to top */
  Window r, p, *ch = 0; unsigned n = 0;
  if (XQueryTree(dpy, root, &r, &p, &ch, &n)) { for (unsigned i = 0; i < n; i++) cw_add(ch[i], 1); if (ch) XFree(ch); }
  damage_all();
}

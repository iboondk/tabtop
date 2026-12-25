/* wm.c — reparenting window manager: frames with macOS traffic lights, move/resize (20 px invisible
 * touch margins), zoom, minimise, fullscreen, focus, stacking, EWMH/ICCCM. */

static Client *clients[MAXC]; static int nclients; /* stacking order, bottom -> top */
static Rect workarea;
static Window wm_check;
static int xerror;
static Cursor cur_arrow, cur_ew, cur_ns, cur_nwse, cur_nesw, cur_move;

static long *get_prop(Window w, Atom a, Atom type, unsigned long *n) {
  Atom at; int af; unsigned long after; unsigned char *d = 0;
  if (XGetWindowProperty(dpy, w, a, 0, 4096, False, type, &at, &af, n, &after, &d) != Success || !d) { *n = 0; return 0; }
  if (!*n) { XFree(d); return 0; }
  return (long *)d;
}
static void get_title(Window w, char *out, int max) {
  out[0] = 0; Atom at; int af; unsigned long n, after; unsigned char *d = 0;
  if (XGetWindowProperty(dpy, w, A_NET_WM_NAME, 0, 256, False, A_UTF8, &at, &af, &n, &after, &d) == Success && d) {
    if (n) { snprintf(out, max, "%s", (char *)d); XFree(d); return; } XFree(d);
  }
  char *nm = 0; if (XFetchName(dpy, w, &nm) && nm) { snprintf(out, max, "%s", nm); XFree(nm); }
}
static Client *client_of(Window w) {
  for (int i = 0; i < nclients; i++) if (clients[i]->win == w || clients[i]->frame == w) return clients[i];
  return 0;
}
static void send_proto(Window w, Atom proto) {
  XEvent e; memset(&e, 0, sizeof e);
  e.xclient.type = ClientMessage; e.xclient.window = w; e.xclient.message_type = A_WM_PROTOCOLS; e.xclient.format = 32;
  e.xclient.data.l[0] = proto; e.xclient.data.l[1] = CurrentTime;
  XSendEvent(dpy, w, False, NoEventMask, &e);
}
static void set_wm_state(Client *c, long st) { long d[2] = {st, None}; XChangeProperty(dpy, c->win, A_WM_STATE, A_WM_STATE, 32, PropModeReplace, (unsigned char *)d, 2); }
static void set_net_state(Client *c) {
  Atom a[8]; int n = 0;
  if (c->maximized) { a[n++] = A_NET_STATE_MAXV; a[n++] = A_NET_STATE_MAXH; }
  if (c->fullscreen) a[n++] = A_NET_STATE_FS;
  if (c->minimized) a[n++] = A_NET_STATE_HIDDEN;
  if (c->above) a[n++] = A_NET_STATE_ABOVE;
  if (c->modal) a[n++] = A_NET_STATE_MODAL;
  XChangeProperty(dpy, c->win, A_NET_WM_STATE, XA_ATOM, 32, PropModeReplace, (unsigned char *)a, n);
}
static void update_client_list(void) {
  Window l[MAXC]; int n = 0;
  for (int i = 0; i < nclients; i++) l[n++] = clients[i]->win;
  XChangeProperty(dpy, root, A_NET_CLIENT_LIST, XA_WINDOW, 32, PropModeReplace, (unsigned char *)l, n);
  XChangeProperty(dpy, root, A_NET_CLIENT_LIST_STACKING, XA_WINDOW, 32, PropModeReplace, (unsigned char *)l, n);
}

/* ------------------------------------------------------------------ geometry */
static int dock_top(void);
static int menubar_visible(void);
static void workarea_update(void) {
  int top = MB_H, bot = dock_autohide ? SH : dock_top() - 4;
  for (int i = 0; i < nclients; i++) { Client *c = clients[i]; if (c->type == T_DOCK && !c->minimized) { if (c->strut[2] > top) top = c->strut[2]; if (SH - c->strut[3] < bot) bot = SH - c->strut[3]; } }
  workarea.x = 0; workarea.y = top; workarea.w = SW; workarea.h = maxi(bot - top, 200);
  long d[4] = {workarea.x, workarea.y, workarea.w, workarea.h};
  XChangeProperty(dpy, root, A_NET_WORKAREA, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)d, 4);
}
static Rect frame_rect(Client *c) { Rect r = {c->x - c->m, c->y - c->tb - c->m, c->w + 2 * c->m, c->h + c->tb + 2 * c->m}; return r; }
static Rect vis_rect(Client *c) { Rect r = {c->x, c->y - c->tb, c->w, c->h + c->tb}; return r; }
static void send_configure(Client *c) {
  XConfigureEvent ce; memset(&ce, 0, sizeof ce);
  ce.type = ConfigureNotify; ce.display = dpy; ce.event = c->win; ce.window = c->win;
  ce.x = c->x; ce.y = c->y; ce.width = c->w; ce.height = c->h; ce.border_width = 0; ce.above = None; ce.override_redirect = False;
  XSendEvent(dpy, c->win, False, StructureNotifyMask, (XEvent *)&ce);
}
static void frame_draw(Client *c);
static void frame_input_shape(Client *c);
static void apply_geom(Client *c, int resized) {
  if (!c->frame) { XMoveResizeWindow(dpy, c->win, c->x, c->y, c->w, c->h); return; }
  Rect f = frame_rect(c);
  XMoveResizeWindow(dpy, c->frame, f.x, f.y, f.w, f.h);
  if (resized) { XMoveResizeWindow(dpy, c->win, c->m, c->m + c->tb, c->w, c->h); frame_draw(c); frame_input_shape(c); }
  send_configure(c);
}
static void constrain_size(Client *c, int *w, int *h) {
  int mw = c->minw > 0 ? c->minw : 120, mh = c->minh > 0 ? c->minh : 60;
  if (*w < mw) *w = mw; if (*h < mh) *h = mh;
  if (c->maxw > 0 && *w > c->maxw) *w = c->maxw; if (c->maxh > 0 && *h > c->maxh) *h = c->maxh;
}
static void keep_on_screen(Client *c) {
  if (c->fullscreen) return;
  /* title bar never under the menu bar, and at least 80 px of the window reachable */
  if (c->y - c->tb < workarea.y) c->y = workarea.y + c->tb;
  if (c->y > SH - 40) c->y = SH - 40;
  if (c->x + c->w < 80) c->x = 80 - c->w;
  if (c->x > SW - 80) c->x = SW - 80;
}

/* ------------------------------------------------------------------ title bar */
static int tl_center(int i) { return 18 + i * 21; } /* traffic light x centres (vis coords) */
#define TL_R 6.5f
static void frame_draw(Client *c) {
  if (!c->frame || !c->tb || c->w <= 0) return;
  int W = c->w, H = c->tb, act = c == focused;
  Canvas cv = cv_new(W, H);
  u32 top, bot, sep, fg;
  if (!dark) { top = act ? 0xEDEBEE : 0xF6F5F7; bot = act ? 0xE3E1E4 : 0xF6F5F7; sep = act ? 0xCFCDD0 : 0xDEDCDF; fg = act ? 0x3B3A3D : 0xA9A8AB; }
  else { top = act ? 0x3C3A3F : 0x2E2D31; bot = act ? 0x353338 : 0x2E2D31; sep = 0x1C1B1E; fg = act ? 0xE2E1E5 : 0x7D7C80; }
  for (int y = 0; y < H; y++) { u32 col = mix(top, bot, (float)y / H) | 0xFF000000u; for (int x = 0; x < W; x++) cv.px[y * W + x] = col; }
  for (int x = 0; x < W; x++) cv.px[(H - 1) * W + x] = sep | 0xFF000000u;
  if (!dark) for (int x = 0; x < W; x++) px_over(&cv.px[x], 0xFFFFFF, .55f); /* top highlight */
  static const u32 tlc[3] = {0xFF5F57, 0xFEBC2E, 0x28C840}, tlb[3] = {0xE0443E, 0xDEA123, 0x1AAB29};
  int nbtn = 3;
  for (int i = 0; i < nbtn; i++) {
    float cx = tl_center(i), cy = H / 2.f;
    int disabled = (i > 0 && (c->type == T_DIALOG || c->transient)) || (i == 2 && c->maxw > 0 && c->maxw == c->minw);
    u32 col = act && !disabled ? tlc[i] : (dark ? 0x5A595D : 0xD2D1D4), brd = act && !disabled ? tlb[i] : (dark ? 0x4A494D : 0xC2C1C4);
    fill_circle(&cv, cx, cy, TL_R, brd, 1); fill_circle(&cv, cx, cy, TL_R - .8f, col, 1);
    if (c->tl_press == i) fill_circle(&cv, cx, cy, TL_R - .8f, 0x000000, .22f);
    if ((c->tl_hover >= 0 || c->tl_press >= 0) && !disabled) {
      u32 gc = i == 0 ? 0x8C1A10 : i == 1 ? 0x985712 : 0x0B650D; float s = 3.1f;
      if (i == 0) { line_aa(&cv, cx - s, cy - s, cx + s, cy + s, 1.3f, gc, .95f); line_aa(&cv, cx - s, cy + s, cx + s, cy - s, 1.3f, gc, .95f); }
      else if (i == 1) line_aa(&cv, cx - s - .5f, cy, cx + s + .5f, cy, 1.4f, gc, .95f);
      else { /* zoom: two arrow heads */
        fill_tri(&cv, cx - s, cy - s, cx + 1.7f, cy - s, cx - s, cy + 1.7f, gc, .9f);
        fill_tri(&cv, cx + s, cy + s, cx - 1.7f, cy + s, cx + s, cy - 1.7f, gc, .9f);
      }
    }
  }
  put16(c->frame, &cv, 0, 0, W, H, c->m, c->m);
  cv_free(&cv);
  XftFont *f = FNT(14, 180);
  char t[256]; int lim = W - 2 * 78; if (lim < 40) lim = 40;
  ellipsize(f, c->title[0] ? c->title : (c->app >= 0 ? apps[c->app].name : ""), t, sizeof t, lim);
  int tw = text_w(f, t), tx = c->m + (W - tw) / 2; if (tx < c->m + 74) tx = c->m + 74;
  text_at(c->frame, 0, f, tx, c->m + baseline_mid(f, H / 2), fg, 1, t);
}

/* ------------------------------------------------------------------ stacking & focus */
static Window shell_inputs[16]; static int nshell_inputs;
static void restack(void) {
  Window l[MAXC + 24]; int n = 0;
  for (int i = 0; i < nshell_inputs; i++) l[n++] = shell_inputs[i];
  for (int pass = 0; pass < 3; pass++)
    for (int i = nclients - 1; i >= 0; i--) {
      Client *c = clients[i]; Window fw = c->frame ? c->frame : c->win;
      int layer = c->type == T_DESKTOP ? 2 : (c->above || c->type == T_DOCK || c->type == T_NOTIF) ? 0 : 1;
      if (layer == pass) l[n++] = fw;
    }
  if (!n) return;
  XRaiseWindow(dpy, l[0]);
  for (int i = 1; i < n; i++) { XWindowChanges wc; wc.sibling = l[i - 1]; wc.stack_mode = Below; XConfigureWindow(dpy, l[i], CWSibling | CWStackMode, &wc); }
  if (prof) { char b[600]; int k = 0; for (int i = 0; i < n && k < 560; i++) k += snprintf(b + k, sizeof b - k, " %lx", l[i]); LOG("restack%s\n", b); }
  update_client_list();
}
static void raise_client(Client *c) {
  int i; for (i = 0; i < nclients; i++) if (clients[i] == c) break; if (i == nclients) return;
  memmove(clients + i, clients + i + 1, (nclients - i - 1) * sizeof(Client *)); clients[nclients - 1] = c;
  /* transients follow their parent */
  for (int k = 0; k < nclients - 1; k++) {
    Client *t = clients[k];
    if (t->transient == c->win && !t->minimized) { memmove(clients + k, clients + k + 1, (nclients - k - 1) * sizeof(Client *)); clients[nclients - 1] = t; k--; if (t == c) break; }
  }
  restack();
}
static void grab_focus_buttons(Client *c, int on) {
  if (on) XGrabButton(dpy, AnyButton, AnyModifier, c->win, False, ButtonPressMask, GrabModeSync, GrabModeAsync, None, None);
  else XUngrabButton(dpy, AnyButton, AnyModifier, c->win);
}
/* the full 20 px touch margin only on the focused window; others keep 6 px so it does not steal clicks */
static void frame_input_shape(Client *c) {
  if (!c->frame) return;
  int m = c == focused ? c->m : mini(c->m, 6);
  XRectangle r = {(short)(c->m - m), (short)(c->m - m), (unsigned short)(c->w + 2 * m), (unsigned short)(c->h + c->tb + 2 * m)};
  XShapeCombineRectangles(dpy, c->frame, ShapeInput, 0, 0, &r, 1, ShapeSet, Unsorted);
}
static Window key_sink;
static void focus(Client *c) {
  if (c && (c->minimized || c->type == T_DOCK || c->type == T_DESKTOP || c->type == T_NOTIF)) c = 0;
  Client *prev = focused;
  if (prev != c) {
    focused = c;
    if (prev && client_of(prev->win)) { grab_focus_buttons(prev, 1); frame_draw(prev); frame_input_shape(prev); if (prev->cw) damage_cw(prev->cw); }
    if (c) { grab_focus_buttons(c, 0); frame_draw(c); frame_input_shape(c); if (c->cw) damage_cw(c->cw); }
  }
  if (c) {
    if (c->can_focus) XSetInputFocus(dpy, c->win, RevertToPointerRoot, CurrentTime);
    if (c->take_focus) send_proto(c->win, A_WM_TAKE_FOCUS);
    XChangeProperty(dpy, root, A_NET_ACTIVE, XA_WINDOW, 32, PropModeReplace, (unsigned char *)&c->win, 1);
  } else {
    XSetInputFocus(dpy, key_sink ? key_sink : PointerRoot, RevertToPointerRoot, CurrentTime);
    Window none = None; XChangeProperty(dpy, root, A_NET_ACTIVE, XA_WINDOW, 32, PropModeReplace, (unsigned char *)&none, 1);
  }
  if (prev != c) shell_frontmost_changed();
}
static Client *top_client(int skip_min) { /* top-most normal visible client */
  for (int i = nclients - 1; i >= 0; i--) { Client *c = clients[i]; if (c->type == T_DOCK || c->type == T_DESKTOP || c->type == T_NOTIF) continue; if (skip_min && c->minimized) continue; return c; }
  return 0;
}
static void focus_top(void) { focus(top_client(1)); }
static void activate(Client *c) {
  if (!c) return;
  if (c->minimized) { extern void client_restore(Client *); client_restore(c); }
  raise_client(c); focus(c);
}

/* ------------------------------------------------------------------ properties */
static void read_type(Client *c) {
  unsigned long n; long *t = get_prop(c->win, A_NET_WM_TYPE, XA_ATOM, &n);
  c->type = T_NORMAL;
  for (unsigned long i = 0; t && i < n; i++) {
    Atom a = (Atom)t[i];
    if (a == A_NET_TYPE_DIALOG) { c->type = T_DIALOG; break; }
    if (a == A_NET_TYPE_UTILITY) { c->type = T_UTILITY; break; }
    if (a == A_NET_TYPE_TOOLBAR) { c->type = T_TOOLBAR; break; }
    if (a == A_NET_TYPE_SPLASH) { c->type = T_SPLASH; break; }
    if (a == A_NET_TYPE_DOCK) { c->type = T_DOCK; break; }
    if (a == A_NET_TYPE_DESKTOP) { c->type = T_DESKTOP; break; }
    if (a == A_NET_TYPE_NOTIFICATION) { c->type = T_NOTIF; break; }
    if (a == A_NET_TYPE_NORMAL) break;
  }
  if (t) XFree(t);
  Window tf = 0; if (XGetTransientForHint(dpy, c->win, &tf) && tf && tf != root) { c->transient = tf; if (c->type == T_NORMAL) c->type = T_DIALOG; }
}
static void read_size_hints(Client *c) {
  XSizeHints sh; long sup;
  c->minw = c->minh = c->maxw = c->maxh = 0;
  if (XGetWMNormalHints(dpy, c->win, &sh, &sup)) {
    if (sh.flags & PMinSize) { c->minw = sh.min_width; c->minh = sh.min_height; }
    if (sh.flags & PMaxSize) { c->maxw = sh.max_width; c->maxh = sh.max_height; }
  }
}
static void read_wm_hints(Client *c) {
  XWMHints *h = XGetWMHints(dpy, c->win);
  c->can_focus = 1;
  if (h) { if (h->flags & InputHint) c->can_focus = h->input; c->urgent = (h->flags & XUrgencyHint) != 0; XFree(h); }
}
static void read_protocols(Client *c) {
  Atom *p; int n; c->take_focus = c->can_delete = 0;
  if (XGetWMProtocols(dpy, c->win, &p, &n)) { for (int i = 0; i < n; i++) { if (p[i] == A_WM_TAKE_FOCUS) c->take_focus = 1; if (p[i] == A_WM_DELETE) c->can_delete = 1; } XFree(p); }
}
static void read_class(Client *c) {
  XClassHint ch; c->cls[0] = c->inst[0] = 0;
  if (XGetClassHint(dpy, c->win, &ch)) { snprintf(c->cls, sizeof c->cls, "%s", ch.res_class ? ch.res_class : ""); snprintf(c->inst, sizeof c->inst, "%s", ch.res_name ? ch.res_name : ""); XFree(ch.res_name); XFree(ch.res_class); }
}
static int motif_no_decor(Window w) {
  unsigned long n; long *m = get_prop(w, A_MOTIF_HINTS, A_MOTIF_HINTS, &n);
  int r = m && n >= 3 && (m[0] & 2) && !(m[2] & 1) && !(m[2] & 2) && !(m[2] & 8); /* decorations without border/title */
  if (m) XFree(m); return r;
}
static void read_strut(Client *c) {
  unsigned long n; long *s = get_prop(c->win, A_NET_STRUT_PARTIAL, XA_CARDINAL, &n);
  if (!s) s = get_prop(c->win, A_NET_STRUT, XA_CARDINAL, &n);
  memset(c->strut, 0, sizeof c->strut);
  if (s && n >= 4) for (int i = 0; i < 4; i++) c->strut[i] = s[i];
  if (s) XFree(s);
}

/* ------------------------------------------------------------------ manage */
static void client_set_fullscreen(Client *c, int on);
static void manage(Window w, int startup) {
  if (nclients >= MAXC || client_of(w) || w == key_sink) return;
  XWindowAttributes wa; if (!XGetWindowAttributes(dpy, w, &wa) || wa.override_redirect || wa.class == InputOnly) return;
  if (startup) {
    if (wa.map_state != IsViewable) { unsigned long n; long *st = get_prop(w, A_WM_STATE, A_WM_STATE, &n); int iconic = st && st[0] == IconicState; if (st) XFree(st); if (!iconic) return; }
  }
  Client *c = calloc(1, sizeof *c);
  c->win = w; c->x = wa.x; c->y = wa.y; c->w = wa.width; c->h = wa.height; c->tl_hover = c->tl_press = -1; c->t_managed = now_ms();
  read_type(c); read_size_hints(c); read_wm_hints(c); read_protocols(c); read_class(c); read_strut(c);
  get_title(w, c->title, sizeof c->title);
  { unsigned long n; long *p = get_prop(w, A_NET_WM_PID, XA_CARDINAL, &n); if (p) { c->pid = (int)p[0]; XFree(p); } }
  c->app = match_app(c->cls, c->inst, c->pid);
  if (c->app < 0 && c->type != T_DOCK && c->type != T_DESKTOP && c->type != T_NOTIF) c->app = app_virtual(c->cls, c->title);
  XSelectInput(dpy, w, PropertyChangeMask | FocusChangeMask);
  XSetWindowBorderWidth(dpy, w, 0);
  int fs = 0;
  { unsigned long n; long *s = get_prop(w, A_NET_WM_STATE, XA_ATOM, &n);
    for (unsigned long i = 0; s && i < n; i++) { if ((Atom)s[i] == A_NET_STATE_FS) fs = 1; if ((Atom)s[i] == A_NET_STATE_ABOVE) c->above = 1; if ((Atom)s[i] == A_NET_STATE_MAXV) c->maximized = 1; if ((Atom)s[i] == A_NET_STATE_MODAL) c->modal = 1; }
    if (s) XFree(s); }
  clients[nclients++] = c;
  if (c->type == T_DOCK || c->type == T_DESKTOP || c->type == T_NOTIF) { /* unframed: keyboard, desktop, notifications */
    c->frame = 0; c->tb = 0; c->m = 0;
    if (c->type != T_DESKTOP) c->above = 1;
    XMapWindow(dpy, w); set_wm_state(c, NormalState);
    workarea_update(); restack();
    LOG("manage %lx unframed type %d (%s)\n", w, c->type, c->cls);
    return;
  }
  c->decor = !motif_no_decor(w) && c->type != T_SPLASH;
  c->tb = c->decor ? TB_H : 0; c->m = c->type == T_SPLASH ? 0 : MARGIN;
  /* placement */
  XSizeHints sh; long sup; int user_pos = 0;
  if (XGetWMNormalHints(dpy, w, &sh, &sup) && (sh.flags & (USPosition | PPosition)) && (c->x || c->y)) user_pos = 1;
  if (c->w > workarea.w) c->w = workarea.w;
  if (c->h + c->tb > workarea.h) c->h = workarea.h - c->tb;
  Client *parent = c->transient ? client_of(c->transient) : 0;
  if (parent) { c->x = parent->x + (parent->w - c->w) / 2; c->y = parent->y + (parent->h - c->h) / 3 + c->tb / 2; }
  else if (!user_pos || startup) {
    if (!startup) { c->x = workarea.x + (workarea.w - c->w) / 2; c->y = workarea.y + c->tb + (workarea.h - c->h - c->tb) / 2; }
    else { c->y += 0; }
  } else {
    /* program-specified positions (tkit centres in the work area, ignoring our title bar): keep x, make room for the bar */
    if (c->y - c->tb < workarea.y) c->y = workarea.y + c->tb;
    if (c->y + c->h > workarea.y + workarea.h && c->h + c->tb <= workarea.h) c->y = workarea.y + workarea.h - c->h;
  }
  /* cascade over an existing window at the same spot */
  for (int k = 0, moved = 1; k < 8 && moved; k++) {
    moved = 0;
    for (int i = 0; i < nclients - 1; i++) { Client *o = clients[i]; if (o->frame && !o->minimized && abs(o->x - c->x) < 40 && abs(o->y - c->y) < 40) { c->x = o->x + 30; c->y = o->y + 30; moved = 1; } }
  }
  if (c->y + c->h > workarea.y + workarea.h && c->h + c->tb <= workarea.h) c->y = workarea.y + workarea.h - c->h;
  if (c->x + c->w > SW) c->x = maxi(0, SW - c->w);
  keep_on_screen(c);
  Rect f = frame_rect(c);
  XSetWindowAttributes sa; sa.override_redirect = True; sa.background_pixmap = None; sa.border_pixel = 0; sa.colormap = cmap;
  sa.event_mask = ButtonPressMask | ButtonReleaseMask | PointerMotionMask | EnterWindowMask | LeaveWindowMask | ExposureMask | SubstructureRedirectMask | SubstructureNotifyMask;
  sa.cursor = cur_arrow;
  c->frame = XCreateWindow(dpy, root, f.x, f.y, f.w, f.h, 0, depth, InputOutput, vis, CWOverrideRedirect | CWBackPixmap | CWBorderPixel | CWColormap | CWEventMask | CWCursor, &sa);
  XAddToSaveSet(dpy, w);
  if (wa.map_state == IsViewable) c->ignore_unmap++;
  XReparentWindow(dpy, w, c->frame, c->m, c->m + c->tb);
  XResizeWindow(dpy, w, c->w, c->h);
  long ext[4] = {0, 0, c->tb, 0}; XChangeProperty(dpy, w, A_NET_FRAME_EXTENTS, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)ext, 4);
  grab_focus_buttons(c, 1); frame_input_shape(c);
  if (c->maximized) { c->maximized = 0; extern void client_zoom(Client *, int); client_zoom(c, 0); }
  { unsigned long n; long *st = get_prop(w, A_WM_STATE, A_WM_STATE, &n); int iconic = startup && st && st[0] == IconicState; if (st) XFree(st);
    if (iconic) { c->minimized = 1; set_wm_state(c, IconicState); }
    else { XMapWindow(dpy, w); XMapWindow(dpy, c->frame); set_wm_state(c, NormalState); } }
  set_net_state(c);
  send_configure(c);
  if (fs) client_set_fullscreen(c, 1);
  if (!c->minimized) { raise_client(c); if (c->type != T_UTILITY || !focused) focus(c); }
  else restack();
  frame_draw(c);
  LOG("manage %lx '%s' class %s app %d at %d,%d %dx%d\n", w, c->title, c->cls, c->app, c->x, c->y, c->w, c->h);
  dock_relayout();
}
static void unmanage(Client *c, int destroyed) {
  int i; for (i = 0; i < nclients; i++) if (clients[i] == c) break; if (i == nclients) return;
  memmove(clients + i, clients + i + 1, (nclients - i - 1) * sizeof(Client *)); nclients--;
  if (!destroyed) {
    XUngrabButton(dpy, AnyButton, AnyModifier, c->win);
    if (c->frame) { XReparentWindow(dpy, c->win, root, c->x, c->y); XRemoveFromSaveSet(dpy, c->win); }
    set_wm_state(c, WithdrawnState);
  }
  if (c->frame) { if (c->cw) { CW *w = c->cw; damage_cw(w); w->c = 0; c->cw = 0; } XDestroyWindow(dpy, c->frame); }
  if (focused == c) { focused = 0; focus_top(); }
  LOG("unmanage %lx\n", c->win);
  int was_dock = c->type == T_DOCK;
  free(c);
  update_client_list();
  if (was_dock) workarea_update();
  shell_frontmost_changed(); dock_relayout();
}

/* ------------------------------------------------------------------ actions */
static void client_close(Client *c) {
  if (!c) return;
  if (c->can_delete) send_proto(c->win, A_WM_DELETE);
  else XKillClient(dpy, c->win);
}
static void client_minimize(Client *c) {
  if (!c || c->minimized || !c->frame) return;
  CW *w = c->cw;
  if (w) damage_cw(w);
  Rect from = vis_rect(c), to = dock_icon_rect_for_app(c->app);
  c->minimized = 1;
  if (w) { cw_picture(w); w->has_content = w->has_content || w->pic; }
  c->ignore_unmap++; XUnmapWindow(dpy, c->win);
  XUnmapWindow(dpy, c->frame);
  set_wm_state(c, IconicState); set_net_state(c);
  if (w) { cw_retain(w); cw_anim(w, AN_MIN, from, to, 1, .5f, 300, 1); }
  if (focused == c) { focused = 0; focus_top(); }
  dock_relayout();
}
void client_restore(Client *c) {
  if (!c || !c->minimized) return;
  c->minimized = 0;
  XMapWindow(dpy, c->win); XMapWindow(dpy, c->frame);
  set_wm_state(c, NormalState); set_net_state(c);
  if (c->cw) cw_anim(c->cw, AN_RESTORE, dock_icon_rect_for_app(c->app), vis_rect(c), .5f, 1, 280, 0);
  raise_client(c); focus(c);
  dock_relayout();
}
void client_zoom(Client *c, int animate) {
  if (!c || !c->frame || c->fullscreen) return;
  Rect from = vis_rect(c);
  if (!c->maximized) {
    c->saved = (Rect){c->x, c->y, c->w, c->h};
    int w = workarea.w, h = workarea.h - c->tb;
    if (c->maxw > 0 && w > c->maxw) w = c->maxw; if (c->maxh > 0 && h > c->maxh) h = c->maxh;
    c->x = workarea.x + (workarea.w - w) / 2; c->y = workarea.y + c->tb; c->w = w; c->h = h; c->maximized = 1;
  } else {
    c->x = c->saved.x; c->y = c->saved.y; c->w = c->saved.w; c->h = c->saved.h; c->maximized = 0;
    keep_on_screen(c);
  }
  if (animate && c->cw) { cw_retain(c->cw); cw_anim(c->cw, AN_ZOOM, from, vis_rect(c), 1, 1, 200, 0); }
  apply_geom(c, 1); set_net_state(c);
}
static void client_set_fullscreen(Client *c, int on) {
  if (!c || !c->frame || c->fullscreen == on) return;
  if (on) {
    if (!c->maximized) c->saved = (Rect){c->x, c->y, c->w, c->h};
    c->fullscreen = 1; c->tb = 0; c->m = 0; c->x = 0; c->y = 0; c->w = SW; c->h = SH;
  } else {
    c->fullscreen = 0; c->tb = c->decor ? TB_H : 0; c->m = MARGIN;
    if (c->maximized) { c->maximized = 0; c->x = c->saved.x; c->y = c->saved.y; c->w = c->saved.w; c->h = c->saved.h; client_zoom(c, 0); }
    else { c->x = c->saved.x; c->y = c->saved.y; c->w = c->saved.w; c->h = c->saved.h; }
  }
  if (c->cw) cw_body_invalidate(c->cw);
  apply_geom(c, 1); set_net_state(c);
  long ext[4] = {0, 0, c->tb, 0}; XChangeProperty(dpy, c->win, A_NET_FRAME_EXTENTS, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)ext, 4);
  raise_client(c); focus(c); update_input_windows(); damage_all();
}
static int app_window_count(int ai, int visible_only) { int n = 0; for (int i = 0; i < nclients; i++) if (clients[i]->app == ai && clients[i]->frame && (!visible_only || !clients[i]->minimized)) n++; return n; }
static void app_activate(int ai) { /* dock click on a running app: restore + raise all its windows, focus the top one */
  Client *top = 0; int any_visible = 0;
  for (int i = 0; i < nclients; i++) if (clients[i]->app == ai && clients[i]->frame && !clients[i]->minimized) any_visible = 1;
  Client *list[MAXC]; int n = 0;
  for (int i = 0; i < nclients; i++) if (clients[i]->app == ai && clients[i]->frame) list[n++] = clients[i];
  for (int i = 0; i < n; i++) {
    Client *c = list[i];
    if (c->minimized) { if (!any_visible || i == n - 1) client_restore(c); else continue; }
    raise_client(c); top = c;
  }
  if (top) focus(top);
}
static void app_quit(int ai) { for (int i = nclients - 1; i >= 0; i--) if (i < nclients && clients[i]->app == ai && clients[i]->frame) client_close(clients[i]); }
static void app_hide(int ai) { for (int i = nclients - 1; i >= 0; i--) if (i < nclients && clients[i]->app == ai && clients[i]->frame && !clients[i]->minimized) client_minimize(clients[i]); }

/* ------------------------------------------------------------------ pointer: move / resize / traffic lights */
enum { DRAG_NONE, DRAG_MOVE, DRAG_RESIZE, DRAG_TL };
static struct { int kind, edges; Client *c; int px, py; Rect start; double t; int moved; } drag;
static struct { Window w; double t; int x, y; } last_click;
static void set_frame_cursor(Client *c, Cursor cu) { static Cursor last; static Window lw; if (lw == c->frame && last == cu) return; XDefineCursor(dpy, c->frame, cu); lw = c->frame; last = cu; }
static int frame_edges(Client *c, int fx, int fy) { /* fx,fy frame-relative; returns edges bitmask for margin hits */
  int lx = fx - c->m, ly = fy - c->m, W = c->w, H = c->h + c->tb, e = 0, K = 26;
  if (lx < 0) e |= 1; else if (lx >= W) e |= 2;
  if (ly < 0) e |= 4; else if (ly >= H) e |= 8;
  if (e) { /* generous corners */
    if ((e & 12) && lx < K) e |= 1; if ((e & 12) && lx >= W - K) e |= 2;
    if ((e & 3) && ly < K) e |= 4; if ((e & 3) && ly >= H - K) e |= 8;
  }
  return e;
}
static Cursor edge_cursor(int e) {
  if ((e & 5) == 5 || (e & 10) == 10) return cur_nwse; if ((e & 6) == 6 || (e & 9) == 9) return cur_nesw;
  if (e & 3) return cur_ew; if (e & 12) return cur_ns; return cur_arrow;
}
static int tl_hit(Client *c, int fx, int fy) {
  int lx = fx - c->m, ly = fy - c->m;
  if (!c->tb || ly < 0 || ly >= c->tb || lx < 4 || lx > tl_center(2) + 12) return -1;
  int i = (lx - 8) / 21; return clampi(i, 0, 2);
}
static void frame_press(Client *c, XButtonEvent *e) {
  if (e->button > 3) return;
  raise_client(c); focus(c);
  int fx = e->x, fy = e->y;
  int edges = c->fullscreen ? 0 : frame_edges(c, fx, fy);
  drag.c = c; drag.px = e->x_root; drag.py = e->y_root; drag.start = (Rect){c->x, c->y, c->w, c->h}; drag.t = now_ms(); drag.moved = 0;
  if (edges && !c->maximized && !(c->maxw > 0 && c->maxw == c->minw && c->maxh == c->minh)) {
    drag.kind = DRAG_RESIZE; drag.edges = edges;
  } else if (!edges) {
    int t = tl_hit(c, fx, fy);
    if (t >= 0) { drag.kind = DRAG_TL; drag.edges = t; c->tl_press = t; frame_draw(c); }
    else if (fy - c->m < c->tb) {
      drag.kind = DRAG_MOVE;
      if (last_click.w == c->frame && now_ms() - last_click.t < 450 && abs(e->x_root - last_click.x) < 16 && abs(e->y_root - last_click.y) < 16) {
        drag.kind = DRAG_NONE; last_click.w = 0; client_zoom(c, 1); return;
      }
      last_click.w = c->frame; last_click.t = now_ms(); last_click.x = e->x_root; last_click.y = e->y_root;
    } else drag.kind = DRAG_NONE;
  } else drag.kind = DRAG_MOVE; /* margins of a maximised window move it */
  if (drag.kind != DRAG_NONE)
    XGrabPointer(dpy, c->frame, False, ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None,
                 drag.kind == DRAG_RESIZE ? edge_cursor(drag.edges) : cur_arrow, CurrentTime);
}
static double last_resize_ms;
static void drag_motion(int rx, int ry) {
  Client *c = drag.c; if (!c || !client_of(c->win)) { drag.kind = DRAG_NONE; return; }
  int dx = rx - drag.px, dy = ry - drag.py;
  if (!drag.moved && abs(dx) < 3 && abs(dy) < 3) return;
  drag.moved = 1;
  if (drag.kind == DRAG_MOVE) {
    if (c->maximized) { /* drag a zoomed window out: restore its size under the finger */
      float rel = (float)(drag.px - c->x) / c->w; c->maximized = 0; set_net_state(c);
      c->w = c->saved.w; c->h = c->saved.h; drag.start.w = c->w; drag.start.h = c->h;
      drag.start.x = drag.px - (int)(rel * c->w); apply_geom(c, 1);
    }
    c->x = drag.start.x + dx; c->y = drag.start.y + dy;
    if (c->y - c->tb < workarea.y) c->y = workarea.y + c->tb;
    if (c->y > SH - 30) c->y = SH - 30;
    Rect f = frame_rect(c); XMoveWindow(dpy, c->frame, f.x, f.y);
  } else if (drag.kind == DRAG_RESIZE) {
    double now = now_ms(); if (now - last_resize_ms < 14) return; last_resize_ms = now;
    int x = drag.start.x, y = drag.start.y, w = drag.start.w, h = drag.start.h;
    if (drag.edges & 2) w = drag.start.w + dx;
    if (drag.edges & 8) h = drag.start.h + dy;
    if (drag.edges & 1) w = drag.start.w - dx;
    if (drag.edges & 4) h = drag.start.h - dy;
    constrain_size(c, &w, &h);
    if (drag.edges & 1) x = drag.start.x + drag.start.w - w;
    if (drag.edges & 4) { y = drag.start.y + drag.start.h - h; if (y - c->tb < workarea.y) { h -= workarea.y + c->tb - y; y = workarea.y + c->tb; } }
    if (w == c->w && h == c->h && x == c->x && y == c->y) return;
    int resized = w != c->w || h != c->h;
    c->x = x; c->y = y; c->w = w; c->h = h;
    apply_geom(c, resized);
  } else if (drag.kind == DRAG_TL) {
    Rect f = frame_rect(c); int t = tl_hit(c, rx - f.x, ry - f.y);
    int want = t == drag.edges ? t : -1;
    if (want != c->tl_press) { c->tl_press = want; frame_draw(c); }
  }
}
static void drag_release(int rx, int ry) {
  Client *c = drag.c; int kind = drag.kind; drag.kind = DRAG_NONE; drag.c = 0;
  XUngrabPointer(dpy, CurrentTime);
  if (!c || !client_of(c->win)) return;
  if (kind == DRAG_MOVE || kind == DRAG_RESIZE) { keep_on_screen(c); apply_geom(c, kind == DRAG_RESIZE); }
  if (kind == DRAG_TL) {
    Rect f = frame_rect(c); int t = tl_hit(c, rx - f.x, ry - f.y), p = drag.edges;
    c->tl_press = -1; frame_draw(c);
    if (t == p && t >= 0) {
      if (t == 0) client_close(c);
      else if (t == 1 && c->type != T_DIALOG && !c->transient) client_minimize(c);
      else if (t == 2 && !(c->maxw > 0 && c->maxw == c->minw)) client_zoom(c, 1);
    }
  }
}
static void frame_motion(Client *c, XMotionEvent *e) {
  int t = tl_hit(c, e->x, e->y);
  int hov = t >= 0 ? 0 : -1;
  if (hov != c->tl_hover) { c->tl_hover = hov; frame_draw(c); }
  int edges = c->fullscreen || c->maximized ? 0 : frame_edges(c, e->x, e->y);
  set_frame_cursor(c, edge_cursor(edges));
}

/* ------------------------------------------------------------------ X events */
static void ev_map_request(XMapRequestEvent *e) {
  Client *c = client_of(e->window);
  if (c) { if (c->minimized) client_restore(c); else { XMapWindow(dpy, c->win); if (c->frame) XMapWindow(dpy, c->frame); activate(c); } return; }
  manage(e->window, 0);
}
static void ev_configure_request(XConfigureRequestEvent *e) {
  Client *c = client_of(e->window);
  if (!c || !c->frame) {
    XWindowChanges wc = {e->x, e->y, e->width, e->height, e->border_width, e->above, e->detail};
    XConfigureWindow(dpy, e->window, e->value_mask, &wc);
    if (c) { if (e->value_mask & CWX) c->x = e->x; if (e->value_mask & CWY) c->y = e->y; if (e->value_mask & CWWidth) c->w = e->width; if (e->value_mask & CWHeight) c->h = e->height; }
    return;
  }
  if (c->fullscreen || c->maximized) { send_configure(c); return; }
  int resized = 0;
  if (e->value_mask & (CWWidth | CWHeight)) {
    int w = e->value_mask & CWWidth ? e->width : c->w, h = e->value_mask & CWHeight ? e->height : c->h;
    constrain_size(c, &w, &h);
    if (w != c->w || h != c->h) { resized = 1; c->w = mini(w, SW); c->h = mini(h, SH - MB_H - c->tb); }
  }
  if (e->value_mask & CWX) c->x = e->x;
  if (e->value_mask & CWY) c->y = e->y;
  if (e->value_mask & (CWX | CWY)) keep_on_screen(c);
  apply_geom(c, resized);
  if ((e->value_mask & CWStackMode) && e->detail == Above) activate(c);
}
static void ev_property(XPropertyEvent *e) {
  Client *c = client_of(e->window); if (!c || e->window != c->win) return;
  if (e->atom == XA_WM_NAME || e->atom == A_NET_WM_NAME) { get_title(c->win, c->title, sizeof c->title); frame_draw(c); if (c == focused) shell_frontmost_changed(); }
  else if (e->atom == XA_WM_NORMAL_HINTS) read_size_hints(c);
  else if (e->atom == XA_WM_HINTS) { int u = c->urgent; read_wm_hints(c); if (c->urgent && !u && c->app >= 0) { apps[c->app].bounce_t0 = now_ms(); anim_kick(); } }
  else if (e->atom == A_NET_STRUT || e->atom == A_NET_STRUT_PARTIAL) { read_strut(c); workarea_update(); }
  else if (e->atom == A_MS_OSK) { unsigned long n; long *v = get_prop(c->win, A_MS_OSK, XA_CARDINAL, &n); if (v) { if (c == focused) osk_show(v[0] != 0); XFree(v); } }
}
static void ev_client_message(XClientMessageEvent *e) {
  Client *c = client_of(e->window);
  if (e->message_type == A_NET_ACTIVE) { if (c) activate(c); return; }
  if (e->message_type == A_NET_CLOSE) { if (c) client_close(c); return; }
  if (e->message_type == A_WM_CHANGE_STATE) { if (c && e->data.l[0] == IconicState) client_minimize(c); return; }
  if (e->message_type == A_NET_REQ_FRAME_EXTENTS) {
    long ext[4] = {0, 0, TB_H, 0}; XChangeProperty(dpy, e->window, A_NET_FRAME_EXTENTS, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)ext, 4); return;
  }
  if (!c) return;
  if (e->message_type == A_NET_WM_STATE) {
    long act = e->data.l[0];
    for (int i = 1; i <= 2; i++) {
      Atom a = (Atom)e->data.l[i]; if (!a) continue;
      if (a == A_NET_STATE_FS) client_set_fullscreen(c, act == 2 ? !c->fullscreen : act);
      else if (a == A_NET_STATE_MAXV || a == A_NET_STATE_MAXH) { int want = act == 2 ? !c->maximized : act; if (want != c->maximized) client_zoom(c, 1); i = 3; }
      else if (a == A_NET_STATE_HIDDEN) { if (act == 1 || (act == 2 && !c->minimized)) client_minimize(c); else client_restore(c); }
      else if (a == A_NET_STATE_ABOVE) { c->above = act == 2 ? !c->above : act; restack(); }
      else if (a == A_NET_STATE_DEMANDS_ATTENTION && act && c->app >= 0) { apps[c->app].bounce_t0 = now_ms(); anim_kick(); }
    }
    set_net_state(c);
  } else if (e->message_type == A_NET_MOVERESIZE && c->frame) {
    long dir = e->data.l[2];
    if (dir == 11) { if (drag.kind) drag_release(e->data.l[0], e->data.l[1]); return; }
    if (dir > 8) return;
    static const int emap[8] = {5, 4, 6, 2, 10, 8, 9, 1};
    drag.c = c; drag.px = e->data.l[0]; drag.py = e->data.l[1]; drag.start = (Rect){c->x, c->y, c->w, c->h}; drag.moved = 0;
    drag.kind = dir == 8 ? DRAG_MOVE : DRAG_RESIZE; drag.edges = dir == 8 ? 0 : emap[dir];
    XUngrabPointer(dpy, CurrentTime);
    XGrabPointer(dpy, c->frame, False, ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None, cur_arrow, CurrentTime);
  } else if (e->message_type == A_NET_MOVERESIZE_WINDOW) {
    long fl = e->data.l[0];
    if (fl & (1 << 8)) c->x = e->data.l[1]; if (fl & (1 << 9)) c->y = e->data.l[2];
    if (fl & (1 << 10)) c->w = e->data.l[3]; if (fl & (1 << 11)) c->h = e->data.l[4];
    apply_geom(c, 1);
  }
}

static int xerr_handler(Display *d, XErrorEvent *e) {
  (void)d; xerror = 1;
  if (e->error_code == BadAccess && e->request_code == X_ChangeWindowAttributes) { fprintf(stderr, "mshell: another window manager is running\n"); exit(2); }
  if (prof) LOG("X error %d req %d.%d res %lx\n", e->error_code, e->request_code, e->minor_code, e->resourceid);
  return 0;
}

static void ewmh_init(void) {
  wm_check = XCreateSimpleWindow(dpy, root, -10, -10, 1, 1, 0, 0, 0);
  XChangeProperty(dpy, wm_check, A_NET_CHECK, XA_WINDOW, 32, PropModeReplace, (unsigned char *)&wm_check, 1);
  XChangeProperty(dpy, wm_check, A_NET_WM_NAME, A_UTF8, 8, PropModeReplace, (unsigned char *)"mshell", 6);
  XChangeProperty(dpy, root, A_NET_CHECK, XA_WINDOW, 32, PropModeReplace, (unsigned char *)&wm_check, 1);
  Atom sup[] = {A_NET_SUPPORTED, A_NET_CHECK, A_NET_CLIENT_LIST, A_NET_CLIENT_LIST_STACKING, A_NET_ACTIVE, A_NET_CLOSE, A_NET_WM_NAME,
                A_NET_WM_STATE, A_NET_STATE_MAXV, A_NET_STATE_MAXH, A_NET_STATE_FS, A_NET_STATE_HIDDEN, A_NET_STATE_ABOVE, A_NET_STATE_MODAL,
                A_NET_STATE_DEMANDS_ATTENTION, A_NET_WM_TYPE, A_NET_TYPE_NORMAL, A_NET_TYPE_DIALOG, A_NET_TYPE_UTILITY, A_NET_TYPE_SPLASH,
                A_NET_TYPE_DOCK, A_NET_TYPE_DESKTOP, A_NET_TYPE_NOTIFICATION, A_NET_WORKAREA, A_NET_FRAME_EXTENTS, A_NET_REQ_FRAME_EXTENTS,
                A_NET_NUMBER_OF_DESKTOPS, A_NET_CURRENT_DESKTOP, A_NET_MOVERESIZE, A_NET_MOVERESIZE_WINDOW, A_NET_STRUT, A_NET_STRUT_PARTIAL};
  XChangeProperty(dpy, root, A_NET_SUPPORTED, XA_ATOM, 32, PropModeReplace, (unsigned char *)sup, sizeof sup / sizeof sup[0]);
  long one = 1, zero = 0, geo[2] = {SW, SH}, vp[2] = {0, 0};
  XChangeProperty(dpy, root, A_NET_NUMBER_OF_DESKTOPS, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&one, 1);
  XChangeProperty(dpy, root, A_NET_CURRENT_DESKTOP, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)&zero, 1);
  XChangeProperty(dpy, root, A_NET_DESKTOP_GEOMETRY, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)geo, 2);
  XChangeProperty(dpy, root, A_NET_DESKTOP_VIEWPORT, XA_CARDINAL, 32, PropModeReplace, (unsigned char *)vp, 2);
}
static void wm_init(void) {
  XSetErrorHandler(xerr_handler);
  XSelectInput(dpy, root, SubstructureRedirectMask | SubstructureNotifyMask | PropertyChangeMask | ButtonPressMask | ButtonReleaseMask | FocusChangeMask);
  XSync(dpy, False);
  cur_arrow = XcursorLibraryLoadCursor(dpy, "left_ptr"); if (!cur_arrow) cur_arrow = XCreateFontCursor(dpy, XC_left_ptr);
  cur_ew = XcursorLibraryLoadCursor(dpy, "ew-resize"); if (!cur_ew) cur_ew = XCreateFontCursor(dpy, XC_sb_h_double_arrow);
  cur_ns = XcursorLibraryLoadCursor(dpy, "ns-resize"); if (!cur_ns) cur_ns = XCreateFontCursor(dpy, XC_sb_v_double_arrow);
  cur_nwse = XcursorLibraryLoadCursor(dpy, "nwse-resize"); if (!cur_nwse) cur_nwse = XCreateFontCursor(dpy, XC_bottom_right_corner);
  cur_nesw = XcursorLibraryLoadCursor(dpy, "nesw-resize"); if (!cur_nesw) cur_nesw = XCreateFontCursor(dpy, XC_bottom_left_corner);
  cur_move = XcursorLibraryLoadCursor(dpy, "fleur");
  XDefineCursor(dpy, root, cur_arrow);
  ewmh_init();
  XSetWindowAttributes sa; sa.override_redirect = True; sa.event_mask = KeyPressMask | KeyReleaseMask;
  key_sink = XCreateWindow(dpy, root, -10, -10, 1, 1, 0, 0, InputOnly, vis, CWOverrideRedirect | CWEventMask, &sa);
  XMapWindow(dpy, key_sink);
}
static void wm_adopt_existing(void) {
  Window r, p, *ch = 0; unsigned n = 0;
  if (XQueryTree(dpy, root, &r, &p, &ch, &n)) { for (unsigned i = 0; i < n; i++) manage(ch[i], 1); if (ch) XFree(ch); }
  focus_top();
}

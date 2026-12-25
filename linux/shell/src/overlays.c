/* overlays.c — Spotlight, Launchpad, Control Center, Mission Control, app switcher, on-screen keyboard,
 * lock screen, screenshot, HUD, actions and input routing */

static int anim_wanted;
static void anim_kick(void) { anim_wanted = 1; }
static Window front_window(void) { return focused ? focused->win : None; }

/* ------------------------------------------------------------------ synthetic keys (menus, OSK) */
static void fake_key(KeySym ks, int ctrl, int shift_hint) {
  KeyCode kc = XKeysymToKeycode(dpy, ks); if (!kc) return;
  int shift = 0;
  if (XkbKeycodeToKeysym(dpy, kc, 0, 0) != ks && XkbKeycodeToKeysym(dpy, kc, 0, 1) == ks) shift = 1;
  if (shift_hint) shift = 1;
  KeyCode kctl = XKeysymToKeycode(dpy, XK_Control_L), ksh = XKeysymToKeycode(dpy, XK_Shift_L);
  if (ctrl) XTestFakeKeyEvent(dpy, kctl, True, 0);
  if (shift) XTestFakeKeyEvent(dpy, ksh, True, 0);
  XTestFakeKeyEvent(dpy, kc, True, 0); XTestFakeKeyEvent(dpy, kc, False, 0);
  if (shift) XTestFakeKeyEvent(dpy, ksh, False, 0);
  if (ctrl) XTestFakeKeyEvent(dpy, kctl, False, 0);
  XFlush(dpy);
}
static void send_combo(const char *combo) { /* "ctrl+shift+z", "Return", "ctrl+q" */
  int ctrl = 0, shift = 0, alt = 0; KeySym ks = 0; char buf[64]; snprintf(buf, sizeof buf, "%s", combo);
  for (char *t = strtok(buf, "+"); t; t = strtok(0, "+")) {
    if (!strcasecmp(t, "ctrl") || !strcasecmp(t, "control")) ctrl = 1;
    else if (!strcasecmp(t, "shift")) shift = 1;
    else if (!strcasecmp(t, "alt")) alt = 1;
    else if (strlen(t) == 1) ks = (KeySym)(unsigned char)tolower(t[0]);
    else { ks = XStringToKeysym(t); if (!ks) { char cap[32]; snprintf(cap, sizeof cap, "%c%s", toupper(t[0]), t + 1); ks = XStringToKeysym(cap); } }
  }
  if (!ks) return;
  if (focused) XSetInputFocus(dpy, focused->win, RevertToPointerRoot, CurrentTime);
  KeyCode ka = XKeysymToKeycode(dpy, XK_Alt_L);
  if (alt) XTestFakeKeyEvent(dpy, ka, True, 0);
  fake_key(ks, ctrl, shift);
  if (alt) XTestFakeKeyEvent(dpy, ka, False, 0);
  XFlush(dpy);
}

/* ------------------------------------------------------------------ status menus */
static void build_status_menu(int kind) {
  char b[160];
  switch (kind) {
    case MB_WIFI:
      menu_add(MI_TOGGLE, "Wi-Fi", 0, "toggle:wifi"); menu.it[menu.n - 1].on = wifi_up && !airplane;
      menu_add(MI_SEP, 0, 0, 0);
      if (wifi_ssid[0]) { menu_add(MI_HEADER, "Known Network", 0, 0); menu_add(MI_CHECK, wifi_ssid, 0, "settings:wifi"); menu.it[menu.n - 1].on = 1; menu_add(MI_SEP, 0, 0, 0); }
      menu_add(MI_NORMAL, "Other Networks…", 0, "settings:wifi");
      menu_add(MI_NORMAL, "Wi-Fi Settings…", 0, "settings:wifi"); break;
    case MB_BT:
      menu_add(MI_TOGGLE, "Bluetooth", 0, "toggle:bluetooth"); menu.it[menu.n - 1].on = bt_on;
      menu_add(MI_SEP, 0, 0, 0); menu_add(MI_NORMAL, "Bluetooth Settings…", 0, "settings:bluetooth"); break;
    case MB_VOL:
      menu_add(MI_HEADER, "Sound", 0, 0); menu_add(MI_SLIDER, "", 0, "slider:volume"); menu.it[menu.n - 1].val = volume / 100.f;
      menu_add(MI_SEP, 0, 0, 0); menu_add(MI_NORMAL, "Sound Settings…", 0, "settings:sound"); break;
    case MB_BAT:
      menu_add(MI_HEADER, "Battery", 0, 0);
      snprintf(b, sizeof b, "%d%%  ·  %s", bat_pct < 0 ? 0 : bat_pct, bat_chg ? "Power Adapter" : "Battery");
      menu_add(MI_NORMAL, b, 0, 0); menu.it[menu.n - 1].disabled = 1;
      menu_add(MI_SEP, 0, 0, 0); menu_add(MI_NORMAL, "Battery Settings…", 0, "settings:battery"); break;
    case MB_CLOCK: {
      time_t t = time(0); struct tm tm; localtime_r(&t, &tm); strftime(b, sizeof b, "%A, %B %e", &tm);
      menu_add(MI_HEADER, b, 0, 0);
      if (!nnotif) { menu_add(MI_NORMAL, "No Notifications", 0, 0); menu.it[menu.n - 1].disabled = 1; }
      for (int i = 0; i < nnotif && i < 6; i++) { snprintf(b, sizeof b, "%s — %s", notifs[i].title, notifs[i].body); menu_add(MI_NORMAL, b, 0, 0); menu.it[menu.n - 1].disabled = 1; }
      menu_add(MI_SEP, 0, 0, 0); menu_add(MI_NORMAL, "Open Calendar", 0, "app:calendar"); menu_add(MI_NORMAL, "Date & Time Settings…", 0, "settings:datetime"); break; }
  }
}
static void menu_slider_set(int i, int x) {
  MenuItem *m = &menu.it[i]; float sx = menu.x + m->r.x + 8, sw = m->r.w - 16;
  m->val = clampf((x - sx) / sw, 0, 1);
  if (!strcmp(m->action, "slider:volume")) { set_volume((int)(m->val * 100 + .5f), 0); menubar_render(); }
  menu_render();
}

/* ------------------------------------------------------------------ Spotlight */
typedef struct { int kind; char title[128], sub[200], action[300]; int app; } SRes;
enum { R_APP, R_SET, R_FILE, R_CALC, R_WEB, R_HDR };
static struct { int open; char q[128]; SRes r[16]; int n, sel; int x, y, w, h; double t_open; } spot;
static Layer L_spot;
static char *fidx; static int fidx_n; static size_t fidx_len; static double fidx_t;
static void fidx_walk(const char *dir, int depth, size_t *cap) {
  if (depth > 4 || fidx_n > 4000) return;
  DIR *d = opendir(dir); if (!d) return;
  struct dirent *e;
  while ((e = readdir(d))) {
    if (e->d_name[0] == '.') continue;
    char p[512]; snprintf(p, sizeof p, "%s/%s", dir, e->d_name);
    size_t l = strlen(p) + 1;
    if (fidx_len + l > *cap) { *cap = (*cap + l) * 2; fidx = realloc(fidx, *cap); }
    memcpy(fidx + fidx_len, p, l); fidx_len += l; fidx_n++;
    if (e->d_type == DT_DIR && strcmp(e->d_name, "ui") && strcmp(e->d_name, "perf") && strcmp(e->d_name, "bt") && strcmp(e->d_name, "shell")) fidx_walk(p, depth + 1, cap);
  }
  closedir(d);
}
static void fidx_build(void) {
  if (fidx && now_ms() - fidx_t < 60000) return;
  free(fidx); fidx = 0; fidx_n = 0; fidx_len = 0; size_t cap = 0;
  fidx_walk("/root", 0, &cap); fidx_t = now_ms();
}
static const char *opener_for(const char *path) {
  struct stat st; if (!stat(path, &st) && S_ISDIR(st.st_mode)) return "/opt/apps/files/run";
  const char *e = strrchr(path, '.'); if (!e) return "/opt/apps/texteditor/run"; e++;
  if (!strcasecmp(e, "pdf")) return "/opt/apps/preview/run";
  if (!strcasecmp(e, "png") || !strcasecmp(e, "jpg") || !strcasecmp(e, "jpeg") || !strcasecmp(e, "gif") || !strcasecmp(e, "bmp")) return "/opt/apps/preview/run";
  if (!strcasecmp(e, "mp3") || !strcasecmp(e, "ogg") || !strcasecmp(e, "flac") || !strcasecmp(e, "wav")) return "/opt/apps/music/run";
  if (!strcasecmp(e, "html") || !strcasecmp(e, "htm")) return "/opt/apps/browser/run";
  return "/opt/apps/texteditor/run";
}
/* calculator: + - * / ^ % ( ) */
static const char *cp; static int cerr;
static double c_expr(void);
static void c_ws(void) { while (*cp == ' ') cp++; }
static double c_atom(void) {
  c_ws();
  if (*cp == '(') { cp++; double v = c_expr(); c_ws(); if (*cp == ')') cp++; else cerr = 1; return v; }
  if (*cp == '-') { cp++; return -c_atom(); }
  if (*cp == '+') { cp++; return c_atom(); }
  char *e; double v = strtod(cp, &e); if (e == cp) { cerr = 1; return 0; } cp = e; return v;
}
static double c_pow(void) { double v = c_atom(); c_ws(); if (*cp == '^') { cp++; v = pow(v, c_pow()); } return v; }
static double c_term(void) {
  double v = c_pow();
  for (;;) { c_ws(); if (*cp == '*' || *cp == 'x') { cp++; v *= c_pow(); } else if (*cp == '/') { cp++; double d = c_pow(); v = d != 0 ? v / d : NAN; } else if (*cp == '%') { cp++; v = fmod(v, c_pow()); } else return v; }
}
static double c_expr(void) { double v = c_term(); for (;;) { c_ws(); if (*cp == '+') { cp++; v += c_term(); } else if (*cp == '-') { cp++; v -= c_term(); } else return v; } }
static int calc(const char *s, double *out) {
  int digit = 0, op = 0; for (const char *p = s; *p; p++) { if (isdigit((unsigned char)*p)) digit = 1; if (strchr("+-*/^%x(", *p)) op = 1; if (isalpha((unsigned char)*p) && *p != 'x') return 0; }
  if (!digit || !op) return 0;
  cp = s; cerr = 0; double v = c_expr(); c_ws(); if (cerr || *cp) return 0; *out = v; return isfinite(v);
}
static int ci_find(const char *hay, const char *needle) { /* -1 none, else position */
  size_t n = strlen(needle); if (!n) return -1;
  for (const char *p = hay; *p; p++) if (!strncasecmp(p, needle, n)) return (int)(p - hay);
  return -1;
}
static void spot_add(int kind, const char *title, const char *sub, const char *action, int app) {
  if (spot.n >= 14) return;
  SRes *r = &spot.r[spot.n++]; r->kind = kind; r->app = app;
  snprintf(r->title, sizeof r->title, "%s", title); snprintf(r->sub, sizeof r->sub, "%s", sub ? sub : ""); snprintf(r->action, sizeof r->action, "%s", action ? action : "");
}
static void spot_search(void) {
  spot.n = 0; spot.sel = -1;
  const char *q = spot.q; if (!q[0]) return;
  double v;
  if (calc(q, &v)) { char t[64]; if (fabs(v - round(v)) < 1e-9 && fabs(v) < 1e15) snprintf(t, sizeof t, "= %.0f", v); else snprintf(t, sizeof t, "= %.10g", v); spot_add(R_HDR, "Calculator", 0, 0, -1); spot_add(R_CALC, t, q, "", -1); }
  int hdr = 0;
  for (int pass = 0; pass < 2; pass++) for (int i = 0; i < napps; i++) {
    if (apps[i].virt) continue;
    int p = ci_find(apps[i].name, q); if (p < 0) p = ci_find(apps[i].id, q);
    if (p < 0 || (pass == 0) != (p == 0)) continue;
    if (!hdr) { spot_add(R_HDR, "Applications", 0, 0, -1); hdr = 1; }
    char a[64]; snprintf(a, sizeof a, "app:%s", apps[i].id); spot_add(R_APP, apps[i].name, apps[i].cat, a, i);
  }
  static const char *panes[][3] = {{"Wi-Fi", "wifi", "network internet wireless"}, {"Bluetooth", "bluetooth", "devices"}, {"Display & Brightness", "display", "screen brightness dark light"},
                                   {"Sound", "sound", "volume audio speaker"}, {"Battery", "battery", "power charge"}, {"General", "general", "about storage update"},
                                   {"Date & Time", "datetime", "clock time zone"}, {"About This Tablet", "about", "version device system"}};
  hdr = 0;
  for (unsigned i = 0; i < sizeof panes / sizeof panes[0]; i++) {
    if (ci_find(panes[i][0], q) < 0 && ci_find(panes[i][2], q) < 0) continue;
    if (!hdr) { spot_add(R_HDR, "System Settings", 0, 0, -1); hdr = 1; }
    char a[64]; snprintf(a, sizeof a, "settings:%s", panes[i][1]); spot_add(R_SET, panes[i][0], "System Settings", a, app_by_id("settings"));
  }
  if (strlen(q) >= 2) {
    fidx_build(); hdr = 0; int nf = 0;
    for (const char *p = fidx; p && p < fidx + fidx_len && nf < 5; p += strlen(p) + 1) {
      const char *base = strrchr(p, '/'); base = base ? base + 1 : p;
      if (ci_find(base, q) < 0) continue;
      if (!hdr) { spot_add(R_HDR, "Documents", 0, 0, -1); hdr = 1; }
      char a[300]; snprintf(a, sizeof a, "open:%s", p); spot_add(R_FILE, base, p, a, -1); nf++;
    }
  }
  char a[300]; snprintf(a, sizeof a, "web:%s", q); spot_add(R_HDR, "Web", 0, 0, -1);
  char t[160]; snprintf(t, sizeof t, "Search the web for \xe2\x80\x9c%s\xe2\x80\x9d", q); spot_add(R_WEB, t, "DuckDuckGo", a, app_by_id("browser"));
  for (int i = 0; i < spot.n; i++) if (spot.r[i].kind != R_HDR) { spot.sel = i; break; }
}
#define SPOT_W 680
#define SPOT_P 40
static void spot_render(void) {
  int rows = 0, hdrs = 0; for (int i = 0; i < spot.n; i++) { if (spot.r[i].kind == R_HDR) hdrs++; else rows++; }
  int H = 56 + (spot.n ? 10 + rows * 42 + hdrs * 26 + 6 : 0), W = SPOT_W;
  spot.w = W; spot.h = H; spot.x = (SW - W) / 2; spot.y = osk_visible() ? MB_H + 30 : 150;
  Canvas c = cv_new(W + 2 * SPOT_P, H + 2 * SPOT_P);
  shadow_rr(&c, SPOT_P, SPOT_P + 6, W, H, 14, 12, .38f);
  fill_rr(&c, SPOT_P, SPOT_P, W, H, 14, dark ? 0x2A2A2D : 0xF2F2F4, .97f);
  stroke_rr(&c, SPOT_P, SPOT_P, W, H, 14, 1, dark ? 0xFFFFFF : 0x000000, dark ? .16f : .12f);
  u32 fg = dark ? 0xF2F2F7 : 0x1D1D1F, dim = dark ? 0x98989D : 0x8A8A8E;
  g_search(&c, SPOT_P + 30, SPOT_P + 28, 24, dim, 1);
  if (spot.n) fill_rr(&c, SPOT_P, SPOT_P + 56, W, 1, 0, dark ? 0xFFFFFF : 0x000000, .10f);
  int y = SPOT_P + 56 + 10;
  for (int i = 0; i < spot.n; i++) {
    SRes *r = &spot.r[i];
    if (r->kind == R_HDR) { y += 26; continue; }
    if (i == spot.sel) fill_rr(&c, SPOT_P + 8, y + 1, W - 16, 40, 8, 0x0A64D2, 1);
    int ix = SPOT_P + 18, iy = y + 5;
    if (r->kind == R_APP || (r->kind == R_SET && r->app >= 0) || (r->kind == R_WEB && r->app >= 0)) { u32 *ic = app_icon(&apps[r->app], 32); blit_pm(&c, ic, 32, 32, ix, iy, 1); }
    else if (r->kind == R_FILE) { fill_rr(&c, ix + 5, iy + 1, 22, 30, 3, 0xFFFFFF, 1); stroke_rr(&c, ix + 5, iy + 1, 22, 30, 3, 1, 0x000000, .25f); for (int k = 0; k < 4; k++) fill_rr(&c, ix + 9, iy + 9 + k * 5, 14, 1.5f, 0, 0x8A8A8E, .8f); }
    else if (r->kind == R_CALC) { fill_rr(&c, ix, iy, 32, 32, 8, 0xFF9F0A, 1); line_aa(&c, ix + 9, iy + 13, ix + 23, iy + 13, 2.5f, 0xFFFFFF, 1); line_aa(&c, ix + 9, iy + 19, ix + 23, iy + 19, 2.5f, 0xFFFFFF, 1); }
    y += 42;
  }
  layer_set(&L_spot, &c, spot.x - SPOT_P, spot.y - SPOT_P, 1); cv_free(&c);
  XftFont *fq = FNT(24, 80), *ft = FNT(15, 100), *fs = FNT(12, 80), *fh = FNT(12, 180);
  if (spot.q[0]) { text_at(L_spot.p.pm, 1, fq, SPOT_P + 52, SPOT_P + baseline_mid(fq, 28), fg, 1, spot.q);
    int cx = SPOT_P + 52 + text_w(fq, spot.q) + 2; XRenderColor cc = {0x0A0A, 0x8484, 0xFFFF, 0xFFFF}; XRenderFillRectangle(dpy, PictOpSrc, L_spot.p.pic, &cc, cx, SPOT_P + 14, 2, 28); }
  else { text_at(L_spot.p.pm, 1, fq, SPOT_P + 52, SPOT_P + baseline_mid(fq, 28), dim, 1, "Spotlight Search");
    XRenderColor cc = {0x0A0A, 0x8484, 0xFFFF, 0xFFFF}; XRenderFillRectangle(dpy, PictOpSrc, L_spot.p.pic, &cc, SPOT_P + 51, SPOT_P + 14, 2, 28); }
  y = SPOT_P + 56 + 10;
  for (int i = 0; i < spot.n; i++) {
    SRes *r = &spot.r[i];
    if (r->kind == R_HDR) { text_at(L_spot.p.pm, 1, fh, SPOT_P + 18, y + 18, dim, 1, r->title); y += 26; continue; }
    int hl = i == spot.sel; char t[200];
    ellipsize(ft, r->title, t, sizeof t, W - 300);
    text_at(L_spot.p.pm, 1, ft, SPOT_P + 62, y + (r->sub[0] ? 19 : 27), hl ? 0xFFFFFF : fg, 1, t);
    if (r->sub[0]) { ellipsize(fs, r->sub, t, sizeof t, W - 100); text_at(L_spot.p.pm, 1, fs, SPOT_P + 62, y + 35, hl ? 0xE5EEFF : dim, 1, t); }
    y += 42;
  }
}
static int spot_row_at(int x, int y) {
  if (x < spot.x || x >= spot.x + spot.w) return -1;
  int yy = spot.y + 56 + 10;
  for (int i = 0; i < spot.n; i++) { if (spot.r[i].kind == R_HDR) { yy += 26; continue; } if (y >= yy && y < yy + 42) return i; yy += 42; }
  return -1;
}
static void spot_open(int via_touch) {
  if (spot.open) return;
  close_overlays();
  spot.open = 1; spot.q[0] = 0; spot.n = 0; spot.sel = -1; spot.t_open = now_ms();
  if (via_touch) osk_show(1);
  spot_render(); L_spot.alpha = 1;
  XSetInputFocus(dpy, key_sink, RevertToPointerRoot, CurrentTime);
  update_input_windows();
}
static void spot_close(void) {
  if (!spot.open) return;
  spot.open = 0; layer_drop(&L_spot);
  focus(focused); update_input_windows();
}
static void run_action(const char *a);
static void spot_commit(void) {
  if (spot.sel < 0 || spot.sel >= spot.n) return;
  char a[300]; snprintf(a, sizeof a, "%s", spot.r[spot.sel].action);
  spot_close(); osk_show(0);
  if (a[0]) run_action(a);
}
static void spot_key(KeySym ks, const char *txt) {
  if (ks == XK_Escape) { spot_close(); osk_show(0); return; }
  if (ks == XK_Return || ks == XK_KP_Enter) { spot_commit(); return; }
  if (ks == XK_Down || ks == XK_Up) {
    int d = ks == XK_Down ? 1 : -1, i = spot.sel;
    for (int k = 0; k < spot.n; k++) { i += d; if (i < 0 || i >= spot.n) break; if (spot.r[i].kind != R_HDR) { spot.sel = i; break; } }
    spot_render(); return;
  }
  size_t l = strlen(spot.q);
  if (ks == XK_BackSpace) { if (l) { l--; while (l > 0 && (spot.q[l] & 0xC0) == 0x80) l--; spot.q[l] = 0; } }
  else if (txt && (unsigned char)txt[0] >= 0x20 && l + strlen(txt) < sizeof spot.q - 1) strcat(spot.q, txt);
  else return;
  spot_search(); spot_render();
}

/* ------------------------------------------------------------------ Launchpad */
static struct { int open, closing; double t0; char q[64]; int ids[96], n; int press; } lp;
static Layer L_lp;
#define LP_COLS 7
#define LP_CW 150
#define LP_CH 132
#define LP_IC 76
static int lp_x0(void) { return (SW - LP_COLS * LP_CW) / 2; }
static int lp_y0(void) { return 100; }
static Pic lp_icons[96]; /* LP_IC premultiplied icons on the server while Launchpad is open */
static void lp_render(void) {
  pic_alloc(&L_lp.p, SW, SH, 0); L_lp.x = 0; L_lp.y = 0; L_lp.w = SW; L_lp.h = SH; L_lp.argb = 0; L_lp.vis = 1;
  Picture d = L_lp.p.pic;
  XRenderComposite(dpy, PictOpSrc, wall_blur.pic, None, d, 0, 0, 0, 0, 0, 0, SW, SH);
  XRenderColor dim = {0, 0, 0, 0x2E00}; XRenderFillRectangle(dpy, PictOpOver, d, &dim, 0, 0, SW, SH);
  int pw = 240, px = (SW - pw) / 2, py = 44;
  { Canvas c = cv_new(pw, 30); fill_rr(&c, 0, 0, pw, 30, 8, 0xFFFFFF, .22f); stroke_rr(&c, 0, 0, pw, 30, 8, 1, 0xFFFFFF, .25f); g_search(&c, 18, 15, 15, 0xFFFFFF, .85f);
    Pic p = {0}; pic_from_canvas(&p, &c, 1); XRenderComposite(dpy, PictOpOver, p.pic, None, d, 0, 0, 0, 0, px, py, pw, 30); pic_free(&p); cv_free(&c); }
  lp.n = 0;
  for (int i = 0; i < napps; i++) { if (apps[i].virt) continue; if (lp.q[0] && ci_find(apps[i].name, lp.q) < 0) continue; lp.ids[lp.n++] = i; }
  for (int k = 0; k < lp.n && k < LP_COLS * 5; k++) {
    int col = k % LP_COLS, row = k / LP_COLS, x = lp_x0() + col * LP_CW + (LP_CW - LP_IC) / 2, y = lp_y0() + row * LP_CH, ai = lp.ids[k];
    if (!lp_icons[ai].pic) { Canvas c = {LP_IC, LP_IC, app_icon(&apps[ai], LP_IC)}; pic_from_canvas(&lp_icons[ai], &c, 1); }
    XRenderComposite(dpy, PictOpOver, lp_icons[ai].pic, k == lp.press ? alpha_mask(.55f) : None, d, 0, 0, 0, 0, x, y, LP_IC, LP_IC);
  }
  XftFont *f = FNT(13, 100), *fs = FNT(14, 80);
  text_at(L_lp.p.pm, 0, fs, px + 34, py + baseline_mid(fs, 15), 0xFFFFFF, lp.q[0] ? 1 : .7f, lp.q[0] ? lp.q : "Search");
  for (int k = 0; k < lp.n && k < LP_COLS * 5; k++) {
    int col = k % LP_COLS, row = k / LP_COLS; const char *n = apps[lp.ids[k]].name; char t[80]; ellipsize(f, n, t, sizeof t, LP_CW - 10);
    int tx = lp_x0() + col * LP_CW + (LP_CW - text_w(f, t)) / 2, ty = lp_y0() + row * LP_CH + LP_IC + 20;
    text_at(L_lp.p.pm, 0, f, tx, ty + 1, 0x000000, .45f, t); text_at(L_lp.p.pm, 0, f, tx, ty, 0xFFFFFF, 1, t);
  }
  layer_damage(&L_lp);
}
static void lp_free_icons(void) { for (int i = 0; i < 96; i++) pic_free(&lp_icons[i]); }
static int lp_hit(int x, int y) {
  for (int k = 0; k < lp.n && k < LP_COLS * 5; k++) {
    int col = k % LP_COLS, row = k / LP_COLS; Rect r = {lp_x0() + col * LP_CW + 20, lp_y0() + row * LP_CH - 6, LP_CW - 40, LP_IC + 30};
    if (r_hit(r, x, y)) return k;
  }
  return -1;
}
static void lp_open(void) {
  if (lp.open) return;
  close_overlays();
  lp.open = 1; lp.closing = 0; lp.q[0] = 0; lp.press = -1; lp.t0 = now_ms();
  lp_render(); L_lp.alpha = anim_speed > 0 ? 0 : 1;
  layer_hide(&L_bar);
  XSetInputFocus(dpy, key_sink, RevertToPointerRoot, CurrentTime);
  update_input_windows(); anim_kick();
}
static void lp_close(void) {
  if (!lp.open || lp.closing) return;
  lp.closing = 1; lp.t0 = now_ms(); anim_kick();
  if (anim_speed <= 0) lp.t0 -= 1000;
}
static void launchpad_toggle(void) { if (lp.open && !lp.closing) lp_close(); else lp_open(); }
static int lp_tick(double now) {
  if (!lp.open) return 0;
  double t = (now - lp.t0) / (lp.closing ? 140.0 : 190.0);
  float a = lp.closing ? 1 - ease_out((float)t) : ease_out((float)t);
  if (fabsf(a - L_lp.alpha) > .001f) { L_lp.alpha = clampf(a, 0, 1); layer_damage(&L_lp); }
  if (lp.closing && t >= 1) { lp.open = 0; layer_drop(&L_lp); lp_free_icons(); L_bar.vis = menubar_visible(); layer_damage(&L_bar); focus(focused); update_input_windows(); return 0; }
  return t < 1;
}

/* ------------------------------------------------------------------ Control Center */
static struct { int open; int x, y, w, h; int drag; int press; } cc;
static Layer L_cc;
#define CC_W 320
#define CC_H 386
#define CC_P 34
enum { CCH_NONE, CCH_WIFI, CCH_BT, CCH_AIR, CCH_DARK, CCH_KBD, CCH_BRIGHT, CCH_VOL, CCH_SHOT, CCH_LOCK, CCH_POWER, CCH_WIFI_LABEL, CCH_BT_LABEL };
static Rect cc_rects[16]; static int cc_kinds[16]; static int ncc;
static void cc_tile(Canvas *c, float x, float y, float w, float h) {
  fill_rr(c, CC_P + x, CC_P + y, w, h, 12, dark ? 0x3A3A3E : 0xFFFFFF, dark ? .85f : .78f);
}
static void cc_circle(Canvas *c, float cx, float cy, int on, int kind) {
  fill_circle(c, CC_P + cx, CC_P + cy, 15, on ? 0x0A84FF : (dark ? 0x5A5A5E : 0xDCDCE0), 1);
  u32 g = on ? 0xFFFFFF : (dark ? 0xFFFFFF : 0x1D1D1F); float X = CC_P + cx, Y = CC_P + cy;
  switch (kind) {
    case CCH_WIFI: g_wifi(c, X, Y + 6, 13, 3, g, 1); break;
    case CCH_BT: g_bt(c, X, Y, 16, g, 1); break;
    case CCH_AIR: g_plane(c, X, Y, 18, g, 1); break;
    case CCH_DARK: g_moon(c, X, Y, 20, g, 1); break;
    case CCH_KBD: g_keyboard(c, X, Y, 18, g, 1); break;
    case CCH_SHOT: g_camera(c, X, Y, 18, g, 1); break;
    case CCH_LOCK: g_lock(c, X, Y, 17, g, 1); break;
    case CCH_POWER: ring(c, X, Y + 1, 5.5f, 1.8f, g, 1); line_aa(c, X, Y - 7, X, Y, 1.8f, g, 1); break;
  }
}
static void cc_add(int kind, float x, float y, float w, float h) { if (ncc < 16) { cc_rects[ncc] = (Rect){(int)x, (int)y, (int)w, (int)h}; cc_kinds[ncc++] = kind; } }
static void cc_render(void) {
  int W = CC_W + 2 * CC_P, H = CC_H + 2 * CC_P;
  Canvas c = cv_new(W, H);
  shadow_rr(&c, CC_P, CC_P + 5, CC_W, CC_H, 16, 10, .34f);
  fill_rr(&c, CC_P, CC_P, CC_W, CC_H, 16, dark ? 0x232326 : 0xE9E9EE, .97f);
  stroke_rr(&c, CC_P, CC_P, CC_W, CC_H, 16, 1, dark ? 0xFFFFFF : 0x000000, dark ? .15f : .10f);
  ncc = 0;
  cc_tile(&c, 10, 10, 145, 150);
  cc_circle(&c, 30, 34, wifi_up && !airplane, CCH_WIFI); cc_add(CCH_WIFI, 10, 14, 42, 44); cc_add(CCH_WIFI_LABEL, 52, 14, 100, 44);
  cc_circle(&c, 30, 84, bt_on, CCH_BT); cc_add(CCH_BT, 10, 64, 42, 44); cc_add(CCH_BT_LABEL, 52, 64, 100, 44);
  cc_circle(&c, 30, 134, airplane, CCH_AIR); cc_add(CCH_AIR, 10, 114, 145, 44);
  cc_tile(&c, 165, 10, 145, 70); cc_circle(&c, 189, 45, dark, CCH_DARK); cc_add(CCH_DARK, 165, 10, 145, 70);
  cc_tile(&c, 165, 90, 145, 70); cc_circle(&c, 189, 125, osk_visible(), CCH_KBD); cc_add(CCH_KBD, 165, 90, 145, 70);
  /* sliders */
  for (int s = 0; s < 2; s++) {
    float ty = 170 + s * 72; cc_tile(&c, 10, ty, 300, 62);
    float v = s == 0 ? (float)bright / bright_max : volume / 100.f, sx = 22, sy = ty + 32, sw = 276;
    fill_rr(&c, CC_P + sx, CC_P + sy, sw, 22, 11, dark ? 0x58585C : 0xDCDCE0, 1);
    float fw = fmaxf(22, sw * v); fill_rr(&c, CC_P + sx, CC_P + sy, fw, 22, 11, 0xFFFFFF, 1);
    stroke_rr(&c, CC_P + sx, CC_P + sy, sw, 22, 11, 1, 0x000000, .10f);
    fill_circle(&c, CC_P + sx + fw - 11, CC_P + sy + 11, 10, 0xFFFFFF, 1); ring(&c, CC_P + sx + fw - 11, CC_P + sy + 11, 10, 1, 0x000000, .18f);
    if (s == 0) g_sun(&c, CC_P + sx + 11, CC_P + sy + 11, 14, 0x6E6E73, 1); else g_speaker(&c, CC_P + sx + 12, CC_P + sy + 11, 14, volume, 0x6E6E73, 1);
    cc_add(s == 0 ? CCH_BRIGHT : CCH_VOL, sx - 6, sy - 10, sw + 12, 42);
  }
  /* bottom buttons */
  int kinds[3] = {CCH_SHOT, CCH_LOCK, CCH_POWER};
  for (int i = 0; i < 3; i++) { float tx = 10 + i * 102; cc_tile(&c, tx, 314, 96, 62); cc_circle(&c, tx + 48, 336, 0, kinds[i]); cc_add(kinds[i], tx, 314, 96, 62); }
  cc.w = CC_W; cc.h = CC_H; cc.x = SW - CC_W - 8; cc.y = MB_H + 6;
  layer_set(&L_cc, &c, cc.x - CC_P, cc.y - CC_P, 1); cv_free(&c);
  u32 fg = dark ? 0xF2F2F7 : 0x1D1D1F, dim = dark ? 0x98989D : 0x6E6E73;
  XftFont *ft = FNT(13, 180), *fs = FNT(12, 80); Drawable d = L_cc.p.pm; int P = CC_P;
  text_at(d, 1, ft, P + 52, P + 30, fg, 1, "Wi-Fi"); text_at(d, 1, fs, P + 52, P + 46, dim, 1, airplane ? "Off" : wifi_up ? (wifi_ssid[0] ? wifi_ssid : "On") : "Off");
  text_at(d, 1, ft, P + 52, P + 80, fg, 1, "Bluetooth"); text_at(d, 1, fs, P + 52, P + 96, dim, 1, bt_on ? "On" : "Off");
  text_at(d, 1, ft, P + 52, P + 130, fg, 1, "Airplane"); text_at(d, 1, fs, P + 52, P + 146, dim, 1, airplane ? "On" : "Off");
  text_at(d, 1, ft, P + 210, P + 41, fg, 1, "Dark Mode"); text_at(d, 1, fs, P + 210, P + 57, dim, 1, dark ? "On" : "Off");
  text_at(d, 1, ft, P + 210, P + 121, fg, 1, "Keyboard"); text_at(d, 1, fs, P + 210, P + 137, dim, 1, osk_visible() ? "Shown" : "Hidden");
  text_at(d, 1, ft, P + 22, P + 192, fg, 1, "Display"); text_at(d, 1, ft, P + 22, P + 264, fg, 1, "Sound");
  const char *bl[3] = {"Screenshot", "Lock Screen", "Power"};
  for (int i = 0; i < 3; i++) { int tw = text_w(fs, bl[i]); text_at(d, 1, fs, P + 10 + i * 102 + (96 - tw) / 2, P + 366, fg, 1, bl[i]); }
}
static void cc_open(void) { if (cc.open) return; close_overlays(); cc.open = 1; cc.drag = 0; sys_poll(1); cc_render(); mb_open_item = -1; update_input_windows(); }
static void cc_close(void) { if (!cc.open) return; cc.open = 0; layer_drop(&L_cc); update_input_windows(); }
static int cc_hit(int x, int y) { for (int i = 0; i < ncc; i++) { Rect r = cc_rects[i]; r.x += cc.x; r.y += cc.y; if (r_hit(r, x, y)) return cc_kinds[i]; } return CCH_NONE; }
static void set_dark(int on);
static void take_screenshot(int window_only);
static void lock_screen(void);
static void cc_slider(int kind, int x) {
  float v = clampf((x - (cc.x + 22)) / 276.f, 0, 1);
  if (kind == CCH_BRIGHT) set_brightness((int)(6 + v * (bright_max - 6)));
  else { set_volume((int)(v * 100 + .5f), 0); menubar_render(); }
  cc_render();
}
static void cc_action(int k) {
  switch (k) {
    case CCH_WIFI: { int on = !(wifi_up && !airplane); hook_toggle("wifi", on); if (on && airplane) { airplane = 0; write_str(UI "/state/airplane", "0\n"); } wifi_up = on; break; }
    case CCH_BT: bt_on = !bt_on; hook_toggle("bluetooth", bt_on); break;
    case CCH_AIR: airplane = !airplane; hook_toggle("airplane", airplane); if (airplane) { wifi_up = 0; bt_on = 0; } break;
    case CCH_DARK: set_dark(!dark); break;
    case CCH_KBD: osk_show(!osk_visible()); break;
    case CCH_SHOT: cc_close(); take_screenshot(0); return;
    case CCH_LOCK: cc_close(); lock_screen(); return;
    case CCH_POWER: cc_close(); spawn("/opt/apps/power/run"); return;
    case CCH_WIFI_LABEL: cc_close(); spawn("/opt/apps/settings/run wifi"); return;
    case CCH_BT_LABEL: cc_close(); spawn("/opt/apps/settings/run bluetooth"); return;
    default: return;
  }
  menubar_render(); if (cc.open) cc_render();
}

/* ------------------------------------------------------------------ Mission Control */
typedef struct { CW *w; Client *c; Rect from, to; Pic label; } McSlot;
static struct { int active, closing; double t0; McSlot s[32]; int n; int hover; Client *pick; float k; } mc;
static void mc_layout(void) {
  mc.n = 0;
  for (int i = 0; i < nstack && mc.n < 32; i++) {
    CW *w = stack[i]; Client *c = w->c;
    if (!c || c->frame != w->id || c->minimized || !w->mapped || !w->has_content) continue;
    mc.s[mc.n].w = w; mc.s[mc.n].c = c; mc.s[mc.n].from = vis_rect(c); mc.n++;
  }
  if (!mc.n) return;
  /* grid: pick the column count that gives the largest thumbnails */
  Rect area = {40, 70, SW - 80, dock_top() - 70 - 40};
  int best_cols = 1; float best = 0;
  for (int cols = 1; cols <= mc.n; cols++) {
    int rows = (mc.n + cols - 1) / cols; float cw = (float)area.w / cols, ch = (float)area.h / rows, sc = 1e9f;
    for (int i = 0; i < mc.n; i++) { Rect f = mc.s[i].from; float s = fminf((cw - 40) / f.w, (ch - 60) / f.h); if (s < sc) sc = s; }
    if (sc > .8f) sc = .8f;
    if (sc > best) { best = sc; best_cols = cols; }
  }
  int cols = best_cols, rows = (mc.n + cols - 1) / cols; float cw = (float)area.w / cols, ch = (float)area.h / rows;
  /* order slots by their current position (reading order) so windows move the shortest way */
  for (int i = 0; i < mc.n; i++) for (int j = i + 1; j < mc.n; j++) {
    Rect a = mc.s[i].from, b = mc.s[j].from;
    if ((b.y + b.h / 2) / 200 < (a.y + a.h / 2) / 200 || ((b.y + b.h / 2) / 200 == (a.y + a.h / 2) / 200 && b.x < a.x)) { McSlot t = mc.s[i]; mc.s[i] = mc.s[j]; mc.s[j] = t; }
  }
  for (int i = 0; i < mc.n; i++) {
    int col = i % cols, row = i / cols, inrow = row == rows - 1 ? mc.n - row * cols : cols;
    float rowoff = (cols - inrow) * cw / 2;
    Rect f = mc.s[i].from; float s = fminf(fminf((cw - 40) / f.w, (ch - 60) / f.h), .8f);
    int w = (int)(f.w * s), h = (int)(f.h * s);
    mc.s[i].to = (Rect){(int)(area.x + rowoff + col * cw + (cw - w) / 2), (int)(area.y + row * ch + (ch - 40 - h) / 2), w, h};
  }
}
static void mc_labels(void) {
  XftFont *f = FNT(13, 180);
  for (int i = 0; i < mc.n; i++) {
    Client *c = mc.s[i].c; char t[120]; ellipsize(f, c->title[0] ? c->title : (c->app >= 0 ? apps[c->app].name : "Window"), t, sizeof t, 220);
    int tw = text_w(f, t), W = tw + 54, H = 34;
    Canvas cv = cv_new(W, H);
    fill_rr(&cv, 0, 0, W, H, 10, 0x1C1C1E, .72f);
    if (c->app >= 0) { u32 *ic = app_icon(&apps[c->app], 26); blit_pm(&cv, ic, 26, 26, 6, 4, 1); }
    pic_from_canvas(&mc.s[i].label, &cv, 1); cv_free(&cv);
    text_at(mc.s[i].label.pm, 1, f, 40, baseline_mid(f, H / 2), 0xFFFFFF, 1, t);
  }
}
static void mc_open(void) {
  if (mc.active) return;
  close_overlays();
  mc_layout();
  mc.active = 1; mc.closing = 0; mc.t0 = now_ms(); mc.hover = -1; mc.pick = 0; mc.k = 0;
  mc_labels();
  XSetInputFocus(dpy, key_sink, RevertToPointerRoot, CurrentTime);
  update_input_windows(); damage_all(); anim_kick();
}
static void mc_close(Client *pick) {
  if (!mc.active || mc.closing) return;
  mc.closing = 1; mc.pick = pick; mc.t0 = now_ms();
  if (pick) { for (int i = 0; i < mc.n; i++) if (mc.s[i].c == pick) { /* the picked window ends on top */ } raise_client(pick); }
  damage_all(); anim_kick();
}
static void mc_toggle(void) { if (mc.active && !mc.closing) mc_close(0); else mc_open(); }
static int mc_tick(double now) {
  if (!mc.active) return 0;
  double t = (now - mc.t0) / (anim_speed > 0 ? 300.0 : 1.0);
  float k = ease_io((float)clampf((float)t, 0, 1));
  mc.k = mc.closing ? 1 - k : k;
  damage_all();
  if (mc.closing && t >= 1) {
    mc.active = 0;
    for (int i = 0; i < mc.n; i++) pic_free(&mc.s[i].label);
    Client *p = mc.pick; mc.pick = 0;
    if (p && client_of(p->win)) activate(p); else focus(focused);
    update_input_windows(); damage_all(); return 0;
  }
  return t < 1;
}
static int mc_slot_at(int x, int y) { for (int i = mc.n - 1; i >= 0; i--) { Rect r = mc.s[i].to; r.y -= 4; r.h += 44; if (r_hit(r, x, y)) return i; } return -1; }
static int mc_paint(XserverRegion region) {
  if (!mc.active) return 0;
  (void)region;
  XFixesSetPictureClipRegion(dpy, back_pic, 0, 0, region);
  float k = mc.k;
  XRenderComposite(dpy, PictOpSrc, wall.pic, None, back_pic, 0, 0, 0, 0, 0, 0, SW, SH);
  if (k > .01f) XRenderComposite(dpy, PictOpOver, wall_mc.pic, k < .99f ? alpha_mask(k) : None, back_pic, 0, 0, 0, 0, 0, 0, SW, SH);
  int still = !mc.closing && k >= .999f;
  for (int i = 0; i < mc.n; i++) {
    McSlot *s = &mc.s[i]; if (!s->c || !client_of(s->c->win)) continue;
    CW *w = s->c->cw; if (!w) continue;
    Rect r = {(int)(s->from.x + (s->to.x - s->from.x) * k), (int)(s->from.y + (s->to.y - s->from.y) * k), (int)(s->from.w + (s->to.w - s->from.w) * k), (int)(s->from.h + (s->to.h - s->from.h) * k)};
    Picture p = cw_picture(w); if (!p) continue;
    if (k > .02f) { /* soft shadow under thumbnails */ paint_shadow(w, r, back_pic); }
    paint_scaled(w, p, w->w - 2 * cw_srcoff(w), w->h - 2 * cw_srcoff(w), cw_srcoff(w), r, 1, still);
    if (still && i == mc.hover) {
      XRenderColor hc = {0x0A0A, 0x8484, 0xFFFF, 0xFFFF};
      XRenderFillRectangle(dpy, PictOpSrc, back_pic, &hc, r.x - 4, r.y - 4, r.w + 8, 3); XRenderFillRectangle(dpy, PictOpSrc, back_pic, &hc, r.x - 4, r.y + r.h + 1, r.w + 8, 3);
      XRenderFillRectangle(dpy, PictOpSrc, back_pic, &hc, r.x - 4, r.y - 1, 3, r.h + 2); XRenderFillRectangle(dpy, PictOpSrc, back_pic, &hc, r.x + r.w + 1, r.y - 1, 3, r.h + 2);
    }
    if (k > .9f && s->label.pic) XRenderComposite(dpy, PictOpOver, s->label.pic, k < .99f ? alpha_mask((k - .9f) * 10) : None, back_pic, 0, 0, 0, 0, r.x + (r.w - s->label.w) / 2, r.y + r.h + 10, s->label.w, s->label.h);
  }
  if (!mc.n && k > .5f) { XftFont *f = FNT(16, 100); (void)f; }
  return 1;
}

/* ------------------------------------------------------------------ app switcher (Ctrl+Tab) */
static int mru_apps[64], nmru_apps;
static struct { int open; int ids[32], n, sel; int x, y, w, h; } sw;
static Layer L_sw;
static void mru_touch_app(int a) {
  if (a < 0) return;
  int k = 0; for (int i = 0; i < nmru_apps; i++) if (mru_apps[i] != a) mru_apps[k++] = mru_apps[i];
  nmru_apps = mini(k, 63); memmove(mru_apps + 1, mru_apps, nmru_apps * sizeof(int)); mru_apps[0] = a; nmru_apps++;
}
#define SW_IC 84
#define SW_CELL 108
static void sw_render(void) {
  int P = 34, W = sw.n * SW_CELL + 2 * 16, H = SW_CELL + 2 * 16 + 22;
  Canvas c = cv_new(W + 2 * P, H + 2 * P);
  shadow_rr(&c, P, P + 5, W, H, 18, 10, .35f);
  fill_rr(&c, P, P, W, H, 18, dark ? 0x2A2A2D : 0xECECEF, .94f);
  stroke_rr(&c, P, P, W, H, 18, 1, dark ? 0xFFFFFF : 0x000000, .12f);
  for (int i = 0; i < sw.n; i++) {
    int x = P + 16 + i * SW_CELL, y = P + 16;
    if (i == sw.sel) fill_rr(&c, x, y, SW_CELL, SW_CELL, 14, dark ? 0xFFFFFF : 0x000000, dark ? .16f : .12f);
    u32 *ic = app_icon(&apps[sw.ids[i]], SW_IC); blit_pm(&c, ic, SW_IC, SW_IC, x + (SW_CELL - SW_IC) / 2, y + (SW_CELL - SW_IC) / 2, 1);
  }
  sw.w = W; sw.h = H; sw.x = (SW - W) / 2; sw.y = (SH - H) / 2 - 40;
  layer_set(&L_sw, &c, sw.x - P, sw.y - P, 1); cv_free(&c);
  if (sw.sel >= 0) { XftFont *f = FNT(13, 100); const char *n = apps[sw.ids[sw.sel]].name; int tw = text_w(f, n);
    text_at(L_sw.p.pm, 1, f, P + 16 + sw.sel * SW_CELL + (SW_CELL - tw) / 2, P + 16 + SW_CELL + 17, dark ? 0xF2F2F7 : 0x1D1D1F, 1, n); }
}
static int sw_kbd_grabbed;
static void sw_open(int dir) {
  sw.n = 0;
  for (int i = 0; i < nmru_apps && sw.n < 12; i++) if (app_running(mru_apps[i])) sw.ids[sw.n++] = mru_apps[i];
  for (int i = 0; i < napps && sw.n < 12; i++) if (app_running(i)) { int have = 0; for (int k = 0; k < sw.n; k++) if (sw.ids[k] == i) have = 1; if (!have) sw.ids[sw.n++] = i; }
  if (!sw.n) return;
  close_overlays();
  sw.open = 1; sw.sel = sw.n > 1 ? (dir > 0 ? 1 : sw.n - 1) : 0;
  sw_render();
  sw_kbd_grabbed = XGrabKeyboard(dpy, key_sink, True, GrabModeAsync, GrabModeAsync, CurrentTime) == GrabSuccess;
  update_input_windows();
}
static void sw_close(int commit) {
  if (!sw.open) return;
  sw.open = 0; layer_drop(&L_sw);
  if (sw_kbd_grabbed) XUngrabKeyboard(dpy, CurrentTime); sw_kbd_grabbed = 0;
  update_input_windows();
  if (commit && sw.sel >= 0) app_activate(sw.ids[sw.sel]); else focus(focused);
}
static void sw_step(int d) { if (!sw.open) return; sw.sel = (sw.sel + d + sw.n) % sw.n; sw_render(); }

/* ------------------------------------------------------------------ on-screen keyboard */
#define OSK_H 256
typedef struct { const char *lab, *alt; KeySym ks; float w; int special; Rect r; } OKey;
enum { OK_CHAR, OK_BS, OK_RET, OK_SHIFT, OK_NUM, OK_SYM, OK_SPACE, OK_LEFT, OK_RIGHT, OK_HIDE, OK_CTRL, OK_TAB, OK_ESC };
static struct { int on, shown; double t0; int layer, shift, caps, ctrl; float y; OKey keys[48]; int nk; int press; double press_t, rep_t; int moved_win; Client *moved; int dy; } osk;
static Layer L_osk, L_okpop;
static int osk_visible(void) { return osk.on; }
static void osk_build(void) {
  static const char *L0[3] = {"qwertyuiop", "asdfghjkl", "zxcvbnm,."}, *L1[3] = {"1234567890", "-/:;()$&@\"", ".,?!'_=+*"}, *L2[3] = {"[]{}#%^*+=", "_\\|~<>`'\"", ".,?!'@$&;"};
  const char **L = osk.layer == 0 ? L0 : osk.layer == 1 ? L1 : L2;
  osk.nk = 0;
  float u = (SW - 24) / 11.0f, kh = 52, gap = 8, y = 10;
  /* row 0 */
  float x = 12;
  for (const char *p = L[0]; *p; p++) { OKey *k = &osk.keys[osk.nk++]; memset(k, 0, sizeof *k); static char s[48][2]; s[osk.nk][0] = *p; s[osk.nk][1] = 0; k->lab = s[osk.nk]; k->ks = (unsigned char)*p; k->w = 1; k->r = (Rect){(int)x, (int)y, (int)(u - gap), (int)kh}; x += u; }
  { OKey *k = &osk.keys[osk.nk++]; memset(k, 0, sizeof *k); k->lab = "\xe2\x8c\xab"; k->special = OK_BS; k->ks = XK_BackSpace; k->r = (Rect){(int)x, (int)y, (int)(SW - 12 - x), (int)kh}; }
  y += kh + gap; x = 12 + u * .5f;
  for (const char *p = L[1]; *p; p++) { OKey *k = &osk.keys[osk.nk++]; memset(k, 0, sizeof *k); static char s2[48][2]; s2[osk.nk][0] = *p; s2[osk.nk][1] = 0; k->lab = s2[osk.nk]; k->ks = (unsigned char)*p; k->r = (Rect){(int)x, (int)y, (int)(u - gap), (int)kh}; x += u; }
  { OKey *k = &osk.keys[osk.nk++]; memset(k, 0, sizeof *k); k->lab = "return"; k->special = OK_RET; k->ks = XK_Return; k->r = (Rect){(int)x, (int)y, (int)(SW - 12 - x), (int)kh}; }
  y += kh + gap; x = 12;
  { OKey *k = &osk.keys[osk.nk++]; memset(k, 0, sizeof *k); k->lab = osk.layer == 0 ? "\xe2\x87\xa7" : osk.layer == 1 ? "#+=" : "123"; k->special = osk.layer == 0 ? OK_SHIFT : OK_SYM; k->r = (Rect){(int)x, (int)y, (int)(u * 1.5f - gap), (int)kh}; x += u * 1.5f; }
  for (const char *p = L[2]; *p; p++) { OKey *k = &osk.keys[osk.nk++]; memset(k, 0, sizeof *k); static char s3[48][2]; s3[osk.nk][0] = *p; s3[osk.nk][1] = 0; k->lab = s3[osk.nk]; k->ks = (unsigned char)*p; k->r = (Rect){(int)x, (int)y, (int)(u - gap), (int)kh}; x += u; }
  { OKey *k = &osk.keys[osk.nk++]; memset(k, 0, sizeof *k); k->lab = osk.layer == 0 ? "\xe2\x87\xa7" : "tab"; k->special = osk.layer == 0 ? OK_SHIFT : OK_TAB; k->ks = XK_Tab; k->r = (Rect){(int)x, (int)y, (int)(SW - 12 - x), (int)kh}; }
  y += kh + gap; x = 12;
  struct { const char *l; int sp; float w; KeySym ks; } bot[] = {{"ctrl", OK_CTRL, 1.25f, 0}, {osk.layer == 0 ? "123" : "ABC", OK_NUM, 1.25f, 0}, {"esc", OK_ESC, 1, XK_Escape}, {"", OK_SPACE, 4.5f, XK_space},
    {"\xe2\x86\x90", OK_LEFT, 1, XK_Left}, {"\xe2\x86\x92", OK_RIGHT, 1, XK_Right}, {"\xe2\x8c\xa8\xef\xb8\x8e", OK_HIDE, 1, 0}};
  float tot = 0; for (unsigned i = 0; i < sizeof bot / sizeof bot[0]; i++) tot += bot[i].w;
  float uu = (SW - 24) / tot;
  for (unsigned i = 0; i < sizeof bot / sizeof bot[0]; i++) { OKey *k = &osk.keys[osk.nk++]; memset(k, 0, sizeof *k); k->lab = bot[i].l; k->special = bot[i].sp; k->ks = bot[i].ks; k->r = (Rect){(int)x, (int)y, (int)(uu * bot[i].w - gap), (int)kh}; x += uu * bot[i].w; }
}
static void osk_render(void) {
  osk_build();
  Canvas c = cv_new(SW, OSK_H);
  cv_clear(&c, dark ? 0xFF2B2B2E : 0xFFD3D5DB);
  for (int x = 0; x < SW; x++) c.px[x] = dark ? 0xFF3A3A3D : 0xFFBCBEC4;
  for (int i = 0; i < osk.nk; i++) {
    OKey *k = &osk.keys[i]; int spec = k->special && k->special != OK_SPACE;
    u32 kc = dark ? (spec ? 0x4A4A4E : 0x6A6A6E) : (spec ? 0xAEB2BB : 0xFFFFFF);
    if ((k->special == OK_SHIFT && (osk.shift || osk.caps)) || (k->special == OK_CTRL && osk.ctrl)) kc = dark ? 0xE5E5EA : 0xFFFFFF;
    fill_rr(&c, k->r.x, k->r.y + 1.5f, k->r.w, k->r.h, 7, 0x000000, .28f);
    fill_rr(&c, k->r.x, k->r.y, k->r.w, k->r.h, 7, kc, 1);
    if (k->special == OK_SHIFT && osk.caps) fill_rr(&c, k->r.x + k->r.w / 2 - 8, k->r.y + k->r.h - 9, 16, 3, 1.5f, 0x1D1D1F, 1);
    if (k->special == OK_HIDE) { u32 g = dark ? 0xFFFFFF : 0x1D1D1F; g_keyboard(&c, k->r.x + k->r.w / 2.f, k->r.y + k->r.h / 2.f - 5, 26, g, 1); g_chevron(&c, k->r.x + k->r.w / 2.f, k->r.y + k->r.h / 2.f + 13, 10, 1, g, 1); }
  }
  int was = L_osk.vis; float y = L_osk.vis ? L_osk.y : SH;
  layer_set(&L_osk, &c, 0, (int)y, 0); L_osk.vis = was || osk.on; cv_free(&c);
  XftFont *f = FNT(22, 80), *fs = FNT(15, 100);
  for (int i = 0; i < osk.nk; i++) {
    OKey *k = &osk.keys[i]; const char *lab = k->lab; char up[8];
    if (!k->special && osk.layer == 0 && (osk.shift || osk.caps) && lab[0] >= 'a' && lab[0] <= 'z') { up[0] = lab[0] - 32; up[1] = 0; lab = up; }
    XftFont *ff = (!k->special && strlen(lab) == 1) || k->special == OK_BS || k->special == OK_SHIFT || k->special == OK_LEFT || k->special == OK_RIGHT ? f : fs;
    int tw = text_w(ff, lab);
    u32 col = dark ? 0xFFFFFF : 0x1D1D1F;
    if (k->special == OK_SHIFT && (osk.shift || osk.caps) && dark) col = 0x1D1D1F;
    if (k->special == OK_HIDE) continue;
    text_at(L_osk.p.pm, 0, ff, k->r.x + (k->r.w - tw) / 2, k->r.y + baseline_mid(ff, k->r.h / 2), col, 1, lab);
  }
}
static int osk_top(void) { return SH - OSK_H; }
static void osk_avoid(int on) { /* slide the focused window up so its lower part stays above the keyboard */
  if (on) {
    Client *c = focused; if (!c || !c->frame || c->fullscreen) return;
    int bottom = c->y + c->h, lim = osk_top() - 8;
    if (bottom <= lim) return;
    int dy = mini(bottom - lim, (c->y - c->tb) - workarea.y);
    if (dy <= 0) return;
    c->y -= dy; c->osk_dy += dy; osk.moved = c; apply_geom(c, 0);
  } else if (osk.moved && client_of(osk.moved->win)) {
    Client *c = osk.moved; c->y += c->osk_dy; c->osk_dy = 0; osk.moved = 0; apply_geom(c, 0);
  }
}
static void osk_show(int on) {
  if (on == osk.on) return;
  osk.on = on; osk.t0 = now_ms(); osk.press = -1;
  if (on) { osk.layer = 0; osk.shift = 0; osk.ctrl = 0; osk_render(); L_osk.y = SH; L_osk.vis = 1; osk_avoid(1); }
  else osk_avoid(0);
  if (anim_speed <= 0) osk.t0 -= 1000;
  update_input_windows(); menubar_render(); if (cc.open) cc_render(); if (spot.open) spot_render();
  anim_kick();
}
static int osk_tick(double now) {
  if (!L_osk.vis) return 0;
  double t = (now - osk.t0) / 200.0;
  float k = osk.on ? ease_out((float)t) : 1 - ease_out((float)t);
  int y = (int)(SH - OSK_H * k);
  if (y != L_osk.y) { layer_damage(&L_osk); L_osk.y = y; layer_damage(&L_osk); if (osk_in) XMoveWindow(dpy, osk_in, 0, mini(y, SH - 1)); }
  if (!osk.on && t >= 1) { layer_drop(&L_osk); return 0; }
  /* key repeat for backspace / arrows */
  if (osk.press >= 0 && (osk.keys[osk.press].special == OK_BS || osk.keys[osk.press].special == OK_LEFT || osk.keys[osk.press].special == OK_RIGHT) && now - osk.press_t > 420 && now - osk.rep_t > 70) {
    osk.rep_t = now; fake_key(osk.keys[osk.press].ks, 0, 0); return 1;
  }
  return t < 1 || osk.press >= 0;
}
static int osk_key_at(int x, int y) {
  int ly = y - L_osk.y;
  for (int i = 0; i < osk.nk; i++) { Rect r = osk.keys[i].r; r.x -= 4; r.y -= 4; r.w += 8; r.h += 8; if (r_hit(r, x, ly)) return i; }
  return -1;
}
static void osk_pop(int i) {
  if (i < 0) { layer_drop(&L_okpop); return; }
  OKey *k = &osk.keys[i]; Canvas c = cv_new(k->r.w, k->r.h);
  fill_rr(&c, 0, 0, k->r.w, k->r.h, 7, dark ? 0xFFFFFF : 0x000000, dark ? .25f : .18f);
  layer_set(&L_okpop, &c, k->r.x, L_osk.y + k->r.y, 1); cv_free(&c);
}
static void osk_press(int x, int y) { int i = osk_key_at(x, y); osk.press = i; osk.press_t = osk.rep_t = now_ms(); osk_pop(i); if (i >= 0) anim_kick(); }
static void osk_release(int x, int y) {
  int i = osk.press; osk.press = -1; osk_pop(-1);
  if (i < 0) return;
  int j = osk_key_at(x, y); if (j != i && j >= 0) i = j;
  OKey *k = &osk.keys[i];
  int rerender = 0;
  switch (k->special) {
    case OK_SHIFT: { static double last; double n = now_ms(); if (osk.caps) { osk.caps = 0; osk.shift = 0; } else if (n - last < 350) { osk.caps = 1; osk.shift = 0; } else osk.shift = !osk.shift; last = n; rerender = 1; break; }
    case OK_NUM: osk.layer = osk.layer == 0 ? 1 : 0; osk.shift = 0; rerender = 1; break;
    case OK_SYM: osk.layer = osk.layer == 1 ? 2 : 1; rerender = 1; break;
    case OK_CTRL: osk.ctrl = !osk.ctrl; rerender = 1; break;
    case OK_HIDE: osk_show(0); return;
    default: {
      KeySym ks = k->ks; int sh = 0;
      if (!k->special && osk.layer == 0 && (osk.shift || osk.caps) && ks >= 'a' && ks <= 'z') { ks = ks - 'a' + 'A'; sh = 1; }
      if (spot.open) { char t[2] = {(char)ks, 0}; spot_key(ks, k->special == OK_SPACE ? " " : k->special ? 0 : t); }
      else if (lp.open && !lp.closing) {
        size_t l = strlen(lp.q);
        if (ks == XK_BackSpace) { if (l) lp.q[l - 1] = 0; } else if (ks == XK_Return && lp.n) { /* launch first */ }
        else if (ks >= 0x20 && ks < 0x7f && l < sizeof lp.q - 1) { lp.q[l] = (char)ks; lp.q[l + 1] = 0; }
        lp_render();
      } else fake_key(ks, osk.ctrl, sh);
      if (osk.shift && !k->special) { osk.shift = 0; rerender = 1; }
      if (osk.ctrl && k->special != OK_CTRL) { osk.ctrl = 0; rerender = 1; }
    }
  }
  if (rerender) osk_render();
}

/* ------------------------------------------------------------------ lock screen */
static struct { int on, leaving; double t0; int yoff; } lk;
static Layer L_lock;
static void lock_render(void) {
  pic_alloc(&L_lock.p, SW, SH, 0); L_lock.x = 0; L_lock.w = SW; L_lock.h = SH; L_lock.argb = 0; L_lock.vis = 1;
  Picture d = L_lock.p.pic;
  XRenderComposite(dpy, PictOpSrc, wall_blur.pic, None, d, 0, 0, 0, 0, 0, 0, SW, SH);
  XRenderColor dim = {0, 0, 0, 0x3800}; XRenderFillRectangle(dpy, PictOpOver, d, &dim, 0, 0, SW, SH);
  int ay = SH - 250;
  { Canvas c = cv_new(240, 160); fill_circle(&c, 120, 46, 44, 0xFFFFFF, .30f); ring(&c, 120, 46, 44, 1.5f, 0xFFFFFF, .5f); fill_rr(&c, 10, 46 + 92, 220, 34 - 14, 10, 0xFFFFFF, 0);
    fill_rr(&c, 10, 126, 220, 34, 17, 0xFFFFFF, .20f);
    Pic p = {0}; pic_from_canvas(&p, &c, 1); XRenderComposite(dpy, PictOpOver, p.pic, None, d, 0, 0, 0, 0, SW / 2 - 120, ay - 46, 240, 160); pic_free(&p); cv_free(&c); }
  time_t t = time(0); struct tm tm; localtime_r(&t, &tm);
  char tb[16], db[64]; if (clock24) strftime(tb, sizeof tb, "%H:%M", &tm); else snprintf(tb, sizeof tb, "%d:%02d", (tm.tm_hour + 11) % 12 + 1, tm.tm_min);
  strftime(db, sizeof db, "%A, %B %e", &tm);
  XftFont *fbig = FNT(96, 180), *fd = FNT(22, 100), *fn = FNT(17, 180), *fh = FNT(14, 100);
  int tw = text_w(fbig, tb); text_at(L_lock.p.pm, 0, fbig, (SW - tw) / 2, 200, 0xFFFFFF, .95f, tb);
  tw = text_w(fd, db); text_at(L_lock.p.pm, 0, fd, (SW - tw) / 2, 88, 0xFFFFFF, .9f, db);
  char user[64]; read_str(UI "/state/device_name", user, sizeof user); if (!user[0]) snprintf(user, sizeof user, "Tablet");
  char ini[2] = {(char)toupper((unsigned char)user[0]), 0};
  tw = text_w(FNT(40, 180), ini); text_at(L_lock.p.pm, 0, FNT(40, 180), (SW - tw) / 2, ay + 15, 0xFFFFFF, 1, ini);
  tw = text_w(fn, user); text_at(L_lock.p.pm, 0, fn, (SW - tw) / 2, ay + 74, 0xFFFFFF, 1, user);
  const char *h = "Tap or press any key to unlock"; tw = text_w(fh, h); text_at(L_lock.p.pm, 0, fh, (SW - tw) / 2, ay + 114, 0xFFFFFF, .9f, h);
  layer_damage(&L_lock);
}
static void lock_screen(void) {
  if (lk.on) return;
  close_overlays(); osk_show(0);
  lk.on = 1; lk.leaving = 0; lk.yoff = 0; L_lock.y = 0; lock_render(); L_lock.alpha = 1;
  XSetInputFocus(dpy, key_sink, RevertToPointerRoot, CurrentTime);
  update_input_windows();
}
static void unlock_screen(void) { if (!lk.on || lk.leaving) return; lk.leaving = 1; lk.t0 = now_ms(); if (anim_speed <= 0) lk.t0 -= 1000; anim_kick(); }
static int lock_tick(double now) {
  if (!lk.on || !lk.leaving) return 0;
  double t = (now - lk.t0) / 260.0; float k = ease_io((float)t);
  int y = -(int)(SH * k); if (y != L_lock.y) { layer_damage(&L_lock); L_lock.y = y; L_lock.alpha = 1 - k * .6f; layer_damage(&L_lock); }
  if (t >= 1) { lk.on = 0; layer_drop(&L_lock); L_lock.y = 0; focus(focused); update_input_windows(); damage_all(); return 0; }
  return 1;
}

/* ------------------------------------------------------------------ HUD (hardware volume/brightness keys) */
static Layer L_hud; static double hud_until;
static void hud_show(int kind, int pct) {
  int S = 200, P = 34; Canvas c = cv_new(S + 2 * P, S + 2 * P);
  shadow_rr(&c, P, P + 4, S, S, 22, 10, .3f);
  fill_rr(&c, P, P, S, S, 22, dark ? 0x2A2A2D : 0xE9E9EC, .94f);
  u32 g = dark ? 0xF2F2F7 : 0x3A3A3C;
  if (kind == 0) g_speaker(&c, P + S / 2.f, P + 84, 90, pct, g, 1); else g_sun(&c, P + S / 2.f, P + 84, 90, g, 1);
  for (int i = 0; i < 16; i++) { float x = P + 24 + i * 9.6f; fill_rr(&c, x, P + 160, 7, 8, 1.5f, g, i < (pct * 16 + 50) / 100 ? 1 : .18f); }
  layer_set(&L_hud, &c, (SW - S) / 2 - P, SH - S - 150 - P, 1); cv_free(&c); L_hud.alpha = 1;
  hud_until = now_ms() + 1300; anim_kick();
}
static int hud_tick(double now) {
  if (!L_hud.vis) return 0;
  if (now > hud_until) { float a = 1 - (float)((now - hud_until) / 250.0); if (a <= 0) { layer_drop(&L_hud); return 0; } L_hud.alpha = a; layer_damage(&L_hud); }
  return 1;
}

/* ------------------------------------------------------------------ screenshot */
static double flash_t0; static int flash_on;
static void take_screenshot(int window_only) {
  dirty = 1; paint(); XSync(dpy, False);
  Rect r = {0, 0, SW, SH};
  if (window_only && focused && focused->frame) { r = vis_rect(focused); r.x = maxi(r.x, 0); r.y = maxi(r.y, 0); r.w = mini(r.w, SW - r.x); r.h = mini(r.h, SH - r.y); }
  XImage *im = XGetImage(dpy, root, r.x, r.y, r.w, r.h, AllPlanes, ZPixmap);
  if (!im) return;
  u32 *px = malloc((size_t)r.w * r.h * 4);
  for (int y = 0; y < r.h; y++) for (int x = 0; x < r.w; x++) {
    unsigned long p = XGetPixel(im, x, y); int R = (p >> 11) & 31, G = (p >> 5) & 63, B = p & 31;
    px[y * r.w + x] = RGBA((R << 3) | (R >> 2), (G << 2) | (G >> 4), (B << 3) | (B >> 2), 255);
  }
  XDestroyImage(im);
  mkdir("/root/Pictures", 0755);
  time_t t = time(0); struct tm tm; localtime_r(&t, &tm);
  char name[128], path[256]; strftime(name, sizeof name, "Screenshot %Y-%m-%d at %H.%M.%S.png", &tm);
  snprintf(path, sizeof path, "/root/Pictures/%s", name);
  Imlib_Image img = imlib_create_image_using_data(r.w, r.h, px);
  imlib_context_set_image(img); imlib_image_set_format("png"); imlib_save_image(path); imlib_free_image();
  free(px);
  flash_on = 1; flash_t0 = now_ms(); anim_kick(); damage_all();
  notify_app("Screenshot", name, app_by_id("screenshot") >= 0 ? app_by_id("screenshot") : -1);
}
static int flash_tick(double now) {
  if (!flash_on) return 0;
  damage_rect(0, 0, SW, SH);
  if (now - flash_t0 > 260) { flash_on = 0; return 0; }
  return 1;
}

/* ------------------------------------------------------------------ appearance */
static void set_dark(int on) {
  dark = on; write_str(UI "/state/appearance", on ? "dark\n" : "light\n");
  for (int i = 0; i < nclients; i++) frame_draw(clients[i]);
  load_assets(); dock_bg_build(); dock_relayout(); menubar_render(); damage_all();
}

/* ------------------------------------------------------------------ actions */
static void empty_trash(void) { spawn("rm -rf /root/.Trash/* /root/.Trash/.[!.]* 2>/dev/null"); trash_full = 0; dock_relayout(); notify("Trash", "The Trash was emptied."); }
static void app_open_or_activate(int ai, const char *arg) {
  if (ai < 0) return;
  if (!arg && app_running(ai)) app_activate(ai); else { app_spawn(ai, arg); dock_relayout(); anim_kick(); }
}
static void run_action(const char *a) {
  LOG("action %s\n", a);
  if (!strncmp(a, "key:", 4)) send_combo(a + 4);
  else if (!strncmp(a, "exec:", 5)) spawn(a + 5);
  else if (!strncmp(a, "app:", 4)) app_open_or_activate(app_by_id(a + 4), 0);
  else if (!strncmp(a, "settings:", 9)) { char cmd[128]; snprintf(cmd, sizeof cmd, "%s", a + 9); app_open_or_activate(app_by_id("settings"), cmd); }
  else if (!strncmp(a, "open:", 5)) { char cmd[600]; snprintf(cmd, sizeof cmd, "%s '%s'", opener_for(a + 5), a + 5); spawn(cmd); }
  else if (!strncmp(a, "web:", 4)) {
    char q[400] = ""; int n = 0; for (const char *p = a + 4; *p && n < 380; p++) { if (isalnum((unsigned char)*p)) q[n++] = *p; else if (*p == ' ') q[n++] = '+'; else n += snprintf(q + n, sizeof q - n, "%%%02X", (unsigned char)*p); } q[n] = 0;
    char arg[500]; snprintf(arg, sizeof arg, "'https://html.duckduckgo.com/html/?q=%s'", q); app_open_or_activate(app_by_id("browser"), arg);
  }
  else if (!strncmp(a, "win:", 4)) { Window w = (Window)strtoul(a + 4, 0, 16); Client *c = client_of(w); if (c) activate(c); }
  else if (!strncmp(a, "toggle:", 7)) {
    char nm[32]; int on = 0; if (sscanf(a + 7, "%31[^:]:%d", nm, &on) == 2) {
      if (!strcmp(nm, "dock_autohide")) { set_dock_autohide(on); return; }
      hook_toggle(nm, on); if (!strcmp(nm, "wifi")) wifi_up = on; if (!strcmp(nm, "bluetooth")) bt_on = on; menubar_render();
    }
  }
  else if (!strncmp(a, "dock:", 5)) {
    int ai = menu.ctx_app; if (ai < 0) return;
    if (!strcmp(a + 5, "open")) app_open_or_activate(ai, 0);
    else if (!strcmp(a + 5, "quit")) app_quit(ai);
    else if (!strcmp(a + 5, "hide")) app_hide(ai);
    else if (!strcmp(a + 5, "pin") && npins < 24) { snprintf(dock_pins[npins++], 48, "%s", apps[ai].id); dock_save_pins(); dock_relayout(); }
    else if (!strcmp(a + 5, "unpin")) { int k = 0; for (int i = 0; i < npins; i++) if (strcmp(dock_pins[i], apps[ai].id)) memmove(dock_pins[k++], dock_pins[i], 48); npins = k; dock_save_pins(); dock_relayout(); }
  }
  else if (!strncmp(a, "wm:", 3)) {
    const char *w = a + 3;
    if (!strcmp(w, "quit")) { if (front_app >= 0) app_quit(front_app); }
    else if (!strcmp(w, "hide")) { if (front_app >= 0) app_hide(front_app); }
    else if (!strcmp(w, "front")) { if (front_app >= 0) app_activate(front_app); }
    else if (!focused) return;
    else if (!strcmp(w, "minimize")) client_minimize(focused);
    else if (!strcmp(w, "maximize") || !strcmp(w, "zoom")) client_zoom(focused, 1);
    else if (!strcmp(w, "close")) client_close(focused);
    else if (!strcmp(w, "fullscreen")) client_set_fullscreen(focused, !focused->fullscreen);
  }
  else if (!strncmp(a, "shell:", 6)) {
    const char *s = a + 6;
    if (!strcmp(s, "mc")) mc_toggle();
    else if (!strcmp(s, "launchpad")) launchpad_toggle();
    else if (!strcmp(s, "spotlight")) spot_open(1);
    else if (!strcmp(s, "cc")) cc_open();
    else if (!strcmp(s, "osk")) osk_show(!osk.on);
    else if (!strcmp(s, "lock")) lock_screen();
    else if (!strcmp(s, "screenshot")) take_screenshot(0);
    else if (!strcmp(s, "emptytrash")) empty_trash();
    else if (!strcmp(s, "newfolder")) { mkdir("/root/Desktop", 0755); char p[128]; for (int i = 0; i < 100; i++) { snprintf(p, sizeof p, i ? "/root/Desktop/untitled folder %d" : "/root/Desktop/untitled folder", i + 1); if (!mkdir(p, 0755)) break; } notify("Finder", "New folder created on the Desktop"); }
    else if (!strcmp(s, "dark")) set_dark(1);
    else if (!strcmp(s, "light")) set_dark(0);
    else if (!strcmp(s, "dock_autohide")) set_dock_autohide(!dock_autohide);
    else if (!strcmp(s, "about") || !strcmp(s, "help")) {
      char p[200]; snprintf(p, sizeof p, "/opt/apps/%s/README", front_app >= 0 ? apps[front_app].id : "settings");
      if (!strcmp(s, "about") && front_app >= 0) { char b[200]; snprintf(b, sizeof b, "%s — part of TabletOS", apps[front_app].name); notify_app(apps[front_app].name, b, front_app); }
      else if (!access(p, R_OK)) { char cmd[300]; snprintf(cmd, sizeof cmd, "/opt/apps/texteditor/run '%s'", p); spawn(cmd); }
    }
    else if (!strcmp(s, "shortcuts")) notify("Keyboard Shortcuts", "Ctrl+Space Spotlight · Ctrl+Tab apps · Ctrl+Up Mission Control · Ctrl+Q/W/M");
    else if (!strcmp(s, "sleep")) { extern void sleep_display(int); sleep_display(1); }
    else if (!strcmp(s, "restartshell")) { LOG("restart requested\n"); exit(0); }
  }
}

/* ------------------------------------------------------------------ overlays bookkeeping */
static int mc_is_active(void) { return mc.active; }
static int overlay_open(void) { return menu.open || spot.open || cc.open || lp.open || mc.active || sw.open || lk.on; }
static void close_overlays(void) {
  if (menu.open) menu_close();
  if (spot.open) spot_close();
  if (cc.open) cc_close();
  if (sw.open) sw_close(0);
  if (lp.open && !lp.closing) lp_close();
  if (mc.active && !mc.closing) mc_close(0);
}
static void update_input_windows(void) {
  if (!bar_in) return;
  int fs = fullscreen_front();
  nshell_inputs = 0;
  if (osk.on) { XMoveResizeWindow(dpy, osk_in, 0, mini(L_osk.vis ? L_osk.y : SH - OSK_H, SH - 1), SW, OSK_H); XMapWindow(dpy, osk_in); shell_inputs[nshell_inputs++] = osk_in; }
  else XUnmapWindow(dpy, osk_in);
  if (overlay_open()) { XMapWindow(dpy, modal_in); shell_inputs[nshell_inputs++] = modal_in; } else XUnmapWindow(dpy, modal_in);
  if (notif_showing) { XMapWindow(dpy, notif_in); shell_inputs[nshell_inputs++] = notif_in; } else XUnmapWindow(dpy, notif_in);
  if (!fs) { XMapWindow(dpy, bar_in); XMapWindow(dpy, dock_in); shell_inputs[nshell_inputs++] = bar_in; shell_inputs[nshell_inputs++] = dock_in; }
  else { XUnmapWindow(dpy, bar_in); XUnmapWindow(dpy, dock_in); }
  restack();
}
static void shell_frontmost_changed(void) {
  int a = focused ? focused->app : -1;
  if (focused) mru_touch_app(a);
  int vis = menubar_visible();
  if (a != front_app || L_bar.vis != vis) { front_app = a; if (menu.open && menu.from_bar) menu_close(); menubar_render(); }
  if (L_bar.vis != vis && !lp.open) { L_bar.vis = vis; layer_damage(&L_bar); }
  dock_vis_t = now_ms();
  dock_damage();
  anim_kick();
  update_input_windows();
}

/* ------------------------------------------------------------------ painting hooks */
static void shell_paint_under(XserverRegion clip) { (void)clip; }
static void shell_paint_over(XserverRegion clip) {
  (void)clip;
  if (lp.open) layer_paint(&L_lp);
  if (!lk.on || lk.leaving) dock_paint();
  if (!lp.open && !mc.active && L_bar.vis) layer_paint(&L_bar);
  else if (mc.active && mc.k < .5f && L_bar.vis) { L_bar.alpha = 1 - mc.k * 2; layer_paint(&L_bar); L_bar.alpha = 1; }
  layer_paint(&L_notif);
  layer_paint(&L_menu); layer_paint(&L_cc); layer_paint(&L_spot); layer_paint(&L_sw); layer_paint(&L_hud);
  layer_paint(&L_osk); layer_paint(&L_okpop);
  if (lk.on) layer_paint(&L_lock);
  if (flash_on) { float a = .7f * (1 - (float)((now_ms() - flash_t0) / 260.0)); if (a > 0) { XRenderColor wc = {(unsigned short)(a * 65535), (unsigned short)(a * 65535), (unsigned short)(a * 65535), (unsigned short)(a * 65535)}; XRenderFillRectangle(dpy, PictOpOver, back_pic, &wc, 0, 0, SW, SH); } }
}
static int dock_mag_tick(double now) {
  float target = dock_px >= 0 ? 1 : 0;
  if (fabsf(dock_mag_k - target) < .001f) { dock_mag_k = target; return dock_bouncing() ? (dock_damage(), 1) : 0; }
  float step = (float)((now - dock_mag_t) / 140.0); dock_mag_t = now;
  if (step <= 0) step = .1f;
  if (anim_speed <= 0) step = 1;
  dock_mag_k = target > dock_mag_k ? fminf(target, dock_mag_k + step) : fmaxf(target, dock_mag_k - step);
  dock_damage(); return 1;
}
static int dock_vis_tick(double now) {
  if (dock_peek && dock_peek_until > 0 && now >= dock_peek_until && dock_press < 0 && !(menu.open && !menu.from_bar)) {
    dock_peek = 0; dock_peek_until = 0; dock_vis_t = now;
  }
  float target = dock_want_visible() ? 1.f : 0.f;
  if (fabsf(dock_vis_k - target) < .001f) {
    dock_vis_k = target;
    int want_strip = dock_autohide && target < 0.5f;
    if (dock_in_strip != want_strip) dock_update_input();
    return 0;
  }
  float step = (float)((now - dock_vis_t) / 160.0); dock_vis_t = now;
  if (step <= 0 || step > 0.35f) step = .12f;
  if (anim_speed <= 0) step = 1.f;
  dock_vis_k = target > dock_vis_k ? fminf(target, dock_vis_k + step) : fmaxf(target, dock_vis_k - step);
  dock_update_input();
  dock_damage();
  return 1;
}
/* returns 1 while any shell animation is running */
static int shell_anims_tick(double now) {
  int busy = 0;
  busy |= notif_tick(now); busy |= lp_tick(now); busy |= mc_tick(now); busy |= osk_tick(now);
  busy |= lock_tick(now); busy |= hud_tick(now); busy |= flash_tick(now); busy |= dock_mag_tick(now); busy |= dock_vis_tick(now);
  if (dock_bouncing()) { dock_damage(); busy = 1; }
  return busy;
}

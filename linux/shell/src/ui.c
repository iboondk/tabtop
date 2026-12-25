/* ui.c — menu bar, status items, drop-down menus, dock, notifications, system state */

/* ------------------------------------------------------------------ system state */
static int bat_pct = -1, bat_chg, wifi_up, wifi_level, bright = 89, bright_max = 255, volume = 60, bt_on, airplane;
static char wifi_ssid[40];
static const char *sysp(const char *rel) { static char b[256]; snprintf(b, sizeof b, "/sys/%s", rel); if (access(b, F_OK)) snprintf(b, sizeof b, "/proc/1/root/sys/%s", rel); return b; }
static int read_int(const char *path, int def) { FILE *f = fopen(path, "r"); if (!f) return def; int v = def; if (fscanf(f, "%d", &v) != 1) v = def; fclose(f); return v; }
static void read_str(const char *path, char *out, int n) { out[0] = 0; FILE *f = fopen(path, "r"); if (!f) return; if (fgets(out, n, f)) out[strcspn(out, "\n")] = 0; fclose(f); }
static void write_str(const char *path, const char *s) { FILE *f = fopen(path, "w"); if (f) { fputs(s, f); fclose(f); } }
static int wifi_sock = -1;
static void wifi_poll(void) {
  char st[32]; read_str(sysp("class/net/wlan0/operstate"), st, sizeof st);
  wifi_up = !strcmp(st, "up"); wifi_level = 0; wifi_ssid[0] = 0;
  if (!wifi_up) { /* wext drivers often report "unknown" while associated: ask the driver */ if (strcmp(st, "unknown") && strcmp(st, "dormant")) return; }
  if (wifi_sock < 0) wifi_sock = socket(AF_INET, SOCK_DGRAM, 0);
  if (wifi_sock >= 0) { /* SSID straight from the driver (wext ioctl, no fork) */
    struct iwreq wr; memset(&wr, 0, sizeof wr); snprintf(wr.ifr_name, IFNAMSIZ, "wlan0");
    char ess[IW_ESSID_MAX_SIZE + 2] = {0}; wr.u.essid.pointer = ess; wr.u.essid.length = IW_ESSID_MAX_SIZE + 1;
    if (ioctl(wifi_sock, SIOCGIWESSID, &wr) == 0 && ess[0]) { snprintf(wifi_ssid, sizeof wifi_ssid, "%s", ess); wifi_up = 1; }
  }
  FILE *f = fopen("/proc/net/wireless", "r");
  if (f) { char l[256]; while (fgets(l, sizeof l, f)) { char *p = strstr(l, "wlan0:"); if (p) { int stt; float q; if (sscanf(p + 6, "%x %f", &stt, &q) == 2) wifi_level = q >= 50 ? 3 : q >= 30 ? 2 : q > 0 ? 1 : (wifi_up ? 1 : 0); } } fclose(f); }
  if (wifi_up && !wifi_level) wifi_level = 2;
}
static int sys_poll(int full) {
  int ob = bat_pct, oc = bat_chg, ow = wifi_up, ol = wifi_level, ov = volume, obt = bt_on, oa = airplane; char os[40]; snprintf(os, sizeof os, "%s", wifi_ssid);
  bat_pct = read_int(sysp("class/power_supply/battery/capacity"), -1);
  char st[32]; read_str(sysp("class/power_supply/battery/status"), st, sizeof st); bat_chg = !strcmp(st, "Charging") || !strcmp(st, "Full");
  wifi_poll();
  volume = read_int(UI "/state/volume", volume);
  bt_on = read_int(UI "/state/bluetooth", bt_on);
  airplane = read_int(UI "/state/airplane", airplane);
  if (full) { bright = read_int(sysp("class/leds/lcd-backlight/brightness"), bright); bright_max = read_int(sysp("class/leds/lcd-backlight/max_brightness"), 255); }
  if (ob >= 0 && bat_pct >= 0 && !bat_chg) { if ((ob > 20 && bat_pct <= 20) || (ob > 10 && bat_pct <= 10)) { char b[80]; snprintf(b, sizeof b, "%d%% remaining. Connect the charger.", bat_pct); notify("Low Battery", b); } }
  if (ob >= 0 && bat_chg && !oc) notify("Charging", "The battery is charging.");
  if (ow != wifi_up && os[0] != 0 && !wifi_up) notify("Wi-Fi", "Disconnected");
  else if (ow != wifi_up && wifi_up && wifi_ssid[0]) { char b[80]; snprintf(b, sizeof b, "Connected to %s", wifi_ssid); notify("Wi-Fi", b); }
  return ob != bat_pct || oc != bat_chg || ow != wifi_up || ol != wifi_level || ov != volume || obt != bt_on || oa != airplane || strcmp(os, wifi_ssid);
}
static void set_brightness(int v) {
  v = clampi(v, 6, bright_max); bright = v;
  char b[16]; snprintf(b, sizeof b, "%d\n", v); write_str(sysp("class/leds/lcd-backlight/brightness"), b);
  write_str(UI "/state/brightness", b);
}
static double vol_last_set; static int vol_pending = -1;
static void set_volume(int v, int force) {
  volume = clampi(v, 0, 100);
  double now = now_ms();
  if (!force && now - vol_last_set < 120) { vol_pending = volume; return; }
  vol_last_set = now; vol_pending = -1;
  char cmd[96]; snprintf(cmd, sizeof cmd, UI "/hooks/volume set %d", volume); spawn(cmd);
}
static void hook_toggle(const char *name, int on) {
  char cmd[128]; snprintf(cmd, sizeof cmd, UI "/hooks/%s %s", name, on ? "on" : "off"); spawn(cmd);
  char p[128]; snprintf(p, sizeof p, UI "/state/%s", name); write_str(p, on ? "1\n" : "0\n");
}

/* ------------------------------------------------------------------ input windows */
static Window bar_in, dock_in, modal_in, notif_in, osk_in;
static Window mk_input(int x, int y, int w, int h, long mask) {
  XSetWindowAttributes sa; sa.override_redirect = True; sa.event_mask = mask; sa.cursor = cur_arrow;
  return XCreateWindow(dpy, root, x, y, maxi(w, 1), maxi(h, 1), 0, 0, InputOnly, vis, CWOverrideRedirect | CWEventMask | CWCursor, &sa);
}
#define IN_MASK (ButtonPressMask | ButtonReleaseMask | PointerMotionMask | EnterWindowMask | LeaveWindowMask | KeyPressMask | KeyReleaseMask)

/* ------------------------------------------------------------------ layers */
typedef struct { Pic p; int x, y, w, h, vis, argb; float alpha; } Layer;
static void layer_damage(Layer *L) { if (L->w > 0) damage_rect(L->x, L->y, L->w, L->h); }
static void layer_paint(Layer *L) {
  if (!L->vis || !L->p.pic || L->alpha <= 0.01f) return;
  XRenderComposite(dpy, (L->argb || L->alpha < .99f) ? PictOpOver : PictOpSrc, L->p.pic, L->alpha < .99f ? alpha_mask(L->alpha) : None, back_pic,
                   0, 0, 0, 0, L->x, L->y, L->w, L->h);
}
static void layer_set(Layer *L, Canvas *c, int x, int y, int argb) {
  if (L->vis) layer_damage(L);
  pic_from_canvas(&L->p, c, argb); L->x = x; L->y = y; L->w = c->w; L->h = c->h; L->argb = argb; L->vis = 1; if (L->alpha <= 0) L->alpha = 1;
  layer_damage(L);
}
static void layer_hide(Layer *L) { if (L->vis) { layer_damage(L); L->vis = 0; } }
static void layer_drop(Layer *L) { layer_hide(L); pic_free(&L->p); }

/* ------------------------------------------------------------------ menu bar */
enum { MB_NONE, MB_LOGO, MB_APP, MB_MENU, MB_KBD, MB_BT, MB_VOL, MB_WIFI, MB_BAT, MB_SPOT, MB_CC, MB_CLOCK };
typedef struct { Rect r; int kind, idx; } MbItem;
static MbItem mb_items[40]; static int nmb;
static Layer L_bar;
static int mb_open_item = -1;      /* highlighted (menu open) */
static int front_app = -1;         /* frontmost app (menu bar name) */
static int clock24;
static J default_menus; static int default_menus_ready;
static int fullscreen_front(void) { return focused && focused->fullscreen; }
static int menubar_visible(void) { return !fullscreen_front(); }

/* menus for the frontmost app: menus.json or sensible defaults */
static J *front_menus(void) {
  J *m = app_menus(front_app);
  if (m) return m;
  if (!default_menus_ready) {
    default_menus_ready = 1;
    const char *js =
      "{\"menus\":["
      "{\"title\":\"@APP\",\"items\":[{\"label\":\"About @APP\",\"action\":\"shell:about\"},{\"separator\":true},"
        "{\"label\":\"Hide @APP\",\"shortcut\":\"Ctrl+H\",\"action\":\"wm:hide\"},{\"separator\":true},{\"label\":\"Quit @APP\",\"shortcut\":\"Ctrl+Q\",\"action\":\"wm:quit\"}]},"
      "{\"title\":\"File\",\"items\":[{\"label\":\"New Window\",\"shortcut\":\"Ctrl+N\",\"action\":\"key:ctrl+n\"},{\"label\":\"Open…\",\"shortcut\":\"Ctrl+O\",\"action\":\"key:ctrl+o\"},{\"separator\":true},{\"label\":\"Close Window\",\"shortcut\":\"Ctrl+W\",\"action\":\"wm:close\"}]},"
      "{\"title\":\"Edit\",\"items\":[{\"label\":\"Undo\",\"shortcut\":\"Ctrl+Z\",\"action\":\"key:ctrl+z\"},{\"label\":\"Redo\",\"shortcut\":\"Ctrl+Shift+Z\",\"action\":\"key:ctrl+shift+z\"},{\"separator\":true},"
        "{\"label\":\"Cut\",\"shortcut\":\"Ctrl+X\",\"action\":\"key:ctrl+x\"},{\"label\":\"Copy\",\"shortcut\":\"Ctrl+C\",\"action\":\"key:ctrl+c\"},{\"label\":\"Paste\",\"shortcut\":\"Ctrl+V\",\"action\":\"key:ctrl+v\"},"
        "{\"label\":\"Select All\",\"shortcut\":\"Ctrl+A\",\"action\":\"key:ctrl+a\"},{\"separator\":true},{\"label\":\"Show Keyboard\",\"action\":\"shell:osk\"}]},"
      "{\"title\":\"View\",\"items\":[{\"label\":\"Enter Full Screen\",\"shortcut\":\"F11\",\"action\":\"wm:fullscreen\"}]},"
      "{\"title\":\"Window\",\"items\":[{\"label\":\"Minimize\",\"shortcut\":\"Ctrl+M\",\"action\":\"wm:minimize\"},{\"label\":\"Zoom\",\"action\":\"wm:maximize\"},{\"separator\":true},"
        "{\"label\":\"Mission Control\",\"shortcut\":\"Ctrl+Up\",\"action\":\"shell:mc\"},{\"label\":\"Bring All to Front\",\"action\":\"wm:front\"}]},"
      "{\"title\":\"Help\",\"items\":[{\"label\":\"@APP Help\",\"action\":\"shell:help\"}]}]}";
    jp_val(js, &default_menus);
  }
  return j_get(&default_menus, "menus");
}
static J finder_menus; static int finder_menus_ready;
static J *desktop_menus(void) {
  if (!finder_menus_ready) {
    finder_menus_ready = 1;
    const char *js =
      "{\"menus\":["
      "{\"title\":\"Finder\",\"items\":[{\"label\":\"About This Tablet\",\"action\":\"exec:/opt/apps/settings/run about\"},{\"separator\":true},"
        "{\"label\":\"Settings…\",\"action\":\"exec:/opt/apps/settings/run\"},{\"separator\":true},{\"label\":\"Empty Trash…\",\"action\":\"shell:emptytrash\"}]},"
      "{\"title\":\"File\",\"items\":[{\"label\":\"New Finder Window\",\"shortcut\":\"Ctrl+N\",\"action\":\"exec:/opt/apps/files/run\"},{\"label\":\"New Folder\",\"action\":\"shell:newfolder\"},"
        "{\"separator\":true},{\"label\":\"Take Screenshot\",\"shortcut\":\"Ctrl+Shift+3\",\"action\":\"shell:screenshot\"}]},"
      "{\"title\":\"Edit\",\"items\":[{\"label\":\"Show Keyboard\",\"action\":\"shell:osk\"}]},"
      "{\"title\":\"View\",\"items\":[{\"label\":\"Mission Control\",\"shortcut\":\"Ctrl+Up\",\"action\":\"shell:mc\"},{\"label\":\"Launchpad\",\"shortcut\":\"F4\",\"action\":\"shell:launchpad\"},"
        "{\"separator\":true},{\"label\":\"Use Dark Appearance\",\"action\":\"shell:dark\"},{\"label\":\"Use Light Appearance\",\"action\":\"shell:light\"}]},"
      "{\"title\":\"Go\",\"items\":[{\"label\":\"Home\",\"action\":\"exec:/opt/apps/files/run /root\"},{\"label\":\"Documents\",\"action\":\"exec:/opt/apps/files/run /root/Documents\"},"
        "{\"label\":\"Downloads\",\"action\":\"exec:/opt/apps/files/run /root/Downloads\"},{\"label\":\"Pictures\",\"action\":\"exec:/opt/apps/files/run /root/Pictures\"},{\"separator\":true},"
        "{\"label\":\"Applications\",\"action\":\"shell:launchpad\"},{\"label\":\"Utilities\",\"action\":\"shell:spotlight\"}]},"
      "{\"title\":\"Window\",\"items\":[{\"label\":\"Mission Control\",\"action\":\"shell:mc\"}]},"
      "{\"title\":\"Help\",\"items\":[{\"label\":\"Keyboard Shortcuts\",\"action\":\"shell:shortcuts\"}]}]}";
    jp_val(js, &finder_menus);
  }
  return j_get(&finder_menus, "menus");
}
static const char *front_name(void) { return front_app >= 0 ? apps[front_app].name : "Finder"; }
static J *current_menus(void) { return front_app >= 0 ? front_menus() : desktop_menus(); }
static void subst_app(const char *in, char *out, int n) { /* "@APP" -> app name */
  const char *p = strstr(in, "@APP");
  if (!p) { snprintf(out, n, "%s", in); return; }
  snprintf(out, n, "%.*s%s%s", (int)(p - in), in, front_name(), p + 4);
}
static u32 *wall_bar_px, *wall_dock_px; /* blurred wallpaper strips under the menu bar and the dock (glass) */
static void clock_text(char *out, int n) {
  time_t t = time(0); struct tm tm; localtime_r(&t, &tm);
  char d[32]; strftime(d, sizeof d, "%a %b ", &tm);
  if (clock24) snprintf(out, n, "%s%d  %02d:%02d", d, tm.tm_mday, tm.tm_hour, tm.tm_min);
  else snprintf(out, n, "%s%d  %d:%02d %s", d, tm.tm_mday, (tm.tm_hour + 11) % 12 + 1, tm.tm_min, tm.tm_hour < 12 ? "AM" : "PM");
}
static int osk_visible(void);
static void menubar_render(void) {
  Canvas c = cv_new(SW, MB_H);
  /* glass: blurred wallpaper + soft tint (the bar always sits over the desktop picture) */
  if (wall_bar_px) cv_copy_rgb(&c, wall_bar_px, SW, MB_H, 0, 0); else cv_clear(&c, 0xFF2A2F45);
  for (int i = 0; i < SW * MB_H; i++) px_over(&c.px[i], dark ? 0x101014 : 0xFFFFFF, dark ? .35f : .18f);
  for (int x = 0; x < SW; x++) px_over(&c.px[(MB_H - 1) * SW + x], 0x000000, .10f);
  /* luminance decides text colour */
  long lum = 0; for (int i = 0; i < SW * MB_H; i += 37) lum += (CR(c.px[i]) * 3 + CG(c.px[i]) * 6 + CB(c.px[i])) / 10;
  lum /= (SW * MB_H / 37 + 1);
  u32 fg = lum > 150 ? 0x111111 : 0xFFFFFF;
  nmb = 0;
  XftFont *fb = FNT(14, 200), *fr = FNT(14, 100);
  int cy = MB_H / 2;
  /* left: logo, app name, menus */
  int x = 10;
  mb_items[nmb++] = (MbItem){{x, 0, 30, MB_H}, MB_LOGO, 0}; x += 30;
  const char *an = front_name();
  int aw = text_w(fb, an) + 22; mb_items[nmb++] = (MbItem){{x, 0, aw, MB_H}, MB_APP, 0}; x += aw;
  J *ms = current_menus();
  for (int i = 1; ms && i < ms->na && nmb < 20; i++) {
    char t[64]; subst_app(j_str(&ms->a[i], "title", "?"), t, sizeof t);
    int w = text_w(fr, t) + 20; mb_items[nmb++] = (MbItem){{x, 0, w, MB_H}, MB_MENU, i}; x += w;
  }
  /* right cluster, laid out right to left */
  char ck[48]; clock_text(ck, sizeof ck);
  int rx = SW - 10;
  int cw = text_w(fr, ck) + 16; rx -= cw; mb_items[nmb++] = (MbItem){{rx, 0, cw, MB_H}, MB_CLOCK, 0};
  rx -= 34; mb_items[nmb++] = (MbItem){{rx, 0, 34, MB_H}, MB_CC, 0};
  rx -= 34; mb_items[nmb++] = (MbItem){{rx, 0, 34, MB_H}, MB_SPOT, 0};
  char pct[16]; snprintf(pct, sizeof pct, "%d%%", bat_pct < 0 ? 0 : bat_pct);
  int bw = 30 + text_w(fr, pct) + 14; rx -= bw; mb_items[nmb++] = (MbItem){{rx, 0, bw, MB_H}, MB_BAT, 0};
  rx -= 34; mb_items[nmb++] = (MbItem){{rx, 0, 34, MB_H}, MB_WIFI, 0};
  rx -= 34; mb_items[nmb++] = (MbItem){{rx, 0, 34, MB_H}, MB_VOL, 0};
  rx -= 34; mb_items[nmb++] = (MbItem){{rx, 0, 34, MB_H}, MB_BT, 0};
  rx -= 34; mb_items[nmb++] = (MbItem){{rx, 0, 34, MB_H}, MB_KBD, 0};
  /* highlight of the open item */
  for (int i = 0; i < nmb; i++) if (i == mb_open_item) fill_rr(&c, mb_items[i].r.x + 2, 3, mb_items[i].r.w - 4, MB_H - 6, 5, fg, fg == 0xFFFFFF ? .22f : .12f);
  for (int i = 0; i < nmb; i++) {
    Rect r = mb_items[i].r; float mx = r.x + r.w / 2.f;
    switch (mb_items[i].kind) {
      case MB_LOGO: g_logo(&c, mx, cy, 17, fg, 1); break;
      case MB_CC: g_cc(&c, mx, cy, fg, 1); break;
      case MB_SPOT: g_search(&c, mx, cy, 17, fg, 1); break;
      case MB_BAT: g_battery(&c, r.x + r.w - 34, cy, bat_pct, bat_chg, fg, 1); break;
      case MB_WIFI: g_wifi(&c, mx, cy + 7, 15, airplane ? 0 : wifi_level, fg, 1); break;
      case MB_VOL: g_speaker(&c, mx, cy, 18, volume, fg, 1); break;
      case MB_BT: g_bt(&c, mx, cy, 17, fg, bt_on ? 1 : .45f); break;
      case MB_KBD: g_keyboard(&c, mx, cy, 19, fg, osk_visible() ? 1 : .85f); break;
    }
  }
  int was = L_bar.vis;
  layer_set(&L_bar, &c, 0, 0, 0);
  L_bar.vis = was || menubar_visible();
  cv_free(&c);
  /* text */
  for (int i = 0; i < nmb; i++) {
    Rect r = mb_items[i].r;
    if (mb_items[i].kind == MB_APP) text_at(L_bar.p.pm, 0, fb, r.x + 11, baseline_mid(fb, cy), fg, 1, an);
    else if (mb_items[i].kind == MB_MENU) { char t[64]; subst_app(j_str(&ms->a[mb_items[i].idx], "title", "?"), t, sizeof t); text_at(L_bar.p.pm, 0, fr, r.x + 10, baseline_mid(fr, cy), fg, 1, t); }
    else if (mb_items[i].kind == MB_CLOCK) text_at(L_bar.p.pm, 0, fr, r.x + 8, baseline_mid(fr, cy), fg, 1, ck);
    else if (mb_items[i].kind == MB_BAT) text_at(L_bar.p.pm, 0, fr, r.x + 6, baseline_mid(fr, cy), fg, 1, pct);
  }
  if (!menubar_visible()) L_bar.vis = 0;
  layer_damage(&L_bar);
}
static int mb_hit(int x, int y) { if (y < 0 || y >= MB_H) return -1; for (int i = 0; i < nmb; i++) if (r_hit(mb_items[i].r, x, y)) return i; return -1; }

/* ------------------------------------------------------------------ drop-down menus (also status menus and context menus) */
enum { MI_NORMAL, MI_SEP, MI_HEADER, MI_TOGGLE, MI_SLIDER, MI_CHECK };
typedef struct { int type; char label[96], shortcut[24], action[200]; int on, disabled; float val; Rect r; } MenuItem;
static struct { int open; MenuItem it[48]; int n; int x, y, w, h; int sel; int from_bar; int pressed; int slider_drag; double t_open; int ctx_app; } menu;
static Layer L_menu;
#define MENU_PAD 22   /* shadow margin around the menu canvas (>= 3 sigma + offset) */
#define MI_H 28
static void menu_render(void);
static void shortcut_pretty(const char *in, char *out, int n) { /* "Ctrl+Shift+Z" -> "⇧⌃Z" */
  char mods[32] = "", key[24] = ""; const char *p = in;
  while (*p) {
    const char *e = strchr(p, '+'); int len = e ? (int)(e - p) : (int)strlen(p);
    if (e && len == 0) { snprintf(key, sizeof key, "+"); break; }
    char tok[24]; snprintf(tok, sizeof tok, "%.*s", len, p);
    if (!strcasecmp(tok, "ctrl")) strcat(mods, "\xe2\x8c\x83");
    else if (!strcasecmp(tok, "shift")) { char t[32]; snprintf(t, sizeof t, "\xe2\x87\xa7%s", mods); snprintf(mods, sizeof mods, "%s", t); }
    else if (!strcasecmp(tok, "alt")) strcat(mods, "\xe2\x8c\xa5");
    else if (!strcasecmp(tok, "up")) snprintf(key, sizeof key, "\xe2\x86\x91");
    else if (!strcasecmp(tok, "tab")) snprintf(key, sizeof key, "\xe2\x87\xa5");
    else if (!strcasecmp(tok, "space")) snprintf(key, sizeof key, "Space");
    else { snprintf(key, sizeof key, "%s", tok); if (strlen(key) == 1) key[0] = toupper(key[0]); }
    if (!e) break; p = e + 1;
  }
  snprintf(out, n, "%s%s", mods, key);
}
static void menu_add(int type, const char *label, const char *shortcut, const char *action) {
  if (menu.n >= 48) return;
  MenuItem *m = &menu.it[menu.n++]; memset(m, 0, sizeof *m); m->type = type;
  if (label) subst_app(label, m->label, sizeof m->label);
  if (shortcut && *shortcut) shortcut_pretty(shortcut, m->shortcut, sizeof m->shortcut);
  if (action) snprintf(m->action, sizeof m->action, "%s", action);
}
static void menu_from_json(J *items) {
  for (int i = 0; items && i < items->na; i++) {
    J *o = &items->a[i];
    if (j_bool(o, "separator")) { menu_add(MI_SEP, 0, 0, 0); continue; }
    const char *a = j_str(o, "action", "");
    menu_add(MI_NORMAL, j_str(o, "label", "?"), j_str(o, "shortcut", ""), a);
    if (!*a || j_bool(o, "disabled")) menu.it[menu.n - 1].disabled = 1;
  }
}
static void menu_layout(int ax, int ay) {
  XftFont *f = FNT(14, 100);
  int w = 200;
  for (int i = 0; i < menu.n; i++) {
    MenuItem *m = &menu.it[i];
    int lw = text_w(f, m->label) + 44 + (m->shortcut[0] ? text_w(f, m->shortcut) + 30 : 0) + (m->type == MI_TOGGLE ? 50 : 0);
    if (lw > w) w = lw;
  }
  if (w > 420) w = 420;
  int y = 6;
  for (int i = 0; i < menu.n; i++) {
    MenuItem *m = &menu.it[i]; int h = m->type == MI_SEP ? 11 : m->type == MI_SLIDER ? 34 : m->type == MI_HEADER ? 26 : MI_H;
    m->r = (Rect){6, y, w - 12, h}; y += h;
  }
  menu.w = w; menu.h = y + 6;
  menu.x = clampi(ax, 4, SW - menu.w - 4); menu.y = ay;
}
static void menu_render(void) {
  int W = menu.w + 2 * MENU_PAD, H = menu.h + 2 * MENU_PAD;
  Canvas c = cv_new(W, H);
  shadow_rr(&c, MENU_PAD, MENU_PAD + 3, menu.w, menu.h, 9, 6, .30f);
  u32 bg = dark ? 0x2A2A2D : 0xF4F4F6, fg = dark ? 0xF0F0F2 : 0x1D1D1F, dim = dark ? 0x8E8E93 : 0x9A9A9E, sel = 0x0A64D2;
  fill_rr(&c, MENU_PAD, MENU_PAD, menu.w, menu.h, 9, bg, .975f);
  stroke_rr(&c, MENU_PAD, MENU_PAD, menu.w, menu.h, 9, 1, dark ? 0xFFFFFF : 0x000000, dark ? .16f : .14f);
  for (int i = 0; i < menu.n; i++) {
    MenuItem *m = &menu.it[i]; Rect r = m->r; r.x += MENU_PAD; r.y += MENU_PAD;
    if (m->type == MI_SEP) { fill_rr(&c, r.x + 8, r.y + 5, r.w - 16, 1, 0, dark ? 0xFFFFFF : 0x000000, .12f); continue; }
    if (i == menu.sel && !m->disabled && (m->type == MI_NORMAL || m->type == MI_CHECK)) fill_rr(&c, r.x, r.y + 1, r.w, r.h - 2, 5, sel, 1);
    if (m->type == MI_TOGGLE) { /* switch */
      float sx = r.x + r.w - 46, sy = r.y + r.h / 2.f - 11;
      fill_rr(&c, sx, sy, 38, 22, 11, m->on ? 0x0A84FF : (dark ? 0x48484C : 0xD8D8DC), 1);
      fill_circle(&c, m->on ? sx + 27 : sx + 11, sy + 11, 9.5f, 0xFFFFFF, 1);
    }
    if (m->type == MI_SLIDER) {
      float sx = r.x + 8, sy = r.y + r.h / 2.f - 4, sw = r.w - 16;
      fill_rr(&c, sx, sy, sw, 8, 4, dark ? 0x48484C : 0xD8D8DC, 1);
      fill_rr(&c, sx, sy, fmaxf(8, sw * m->val), 8, 4, 0x0A84FF, 1);
      fill_circle(&c, sx + fmaxf(8, sw * m->val) - 4, sy + 4, 9, 0xFFFFFF, 1);
      ring(&c, sx + fmaxf(8, sw * m->val) - 4, sy + 4, 9, 1, 0x000000, .15f);
    }
    if (m->type == MI_CHECK && m->on) { float cx = r.x + 12, cy = r.y + r.h / 2.f; u32 col = i == menu.sel ? 0xFFFFFF : fg;
      line_aa(&c, cx - 4, cy, cx - 1, cy + 3.5f, 1.8f, col, 1); line_aa(&c, cx - 1, cy + 3.5f, cx + 5, cy - 4, 1.8f, col, 1); }
  }
  layer_set(&L_menu, &c, menu.x - MENU_PAD, menu.y - MENU_PAD, 1);
  cv_free(&c);
  XftFont *f = FNT(14, 100), *fh = FNT(13, 180);
  for (int i = 0; i < menu.n; i++) {
    MenuItem *m = &menu.it[i]; if (m->type == MI_SEP || m->type == MI_SLIDER) continue;
    int hl = i == menu.sel && !m->disabled && (m->type == MI_NORMAL || m->type == MI_CHECK);
    u32 col = m->disabled ? dim : hl ? 0xFFFFFF : fg;
    XftFont *ff = m->type == MI_HEADER ? fh : f; if (m->type == MI_HEADER) col = dim;
    int by = MENU_PAD + m->r.y + baseline_mid(ff, m->r.h / 2);
    text_at(L_menu.p.pm, 1, ff, MENU_PAD + m->r.x + 22, by, col, 1, m->label);
    if (m->shortcut[0]) text_at(L_menu.p.pm, 1, f, MENU_PAD + m->r.x + m->r.w - 12 - text_w(f, m->shortcut), by, hl ? 0xFFFFFF : dim, 1, m->shortcut);
  }
}
static void menu_close(void) {
  if (!menu.open) return;
  menu.open = 0; layer_drop(&L_menu);
  if (mb_open_item >= 0) { mb_open_item = -1; menubar_render(); }
  update_input_windows();
}
static void build_status_menu(int kind);
static void menu_open_bar(int item) {
  MbItem *mi = &mb_items[item];
  menu.n = 0; menu.sel = -1; menu.from_bar = 1; menu.ctx_app = -1;
  if (mi->kind == MB_LOGO) {
    menu_add(MI_NORMAL, "About This Tablet", "", "exec:/opt/apps/settings/run about");
    menu_add(MI_SEP, 0, 0, 0);
    menu_add(MI_NORMAL, "System Settings…", "", "exec:/opt/apps/settings/run");
    menu_add(MI_TOGGLE, "Auto-Hide Dock", "", "toggle:dock_autohide"); menu.it[menu.n - 1].on = dock_autohide;
    menu_add(MI_NORMAL, "Launchpad", "F4", "shell:launchpad");
    menu_add(MI_SEP, 0, 0, 0);
    menu_add(MI_NORMAL, "Force Quit…", "", "exec:/opt/apps/activity/run");
    menu_add(MI_SEP, 0, 0, 0);
    menu_add(MI_NORMAL, "Sleep", "", "shell:sleep");
    menu_add(MI_NORMAL, "Restart…", "", "exec:/opt/apps/power/run");
    menu_add(MI_NORMAL, "Shut Down…", "", "exec:/opt/apps/power/run");
    menu_add(MI_SEP, 0, 0, 0);
    menu_add(MI_NORMAL, "Lock Screen", "Ctrl+Alt+Q", "shell:lock");
    menu_add(MI_NORMAL, "Restart Desktop", "", "shell:restartshell");
  } else if (mi->kind == MB_APP || mi->kind == MB_MENU) {
    J *ms = current_menus(); int idx = mi->kind == MB_APP ? 0 : mi->idx;
    if (ms && idx < ms->na) menu_from_json(j_get(&ms->a[idx], "items"));
    if (mi->kind == MB_MENU && !strcmp(j_str(&ms->a[idx], "title", ""), "Window")) { /* list this app's windows */
      int first = 1;
      for (int i = 0; i < nclients; i++) { Client *c = clients[i]; if (!c->frame || c->app != front_app || front_app < 0) continue;
        if (first) { menu_add(MI_SEP, 0, 0, 0); first = 0; }
        char a[32]; snprintf(a, sizeof a, "win:%lx", c->win); menu_add(MI_CHECK, c->title[0] ? c->title : apps[c->app].name, "", a); menu.it[menu.n - 1].on = c == focused; }
    }
  } else build_status_menu(mi->kind);
  if (!menu.n) return;
  mb_open_item = item;
  int ax = mi->r.x; if (mi->kind >= MB_KBD) ax = mi->r.x + mi->r.w - 260;
  menu_layout(ax, MB_H + 2);
  if (mi->kind >= MB_KBD && menu.x + menu.w > SW - 6) menu.x = SW - 6 - menu.w;
  menu.open = 1; menu.t_open = now_ms();
  menu_render(); menubar_render();
  update_input_windows();
}
static void menu_open_at(int x, int y) { /* context menu (items already added) */
  menu.sel = -1; menu.from_bar = 0;
  menu_layout(x, y); if (menu.y + menu.h > SH - 4) menu.y = SH - 4 - menu.h;
  menu.open = 1; menu.t_open = now_ms(); menu_render(); update_input_windows();
}
static int menu_hit(int x, int y) {
  for (int i = 0; i < menu.n; i++) { Rect r = menu.it[i].r; r.x += menu.x; r.y += menu.y; if (r_hit(r, x, y)) return i; }
  return -1;
}
static void run_action(const char *a);
static void menu_slider_set(int i, int x);
static void menu_activate(int i) {
  MenuItem *m = &menu.it[i];
  if (m->disabled || m->type == MI_SEP || m->type == MI_HEADER || m->type == MI_SLIDER) return;
  char act[200]; snprintf(act, sizeof act, "%s", m->action);
  if (m->type == MI_TOGGLE) { m->on = !m->on; menu_render(); char a2[220]; snprintf(a2, sizeof a2, "%s:%d", act, m->on); run_action(a2); return; }
  menu_close();
  run_action(act);
}

/* ------------------------------------------------------------------ notifications */
typedef struct { char title[80], body[160]; int app; double t; } Notif;
static Notif notifs[8]; static int nnotif;          /* history (newest first) */
static Layer L_notif; static double notif_t0, notif_until; static int notif_showing;
#define NOTIF_W 344
#define NOTIF_H 72
static void notif_render(Notif *n) {
  int P = 28, W = NOTIF_W + 2 * P, H = NOTIF_H + 2 * P;
  Canvas c = cv_new(W, H);
  shadow_rr(&c, P, P + 3, NOTIF_W, NOTIF_H, 16, 8, .28f);
  fill_rr(&c, P, P, NOTIF_W, NOTIF_H, 16, dark ? 0x2C2C2E : 0xF5F5F7, .97f);
  stroke_rr(&c, P, P, NOTIF_W, NOTIF_H, 16, 1, dark ? 0xFFFFFF : 0x000000, .10f);
  if (n->app >= 0) { u32 *ic = app_icon(&apps[n->app], 40); blit_pm(&c, ic, 40, 40, P + 12, P + 16, 1); }
  else { fill_rr(&c, P + 14, P + 18, 36, 36, 9, 0x0A84FF, 1); g_logo(&c, P + 32, P + 36, 16, 0xFFFFFF, 1); }
  layer_set(&L_notif, &c, SW, MB_H + 4 - P, 1); cv_free(&c);
  XftFont *ft = FNT(14, 200), *fb = FNT(13, 80);
  char t[160]; ellipsize(ft, n->title, t, sizeof t, NOTIF_W - 80);
  text_at(L_notif.p.pm, 1, ft, P + 62, P + 30, dark ? 0xF2F2F7 : 0x1D1D1F, 1, t);
  ellipsize(fb, n->body, t, sizeof t, NOTIF_W - 80);
  text_at(L_notif.p.pm, 1, fb, P + 62, P + 50, dark ? 0xC7C7CC : 0x48484A, 1, t);
}
static void notify_app(const char *title, const char *body, int app) {
  memmove(notifs + 1, notifs, sizeof(Notif) * 7); if (nnotif < 8) nnotif++;
  Notif *n = &notifs[0]; snprintf(n->title, sizeof n->title, "%s", title); snprintf(n->body, sizeof n->body, "%s", body ? body : ""); n->app = app; n->t = time(0);
  LOG("notify: %s | %s\n", title, body ? body : "");
  if (!dpy || !back_pic) return;
  notif_render(n); notif_t0 = now_ms(); notif_until = notif_t0 + 4500; notif_showing = 1;
  XMoveResizeWindow(dpy, notif_in, SW - NOTIF_W - 10, MB_H + 4, NOTIF_W, NOTIF_H);
  update_input_windows(); anim_kick();
}
static void notify(const char *title, const char *body) { notify_app(title, body, -1); }
static int notif_tick(double now) { /* slide in 220 ms, hold, slide out 220 ms; returns 1 while animating */
  if (!notif_showing) return 0;
  int P = 28; float k;
  double t = now - notif_t0;
  if (now < notif_until) k = ease_out((float)(t / 260.0));
  else k = 1 - ease_io((float)((now - notif_until) / 220.0));
  int x = (int)(SW + 10 - (NOTIF_W + 20) * k) - P;
  if (x != L_notif.x) { layer_damage(&L_notif); L_notif.x = x; layer_damage(&L_notif); }
  if (now >= notif_until + 220) { notif_showing = 0; layer_drop(&L_notif); update_input_windows(); return 0; }
  return t < 280 || now >= notif_until;
}

/* ------------------------------------------------------------------ dock */
enum { DK_APP, DK_LAUNCHPAD, DK_MISSION, DK_SEP, DK_DOWNLOADS, DK_TRASH };
typedef struct { int kind, app; float cx, size, x; int running; Pic *pic; } DockItem;
static DockItem dock[40]; static int ndock;
static char dock_pins[24][48]; static int npins;
static Pic pic_launchpad, pic_mission, pic_downloads, pic_trash, pic_trash_full, pic_dot, pic_dot_dark;
static Pic dock_cap_l, dock_cap_r, dock_mid, dock_mask_l, dock_mask_r, dock_mask_mid;
static int dock_hover = -1, dock_press = -1; static float dock_px = -1; /* pointer x for magnification (-1 = none) */
static Rect dock_rect;        /* background rect (rest) */
static Rect dock_full;        /* everything the dock may paint (incl. magnified icons and labels) */
static int trash_full;
static double dock_press_t; static int dock_long_fired;
static Layer L_dock_label;
static float dock_mag_k; static double dock_mag_t; static int dock_mag_dir; /* magnification fade */
static int dock_peek; static double dock_peek_until;
static float dock_vis_k = 1.f; static double dock_vis_t; static int dock_in_strip = -1;
static int dock_hidden_fs(void) { return fullscreen_front(); }
static int dock_top(void) { return SH - DOCK_BOTTOM - DOCK_H; }
static int dock_has_visible_win(void) {
  for (int i = 0; i < nclients; i++) {
    Client *c = clients[i];
    if (c->frame && !c->minimized && !c->hidden_by_app) return 1;
  }
  return 0;
}
static int dock_want_visible(void) {
  if (dock_hidden_fs()) return 0;
  if (!dock_autohide) return 1;
  if (dock_peek || dock_press >= 0 || (menu.open && !menu.from_bar) || mc_is_active()) return 1;
  return !dock_has_visible_win();
}
static void dock_update_input(void) {
  if (!dock_in || !dock_rect.w) return;
  int strip = dock_autohide && dock_vis_k < 0.5f && !dock_want_visible();
  if (strip) XMoveResizeWindow(dpy, dock_in, dock_rect.x, SH - 10, dock_rect.w, 10);
  else XMoveResizeWindow(dpy, dock_in, dock_rect.x, dock_rect.y - 6, dock_rect.w, DOCK_H + 6 + DOCK_BOTTOM);
  dock_in_strip = strip;
}
static void dock_reveal(int from_touch) {
  if (!dock_autohide || dock_hidden_fs()) return;
  dock_peek = 1;
  dock_peek_until = from_touch ? now_ms() + 5000.0 : 0;
  dock_vis_t = now_ms();
  dock_update_input();
  anim_kick();
}
static void dock_label(int i);
static void dock_hide_peek(void) {
  if (!dock_peek) return;
  dock_peek = 0; dock_peek_until = 0; dock_vis_t = now_ms();
  dock_px = -1; dock_hover = -1; dock_label(-1);
  anim_kick();
}
static void set_dock_autohide(int on) {
  dock_autohide = on ? 1 : 0;
  write_str(UI "/state/dock_autohide", dock_autohide ? "1\n" : "0\n");
  dock_peek = 0; dock_peek_until = 0; dock_vis_t = now_ms();
  workarea_update();
  dock_update_input();
  dock_damage();
  anim_kick();
}

static void load_builtin_pic(Pic *p, const char *name, int S) {
  char path[200]; snprintf(path, sizeof path, MS "/assets/icons/%s.png", name);
  u32 *px = load_scaled(path, S - (int)(S * .14f), 0);
  Canvas c = cv_new(S, S);
  if (px) { int I = S - (int)(S * .14f), o = (S - I) / 2; shadow_rr(&c, o + 1, o + 2, I - 2, I - 2, I * .22f, S * .03f + .6f, strstr(name, "trash") ? 0 : .3f); blit_pm(&c, px, I, I, o, o, 1); free(px); }
  pic_from_canvas(p, &c, 1); cv_free(&c);
}
static void dock_load_pins(void) {
  npins = 0;
  FILE *f = fopen(MS "/dock.list", "r");
  if (f) { char l[64]; while (fgets(l, sizeof l, f) && npins < 24) { l[strcspn(l, "\r\n ")] = 0; if (l[0]) snprintf(dock_pins[npins++], 48, "%s", l); } fclose(f); }
  else {
    const char *def[] = {"files", "@launchpad", "@mission", "browser", "notes", "calendar", "photos", "music", "texteditor", "terminal", "settings"};
    for (unsigned i = 0; i < sizeof def / sizeof def[0]; i++) snprintf(dock_pins[npins++], 48, "%s", def[i]);
  }
}
static void dock_save_pins(void) { FILE *f = fopen(MS "/dock.list", "w"); if (!f) return; for (int i = 0; i < npins; i++) fprintf(f, "%s\n", dock_pins[i]); fclose(f); }
static int app_running(int ai) { for (int i = 0; i < nclients; i++) if (clients[i]->app == ai && clients[i]->frame) return 1; return 0; }
static int app_starting(int ai) { App *a = &apps[ai]; return a->pid > 0 && now_ms() - a->t_launch < 12000 && kill(a->pid, 0) == 0 && !app_running(ai); }
static void dock_bg_build(void) {
  int H = DOCK_H, R = 18;
  /* tint + rim: caps R+2 wide, 1 px middle; masks for the blurred-wallpaper glass */
  int CW_ = R + 2;
  for (int side = 0; side < 3; side++) {
    int w = side == 2 ? 1 : CW_;
    Canvas c = cv_new(w, H), m = cv_new(w, H);
    float ww = 8 * R; float x0 = side == 0 ? 0 : side == 1 ? w - ww : -4 * R;
    if (side == 2) { x0 = -4 * R; ww = 8 * R + 1; }
    fill_rr(&m, x0 + .5f, .5f, ww - 1, H - 1, R, 0xFFFFFF, 1);
    fill_rr(&c, x0 + .5f, .5f, ww - 1, H - 1, R, dark ? 0x1C1C20 : 0xFFFFFF, dark ? .30f : .26f);
    stroke_rr(&c, x0 + .5f, .5f, ww - 1, H - 1, R, 1, 0xFFFFFF, dark ? .22f : .45f);
    Pic *pt = side == 0 ? &dock_cap_l : side == 1 ? &dock_cap_r : &dock_mid, *pm = side == 0 ? &dock_mask_l : side == 1 ? &dock_mask_r : &dock_mask_mid;
    pic_free(pt); pic_free(pm);
    pic_from_canvas(pt, &c, 1); pic_from_canvas(pm, &m, 1);
    if (side == 2) { XRenderPictureAttributes pa; pa.repeat = RepeatNormal; XRenderChangePicture(dpy, pt->pic, CPRepeat, &pa); XRenderChangePicture(dpy, pm->pic, CPRepeat, &pa); }
    cv_free(&c); cv_free(&m);
  }
  Canvas d = cv_new(6, 6); fill_circle(&d, 3, 3, 2.2f, 0x1D1D1F, .85f); pic_free(&pic_dot); pic_from_canvas(&pic_dot, &d, 1); cv_free(&d);
  d = cv_new(6, 6); fill_circle(&d, 3, 3, 2.2f, 0xFFFFFF, .9f); pic_free(&pic_dot_dark); pic_from_canvas(&pic_dot_dark, &d, 1); cv_free(&d);
}
static float dock_gap_after(int i);
static void dock_cache_build(void);
static void dock_relayout(void) {
  if (!back_pic) return;
  int old_n = ndock; Rect old = dock_full;
  ndock = 0;
  for (int i = 0; i < npins && ndock < 30; i++) {
    DockItem it = {0}; it.app = -1;
    if (!strcmp(dock_pins[i], "@launchpad")) { it.kind = DK_LAUNCHPAD; it.pic = &pic_launchpad; }
    else if (!strcmp(dock_pins[i], "@mission")) { it.kind = DK_MISSION; it.pic = &pic_mission; }
    else { int a = app_by_id(dock_pins[i]); if (a < 0) continue; it.kind = DK_APP; it.app = a; }
    dock[ndock++] = it;
  }
  /* running apps that are not pinned */
  int sep_added = 0;
  for (int i = 0; i < nclients && ndock < 36; i++) {
    int a = clients[i]->app; if (a < 0 || !clients[i]->frame) continue;
    int have = 0; for (int k = 0; k < ndock; k++) if (dock[k].kind == DK_APP && dock[k].app == a) have = 1;
    if (have) continue;
    if (!sep_added) { dock[ndock++] = (DockItem){DK_SEP, -1}; sep_added = 1; }
    DockItem it = {0}; it.kind = DK_APP; it.app = a; dock[ndock++] = it;
  }
  for (int i = 0; i < napps && ndock < 36; i++) if (app_starting(i)) { int have = 0; for (int k = 0; k < ndock; k++) if (dock[k].kind == DK_APP && dock[k].app == i) have = 1; if (!have) { if (!sep_added) { dock[ndock++] = (DockItem){DK_SEP, -1}; sep_added = 1; } dock[ndock++] = (DockItem){DK_APP, i}; } }
  dock[ndock++] = (DockItem){DK_SEP, -1};
  dock[ndock++] = (DockItem){DK_DOWNLOADS, -1, 0, 0, 0, 0, &pic_downloads};
  dock[ndock++] = (DockItem){DK_TRASH, -1, 0, 0, 0, 0, trash_full ? &pic_trash_full : &pic_trash};
  for (int i = 0; i < ndock; i++) if (dock[i].kind == DK_APP) dock[i].running = app_running(dock[i].app) || app_starting(dock[i].app);
  /* rest layout */
  int w = DOCK_PAD * 2; for (int i = 0; i < ndock; i++) w += (dock[i].kind == DK_SEP ? 17 : DOCK_IC) + (int)dock_gap_after(i);
  dock_rect = (Rect){(SW - w) / 2, dock_top(), w, DOCK_H};
  dock_full = (Rect){dock_rect.x - 140, dock_top() - (DOCK_IC_MAX - DOCK_IC) - 40 - 34, dock_rect.w + 280, DOCK_H + (DOCK_IC_MAX - DOCK_IC) + 40 + 34 + DOCK_BOTTOM};
  dock_full.x = maxi(dock_full.x, 0); dock_full.w = mini(dock_full.w, SW - dock_full.x);
  dock_update_input();
  dock_cache_build();
  damage_rect(old.x, old.y, old.w, old.h); dock_damage();
  if (dock_autohide) anim_kick();
  (void)old_n;
}
static void dock_damage(void) { damage_rect(dock_full.x, dock_full.y, dock_full.w, dock_full.h); }
/* the dock at rest is one pre-rendered ARGB picture (glass + icons + dots): a single NEON OVER per repaint.
   Magnification, bounce and press use the dynamic per-icon path. */
static Pic dock_cache; static int dock_cache_ok;
static void dock_cache_build(void) {
  dock_cache_ok = 0;
  int W = dock_rect.w, H = DOCK_H, R = 18;
  if (W <= 0 || !wall_dock_px) return;
  Canvas c = cv_new(W, H);
  for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
    float cov = clampf(.5f - sdf_rr(x + .5f, y + .5f, .5f, .5f, W - 1, H - 1, R), 0, 1);
    if (cov <= 0) continue;
    u32 s = wall_dock_px[y * SW + clampi(dock_rect.x + x, 0, SW - 1)];
    u32 d = 0; px_over(&d, s & 0xFFFFFF, 1); px_over(&d, dark ? 0x1C1C20 : 0xFFFFFF, dark ? .30f : .26f);
    int k = (int)(cov * 256); c.px[y * W + x] = RGBA(CR(d) * k >> 8, CG(d) * k >> 8, CB(d) * k >> 8, CA(d) * k >> 8);
  }
  stroke_rr(&c, .5f, .5f, W - 1, H - 1, R, 1, 0xFFFFFF, dark ? .22f : .45f);
  float x = DOCK_PAD;
  for (int i = 0; i < ndock; i++) {
    DockItem *d = &dock[i];
    if (d->kind == DK_SEP) { fill_rr(&c, x + 8, 10, 1, H - 20, 0, dark ? 0xFFFFFF : 0x000000, .19f); x += 17; continue; }
    if (d->kind == DK_APP) { u32 *ic = app_icon(&apps[d->app], DOCK_IC); blit_pm(&c, ic, DOCK_IC, DOCK_IC, (int)x, H - DOCK_PAD - DOCK_IC, 1); if (d->running) fill_circle(&c, x + DOCK_IC / 2.f, H - 3, 2.2f, dark ? 0xFFFFFF : 0x1D1D1F, .85f); }
    else if (d->pic && d->pic->pic) { /* built-in item: scale its picture on the server into the cache later */ }
    x += DOCK_IC + dock_gap_after(i);
  }
  pic_from_canvas(&dock_cache, &c, 1); cv_free(&c);
  /* built-in items (Launchpad, Mission Control, Downloads, Trash): scaled server-side once */
  x = DOCK_PAD;
  for (int i = 0; i < ndock; i++) {
    DockItem *d = &dock[i];
    if (d->kind == DK_SEP) { x += 17; continue; }
    if (d->kind != DK_APP && d->pic && d->pic->pic) {
      set_xform(d->pic->pic, (double)DOCK_IC / DOCK_IC_MAX, (double)DOCK_IC / DOCK_IC_MAX, 0, 0);
      XRenderSetPictureFilter(dpy, d->pic->pic, "good", 0, 0);
      XRenderComposite(dpy, PictOpOver, d->pic->pic, None, dock_cache.pic, 0, 0, 0, 0, (int)x, H - DOCK_PAD - DOCK_IC, DOCK_IC, DOCK_IC);
      reset_xform(d->pic->pic); XRenderSetPictureFilter(dpy, d->pic->pic, "bilinear", 0, 0);
    }
    x += DOCK_IC + dock_gap_after(i);
  }
  dock_cache_ok = 1;
}
static float dock_gap_after(int i) { if (i >= ndock - 1 || dock[i].kind == DK_SEP || dock[i + 1].kind == DK_SEP) return 0; return DOCK_GAP; }
/* positions/sizes with magnification around the pointer x */
static float dock_layout_live(float *xs, float *sz) {
  float base[40], rest = 0;
  for (int i = 0; i < ndock; i++) rest += (dock[i].kind == DK_SEP ? 17 : DOCK_IC) + dock_gap_after(i);
  float x = (SW - rest) / 2.f;
  for (int i = 0; i < ndock; i++) { float w = dock[i].kind == DK_SEP ? 17 : DOCK_IC; base[i] = x + w / 2; x += w + dock_gap_after(i); }
  float k = dock_mag_k, total = 0;
  for (int i = 0; i < ndock; i++) {
    if (dock[i].kind == DK_SEP) { sz[i] = 17; continue; }
    float s = DOCK_IC;
    if (k > 0 && dock_px >= 0) { float d = fabsf(dock_px - base[i]) / 150.f; if (d < 1) { float c = cosf(d * 1.5708f); s = DOCK_IC + (DOCK_IC_MAX - DOCK_IC) * c * c * k; } }
    sz[i] = s;
  }
  for (int i = 0; i < ndock; i++) total += sz[i] + dock_gap_after(i);
  x = (SW - total) / 2.f;
  for (int i = 0; i < ndock; i++) { xs[i] = x; x += sz[i] + dock_gap_after(i); }
  return total;
}
static float bounce_off(int app, double now) {
  if (app < 0) return 0;
  App *a = &apps[app]; if (!a->bounce_t0) return 0;
  double t = now - a->bounce_t0;
  int has_win = app_running(app);
  if (t > 2400 || (has_win && t > 300 && fmod(t, 700) < 40)) { a->bounce_t0 = 0; return 0; }
  double ph = fmod(t, 700) / 700.0;
  return (float)(-sin(ph * 3.14159) * 22 * (t < 1400 ? 1 : .6));
}
static int dock_bouncing(void) { for (int i = 0; i < ndock; i++) if (dock[i].kind == DK_APP && apps[dock[i].app].bounce_t0) return 1; return 0; }
static void dock_paint(void) {
  if (dock_hidden_fs() || !ndock || dock_vis_k <= 0.001f) return;
  int yoff = dock_vis_k >= 0.999f ? 0 : (int)((1.0f - ease_out(dock_vis_k)) * (DOCK_H + DOCK_BOTTOM + 8));
  if (dock_cache_ok && dock_mag_k <= 0 && dock_press < 0 && !dock_bouncing()) {
    XRenderComposite(dpy, PictOpOver, dock_cache.pic, None, back_pic, 0, 0, 0, 0, dock_rect.x, dock_rect.y + yoff, dock_rect.w, DOCK_H);
    if (L_dock_label.vis && yoff == 0) layer_paint(&L_dock_label);
    return;
  }
  float xs[40], sz[40]; float total = dock_layout_live(xs, sz);
  int H = DOCK_H, y = dock_top() + yoff, x = (int)((SW - total) / 2.f) - DOCK_PAD, w = (int)total + 2 * DOCK_PAD;
  int CW_ = dock_cap_l.w;
  /* glass: blurred wallpaper through the rounded mask, then tint + rim */
  XRenderComposite(dpy, PictOpOver, wall_blur.pic, dock_mask_l.pic, back_pic, x, y, 0, 0, x, y, CW_, H);
  XRenderComposite(dpy, PictOpOver, wall_blur.pic, dock_mask_mid.pic, back_pic, x + CW_, y, 0, 0, x + CW_, y, w - 2 * CW_, H);
  XRenderComposite(dpy, PictOpOver, wall_blur.pic, dock_mask_r.pic, back_pic, x + w - CW_, y, 0, 0, x + w - CW_, y, CW_, H);
  XRenderComposite(dpy, PictOpOver, dock_cap_l.pic, None, back_pic, 0, 0, 0, 0, x, y, CW_, H);
  XRenderComposite(dpy, PictOpOver, dock_mid.pic, None, back_pic, 0, 0, 0, 0, x + CW_, y, w - 2 * CW_, H);
  XRenderComposite(dpy, PictOpOver, dock_cap_r.pic, None, back_pic, 0, 0, 0, 0, x + w - CW_, y, CW_, H);
  double now = now_ms();
  for (int i = 0; i < ndock; i++) {
    DockItem *d = &dock[i];
    if (d->kind == DK_SEP) { XRenderColor sc = {dark ? 0xFFFF : 0, dark ? 0xFFFF : 0, dark ? 0xFFFF : 0, 0x3000}; XRenderFillRectangle(dpy, PictOpOver, back_pic, &sc, (int)(xs[i] + 8), y + 10, 1, H - 20); continue; }
    Picture p = d->kind == DK_APP ? app_dock_pic(&apps[d->app]) : (d->pic ? d->pic->pic : 0);
    if (!p) continue;
    int S = (int)(sz[i] + .5f); float by = bounce_off(d->kind == DK_APP ? d->app : -1, now);
    int ix = (int)xs[i], iy = y + H - DOCK_PAD - S + (int)by;
    if (S != DOCK_IC_MAX) set_xform(p, (double)S / DOCK_IC_MAX, (double)S / DOCK_IC_MAX, 0, 0);
    XRenderComposite(dpy, PictOpOver, p, None, back_pic, 0, 0, 0, 0, ix, iy, S, S);
    if (i == dock_press) { /* pressed: darken the icon shape */
      static Picture shade; if (!shade) shade = solid_pic(0x66000000);
      XRenderComposite(dpy, PictOpOver, shade, p, back_pic, 0, 0, 0, 0, ix, iy, S, S);
    }
    if (S != DOCK_IC_MAX) reset_xform(p);
    if (d->kind == DK_APP && d->running) XRenderComposite(dpy, PictOpOver, dark ? pic_dot_dark.pic : pic_dot.pic, None, back_pic, 0, 0, 0, 0, ix + S / 2 - 3, y + H - 6, 6, 6);
  }
  if (L_dock_label.vis) layer_paint(&L_dock_label);
}
static int dock_hit(int x, int y) {
  float xs[40], sz[40]; dock_layout_live(xs, sz);
  if (y < dock_top() - 20) return -1;
  for (int i = 0; i < ndock; i++) if (dock[i].kind != DK_SEP && x >= xs[i] - DOCK_GAP / 2 && x < xs[i] + sz[i] + DOCK_GAP / 2) return i;
  return -1;
}
static const char *dock_item_name(int i) {
  switch (dock[i].kind) { case DK_APP: return apps[dock[i].app].name; case DK_LAUNCHPAD: return "Launchpad"; case DK_MISSION: return "Mission Control";
    case DK_DOWNLOADS: return "Downloads"; case DK_TRASH: return "Trash"; } return "";
}
static void dock_label(int i) {
  if (i < 0) { layer_drop(&L_dock_label); return; }
  XftFont *f = FNT(13, 100); const char *n = dock_item_name(i);
  int tw = text_w(f, n), W = tw + 24, H = 26, P = 14;
  Canvas c = cv_new(W + 2 * P, H + 2 * P);
  shadow_rr(&c, P, P + 2, W, H, 7, 4, .25f);
  fill_rr(&c, P, P, W, H, 7, dark ? 0x2C2C2E : 0xECECEE, .97f);
  stroke_rr(&c, P, P, W, H, 7, 1, 0x000000, .12f);
  float xs[40], sz[40]; dock_layout_live(xs, sz);
  int cx = (int)(xs[i] + sz[i] / 2);
  layer_set(&L_dock_label, &c, clampi(cx - W / 2 - P, 0, SW - W - 2 * P), dock_top() - (int)(sz[i] - DOCK_IC) - H - 14 - P, 1);
  cv_free(&c);
  text_at(L_dock_label.p.pm, 1, f, P + 12, P + baseline_mid(f, H / 2), dark ? 0xF2F2F7 : 0x1D1D1F, 1, n);
}
static void launchpad_toggle(void); static void mc_toggle(void);
static void dock_activate(int i) {
  DockItem *d = &dock[i];
  switch (d->kind) {
    case DK_APP:
      if (app_running(d->app)) app_activate(d->app);
      else if (!app_starting(d->app)) { app_spawn(d->app, 0); dock_relayout(); anim_kick(); }
      break;
    case DK_LAUNCHPAD: launchpad_toggle(); break;
    case DK_MISSION: mc_toggle(); break;
    case DK_DOWNLOADS: mkdir("/root/Downloads", 0755); spawn("/opt/apps/files/run /root/Downloads"); break;
    case DK_TRASH: mkdir("/root/.Trash", 0755); spawn("/opt/apps/files/run /root/.Trash"); break;
  }
}
static void dock_context(int i) {
  DockItem *d = &dock[i];
  menu.n = 0; menu.ctx_app = d->kind == DK_APP ? d->app : -1;
  if (d->kind == DK_APP) {
    int pinned = 0; for (int k = 0; k < npins; k++) if (!strcmp(dock_pins[k], apps[d->app].id)) pinned = 1;
    menu_add(MI_HEADER, apps[d->app].name, 0, 0);
    if (app_running(d->app)) {
      for (int k = 0; k < nclients; k++) if (clients[k]->app == d->app && clients[k]->frame) { char a[32]; snprintf(a, sizeof a, "win:%lx", clients[k]->win); menu_add(MI_NORMAL, clients[k]->title[0] ? clients[k]->title : apps[d->app].name, 0, a); }
      menu_add(MI_SEP, 0, 0, 0);
    }
    if (!apps[d->app].virt) menu_add(MI_NORMAL, pinned ? "Remove from Dock" : "Keep in Dock", 0, pinned ? "dock:unpin" : "dock:pin");
    menu_add(MI_NORMAL, "Open", 0, "dock:open");
    if (app_running(d->app)) { menu_add(MI_NORMAL, "Hide", 0, "dock:hide"); menu_add(MI_NORMAL, "Quit", 0, "dock:quit"); }
  } else if (d->kind == DK_TRASH) { menu_add(MI_NORMAL, "Open", 0, "exec:/opt/apps/files/run /root/.Trash"); menu_add(MI_NORMAL, "Empty Trash", 0, "shell:emptytrash"); }
  else if (d->kind == DK_DOWNLOADS) menu_add(MI_NORMAL, "Open in Finder", 0, "exec:/opt/apps/files/run /root/Downloads");
  else return;
  menu_add(MI_SEP, 0, 0, 0);
  menu_add(MI_NORMAL, dock_autohide ? "Turn Hiding Off" : "Turn Hiding On", 0, "shell:dock_autohide");
  float xs[40], sz[40]; dock_layout_live(xs, sz);
  menu_layout(0, 0);
  menu_open_at((int)(xs[i] + sz[i] / 2) - menu.w / 2, dock_top() - 10 - menu.h);
}
static Rect dock_icon_rect_for_app(int app) {
  float xs[40], sz[40]; dock_layout_live(xs, sz);
  for (int i = 0; i < ndock; i++) if (dock[i].kind == DK_APP && dock[i].app == app) { Rect r = {(int)xs[i] + 4, dock_top() + DOCK_PAD + 4, (int)sz[i] - 8, (int)sz[i] * 6 / 10}; return r; }
  Rect r = {SW / 2 - 20, dock_top() + 10, 40, 30}; return r;
}
static void dock_check_trash(void) {
  DIR *d = opendir("/root/.Trash"); int full = 0;
  if (d) { struct dirent *e; while ((e = readdir(d))) if (e->d_name[0] != '.' || (e->d_name[1] && strcmp(e->d_name, ".."))) { if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) { full = 1; break; } } closedir(d); }
  if (full != trash_full) { trash_full = full; dock_relayout(); }
}

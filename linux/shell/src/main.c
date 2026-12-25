/* main.c — startup, event loop with vsync-paced animation frames, input routing, keys, evdev
 * gestures and hardware keys, control FIFO, timers */

/* ------------------------------------------------------------------ shim frame clock (/tmp/.shadowneon) */
struct sn_stats {
  volatile uint32_t seq; uint32_t version, mode, front; uint64_t frames;
  double last_flip_ms, last_damage_ms, last_rotate_ms, last_latency_ms;
  uint64_t rotated_px; double rotate_ms_total, latency_ms_total; uint32_t fallbacks; double period_ms;
};
static const struct sn_stats *sn;
static void sn_open(void) {
  int fd = open("/tmp/.shadowneon", O_RDONLY); if (fd < 0) return;
  void *p = mmap(0, 4096, PROT_READ, MAP_SHARED, fd, 0); close(fd);
  if (p != MAP_FAILED) sn = p;
}
static int sn_read(struct sn_stats *s) {
  if (!sn) return 0;
  for (int i = 0; i < 8; i++) { uint32_t a = sn->seq; __sync_synchronize(); memcpy(s, (const void *)sn, sizeof *s); __sync_synchronize(); if (!(a & 1) && a == sn->seq) return s->period_ms > 5 && s->period_ms < 50; }
  return 0;
}
/* when to start the next animation frame: early enough before a vsync that the shim takes it on that vsync */
static double next_frame_time(double now) {
  struct sn_stats s;
  if (sn_read(&s) && s.last_flip_ms > 0 && now - s.last_flip_ms < 5000) {
    double p = s.period_ms, k = ceil((now + 11 - s.last_flip_ms) / p);
    return s.last_flip_ms + k * p - 11;
  }
  return now + 16.6;
}

/* ------------------------------------------------------------------ hardware keys, gestures (evdev, read alongside X) */
static int ev_touch = -1, ev_keys = -1, ev_pon = -1, ev_hall = -1;
static int t_xmax = 799, t_ymax = 1279;
static struct { int slot, id[10], x[10], y[10]; int count, maxcount; float sx, sy, cx, cy; int fired; int edge; float esy; } tg;
static int asleep;
/* find event devices by name in /proc/bus/input/devices: opening every node would power up sensors (2 s) */
static int open_ev(const char *want) {
  FILE *f = fopen("/proc/bus/input/devices", "r"); if (!f) return -1;
  char l[256], name[128] = ""; int fd = -1;
  while (fgets(l, sizeof l, f)) {
    if (!strncmp(l, "N: Name=\"", 9)) { snprintf(name, sizeof name, "%s", l + 9); name[strcspn(name, "\"")] = 0; }
    else if (!strncmp(l, "H: Handlers=", 12) && !strcmp(name, want)) {
      char *e = strstr(l, "event"); if (e) { char p[32]; snprintf(p, sizeof p, "/dev/input/event%d", atoi(e + 5)); fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC); }
      break;
    }
  }
  fclose(f); return fd;
}
static void evdev_open(void) {
  ev_touch = open_ev("hideep-ts"); ev_keys = open_ev("gpio-keys"); ev_pon = open_ev("qpnp_pon"); ev_hall = open_ev("hall-switch-input");
  if (ev_touch >= 0) {
    struct input_absinfo ai;
    if (!ioctl(ev_touch, EVIOCGABS(ABS_MT_POSITION_X), &ai) && ai.maximum > 0) t_xmax = ai.maximum;
    if (!ioctl(ev_touch, EVIOCGABS(ABS_MT_POSITION_Y), &ai) && ai.maximum > 0) t_ymax = ai.maximum;
  }
  for (int i = 0; i < 10; i++) tg.id[i] = -1;
  LOG("evdev: touch %d (%dx%d) keys %d pon %d hall %d\n", ev_touch, t_xmax, t_ymax, ev_keys, ev_pon, ev_hall);
}
void sleep_display(int on);
static void gesture(int dir) { /* 0 up 1 down 2 left 3 right (three fingers) */
  LOG("gesture %d\n", dir);
  if (asleep || lk.on) return;
  if (dir == 0) { if (!mc.active) mc_open(); }
  else if (dir == 1) { if (mc.active) mc_close(0); else if (lp.open) lp_close(); }
  else { /* switch to the previous / next app in recency order */
    int n = 0, list[32]; for (int i = 0; i < nmru_apps && n < 32; i++) if (app_running(mru_apps[i])) list[n++] = mru_apps[i];
    if (n > 1) app_activate(dir == 2 ? list[1] : list[n - 1]);
  }
}
static void touch_read(void) {
  struct input_event ev[64]; int n;
  while ((n = read(ev_touch, ev, sizeof ev)) > 0) {
    for (int i = 0; i < n / (int)sizeof ev[0]; i++) {
      struct input_event *e = &ev[i];
      if (e->type == EV_ABS) {
        if (e->code == ABS_MT_SLOT) tg.slot = clampi(e->value, 0, 9);
        else if (e->code == ABS_MT_TRACKING_ID) tg.id[tg.slot] = e->value;
        else if (e->code == ABS_MT_POSITION_X) tg.x[tg.slot] = e->value;
        else if (e->code == ABS_MT_POSITION_Y) tg.y[tg.slot] = e->value;
      } else if (e->type == EV_SYN && e->code == SYN_REPORT) {
        int c = 0; float sx = 0, sy = 0;
        for (int s = 0; s < 10; s++) if (tg.id[s] >= 0) { c++; sx += (float)tg.y[s] / t_ymax * SW; sy += (1 - (float)tg.x[s] / t_xmax) * SH; }
        if (c) { sx /= c; sy /= c; }
        /* 1-finger swipe up from bottom edge reveals auto-hidden dock */
        if (c == 1 && tg.count == 0) {
          tg.edge = (dock_autohide && !dock_want_visible() && !asleep && !lk.on && !osk.on && !overlay_open() && sy >= SH - 36);
          tg.esy = sy;
        } else if (c == 1 && tg.edge && tg.esy - sy > 28) {
          tg.edge = 0; dock_reveal(1);
        } else if (c != 1) tg.edge = 0;
        if (c >= 3 && tg.count < 3) { tg.sx = sx; tg.sy = sy; tg.fired = 0; }
        if (c >= 3 && !tg.fired) {
          float dx = sx - tg.sx, dy = sy - tg.sy;
          if (fabsf(dy) > 90 && fabsf(dy) > fabsf(dx)) { gesture(dy < 0 ? 0 : 1); tg.fired = 1; }
          else if (fabsf(dx) > 140) { gesture(dx < 0 ? 2 : 3); tg.fired = 1; }
        }
        tg.count = c;
      }
    }
  }
}
static int vol_step(int d) { set_volume(volume + d, 1); hud_show(0, volume); menubar_render(); return 0; }
static void keys_read(int fd) {
  struct input_event ev[16]; int n;
  while ((n = read(fd, ev, sizeof ev)) > 0)
    for (int i = 0; i < n / (int)sizeof ev[0]; i++) {
      struct input_event *e = &ev[i];
      if (e->type == EV_KEY && e->value) {
        if (prof) LOG("key %d val %d fd %d\n", e->code, e->value, fd);
        if (e->code == KEY_VOLUMEUP && !asleep) vol_step(6);
        else if (e->code == KEY_VOLUMEDOWN && !asleep) vol_step(-6);
        else if (e->code == KEY_POWER && e->value == 1) sleep_display(!asleep);
      } else if (e->type == EV_SW && e->code == SW_LID) sleep_display(e->value);
    }
}
static double wake_t;
void sleep_display(int on) {
  if (on == asleep) return;
  if (on) {
    lock_screen(); dirty = 1; paint(); XSync(dpy, False);
    write_str(sysp("class/graphics/fb0/blank"), "4\n");
    asleep = 1;
    XGrabPointer(dpy, key_sink, False, ButtonPressMask | ButtonReleaseMask | PointerMotionMask, GrabModeAsync, GrabModeAsync, None, None, CurrentTime);
    LOG("sleep\n");
  } else {
    write_str(sysp("class/graphics/fb0/blank"), "0\n");
    asleep = 0; wake_t = now_ms();
    XUngrabPointer(dpy, CurrentTime);
    spawn("/root/fbpan cur 16");
    lock_render(); damage_all();
    LOG("wake\n");
  }
}

/* ------------------------------------------------------------------ keys */
typedef struct { KeySym ks; unsigned mods; int sync; } Grab;
static const Grab grabs[] = {
  {XK_space, ControlMask, 0}, {XK_space, Mod4Mask, 0}, {XK_Tab, ControlMask, 0}, {XK_Tab, ControlMask | ShiftMask, 0}, {XK_Tab, Mod1Mask, 0}, {XK_Tab, Mod1Mask | ShiftMask, 0},
  {XK_q, ControlMask, 1}, {XK_w, ControlMask, 1}, {XK_m, ControlMask, 1}, {XK_h, ControlMask, 1},
  {XK_3, ControlMask | ShiftMask, 0}, {XK_4, ControlMask | ShiftMask, 0}, {XK_Up, ControlMask, 0}, {XK_F3, 0, 0}, {XK_F4, 0, 0}, {XK_F11, 0, 0},
  {XK_q, ControlMask | Mod1Mask, 0}, {XF86XK_AudioRaiseVolume, 0, 0}, {XF86XK_AudioLowerVolume, 0, 0}, {XF86XK_MonBrightnessUp, 0, 0}, {XF86XK_MonBrightnessDown, 0, 0},
};
static void keys_grab(void) {
  unsigned extra[4] = {0, LockMask, Mod2Mask, LockMask | Mod2Mask};
  XUngrabKey(dpy, AnyKey, AnyModifier, root);
  for (unsigned i = 0; i < sizeof grabs / sizeof grabs[0]; i++) {
    KeyCode kc = XKeysymToKeycode(dpy, grabs[i].ks); if (!kc) continue;
    for (int j = 0; j < 4; j++) XGrabKey(dpy, kc, grabs[i].mods | extra[j], root, True, GrabModeAsync, grabs[i].sync ? GrabModeSync : GrabModeAsync);
  }
}
static int front_is_terminal(void) { return focused && (!strncasecmp(focused->cls, "st", 2) || (focused->app >= 0 && !strcmp(apps[focused->app].id, "terminal"))); }
static void on_key(XKeyEvent *e) {
  char txt[16] = ""; KeySym ks = 0;
  int n = XLookupString(e, txt, sizeof txt - 1, &ks, 0); txt[n > 0 ? n : 0] = 0;
  KeySym base = XkbKeycodeToKeysym(dpy, e->keycode, 0, 0);
  unsigned st = e->state & (ControlMask | ShiftMask | Mod1Mask);
  if (asleep) { sleep_display(0); return; }
  if (lk.on) { if (now_ms() - wake_t > 300) unlock_screen(); return; }
  if (sw.open) {
    if (base == XK_Tab) sw_step(st & ShiftMask ? -1 : 1);
    else if (base == XK_Left) sw_step(-1); else if (base == XK_Right) sw_step(1);
    else if (base == XK_Escape) sw_close(0);
    else if (base == XK_Return) sw_close(1);
    return;
  }
  /* global shortcuts */
  if (((st & ControlMask) || (e->state & Mod4Mask)) && base == XK_space) { if (spot.open) { spot_close(); osk_show(0); } else spot_open(0); return; }
  if (((st & ControlMask) || (st & Mod1Mask)) && base == XK_Tab) { sw_open(st & ShiftMask ? -1 : 1); return; }
  if ((st & ControlMask) && (st & ShiftMask) && base == XK_3) { take_screenshot(0); return; }
  if ((st & ControlMask) && (st & ShiftMask) && base == XK_4) { take_screenshot(1); return; }
  if (((st & ControlMask) && base == XK_Up) || base == XK_F3) { mc_toggle(); return; }
  if (base == XK_F4) { launchpad_toggle(); return; }
  if (base == XK_F11) { if (focused) client_set_fullscreen(focused, !focused->fullscreen); return; }
  if ((st & ControlMask) && (st & Mod1Mask) && base == XK_q) { lock_screen(); return; }
  if (base == XF86XK_AudioRaiseVolume) { vol_step(6); return; }
  if (base == XF86XK_AudioLowerVolume) { vol_step(-6); return; }
  if (base == XF86XK_MonBrightnessUp || base == XF86XK_MonBrightnessDown) { set_brightness(bright + (base == XF86XK_MonBrightnessUp ? 16 : -16)); hud_show(1, bright * 100 / bright_max); return; }
  if (spot.open) { spot_key(ks, txt); return; }
  if (lp.open && !lp.closing) {
    if (ks == XK_Escape) { lp_close(); return; }
    size_t l = strlen(lp.q);
    if (ks == XK_BackSpace) { if (l) lp.q[l - 1] = 0; } else if (ks == XK_Return) { if (lp.n) { int a = lp.ids[0]; lp_close(); app_open_or_activate(a, 0); } return; }
    else if (txt[0] >= 0x20 && l < sizeof lp.q - 2) strcat(lp.q, txt);
    lp_render(); return;
  }
  if (mc.active) { if (ks == XK_Escape || ks == XK_Return) mc_close(0); return; }
  if (menu.open || cc.open) { if (ks == XK_Escape) close_overlays(); return; }
  if ((st & ControlMask) && !(st & Mod1Mask)) {
    if (base == XK_q) { if (front_app >= 0) app_quit(front_app); return; }
    if (base == XK_w) { if (focused) client_close(focused); return; }
    if (base == XK_m) { if (focused) client_minimize(focused); return; }
    if (base == XK_h) { if (front_app >= 0) app_hide(front_app); return; }
  }
}
static void on_key_event(XKeyEvent *e) {
  /* sync grabs (Ctrl+Q/W/M/H): terminals keep their control keys */
  KeySym base = XkbKeycodeToKeysym(dpy, e->keycode, 0, 0);
  int syncgrab = (e->state & ControlMask) && !(e->state & (ShiftMask | Mod1Mask)) && (base == XK_q || base == XK_w || base == XK_m || base == XK_h) && e->window == root && !overlay_open();
  if (syncgrab) {
    if (front_is_terminal() && base != XK_q) { XAllowEvents(dpy, ReplayKeyboard, e->time); return; }
    XAllowEvents(dpy, AsyncKeyboard, e->time);
  }
  on_key(e);
}

/* ------------------------------------------------------------------ pointer routing */
static int bar_pressed, modal_pressed, modal_press_inside; static int cc_press_kind; static int menu_slider = -1;
static void modal_press(int x, int y, int button);
static void modal_motion(int x, int y, int pressed);
static void modal_release(int x, int y);
static void bar_press(int x, int y) {
  int i = mb_hit(x, y); if (i < 0) return;
  int kind = mb_items[i].kind;
  if (kind == MB_KBD) { close_overlays(); osk_show(!osk.on); return; }
  if (kind == MB_SPOT) { if (spot.open) spot_close(); else spot_open(1); return; }
  if (kind == MB_CC) { if (cc.open) cc_close(); else cc_open(); return; }
  if (menu.open && mb_open_item == i) { menu_close(); return; }
  close_overlays(); menu_open_bar(i);
}
static void dock_motion(int x, int y, int pressed) {
  if (dock_hidden_fs()) return;
  if (dock_autohide && !dock_want_visible()) { dock_reveal(0); return; }
  if (dock_vis_k < 0.8f) return;
  if (dock_peek && dock_peek_until > 0) dock_peek_until = now_ms() + 5000.0;
  dock_px = x; dock_mag_t = now_ms(); anim_kick();
  int h = dock_hit(x, y);
  if (pressed) { if (dock_press >= 0 && h != dock_press) { dock_press = -1; dock_damage(); } }
  if (h != dock_hover) { dock_hover = h; if (!pressed) dock_label(h); }
}
static void dock_leave(void) {
  dock_px = -1; dock_hover = -1; dock_label(-1); dock_mag_t = now_ms(); anim_kick();
  if (dock_autohide && dock_peek && dock_peek_until == 0) dock_hide_peek();
}
static void dock_press_ev(int x, int y, int button) {
  if (dock_autohide && dock_vis_k < 0.8f) { dock_reveal(1); return; }
  int h = dock_hit(x, y); if (h < 0) return;
  close_overlays();
  if (button == 3) { dock_context(h); return; }
  dock_press = h; dock_press_t = now_ms(); dock_long_fired = 0; dock_label(-1); dock_damage();
}
static void dock_release_ev(int x, int y) {
  int h = dock_hit(x, y), p = dock_press; dock_press = -1; dock_damage();
  if (!dock_long_fired && p >= 0 && h == p) {
    dock_activate(h);
    if (dock_autohide) dock_hide_peek();
  }
  dock_long_fired = 0;
  dock_px = -1; dock_hover = -1; dock_mag_t = now_ms(); anim_kick(); /* touch: no hover afterwards */
}
static void dock_check_long(void) {
  if (dock_press >= 0 && !dock_long_fired && now_ms() - dock_press_t > 550) { dock_long_fired = 1; int p = dock_press; dock_press = -1; dock_damage(); dock_context(p); }
}
static void modal_press(int x, int y, int button) {
  modal_pressed = 1; modal_press_inside = 0;
  if (lk.on) { if (!lk.leaving && now_ms() - wake_t > 300) unlock_screen(); return; }
  if (sw.open) { int i = (x - sw.x - 16) / SW_CELL; if (y >= sw.y && y < sw.y + sw.h && i >= 0 && i < sw.n) { sw.sel = i; sw_close(1); } else sw_close(0); return; }
  if (menu.open) {
    int i = menu_hit(x, y);
    if (i >= 0) { modal_press_inside = 1; menu.sel = i; menu.pressed = 1; if (menu.it[i].type == MI_SLIDER) { menu_slider = i; menu_slider_set(i, x); } else menu_render(); return; }
    int b = mb_hit(x, y);
    if (b >= 0 && menu.from_bar) { if (b == mb_open_item) { menu_close(); return; } menu_close(); bar_press(x, y); return; }
    menu_close(); return;
  }
  if (spot.open) {
    if (x >= spot.x && x < spot.x + spot.w && y >= spot.y && y < spot.y + spot.h) { modal_press_inside = 1; int r = spot_row_at(x, y); if (r >= 0) { spot.sel = r; spot_render(); } else if (y < spot.y + 56) osk_show(1); return; }
    if (y < MB_H && mb_hit(x, y) >= 0 && mb_items[mb_hit(x, y)].kind == MB_SPOT) { spot_close(); osk_show(0); return; }
    spot_close(); osk_show(0); return;
  }
  if (cc.open) {
    if (x >= cc.x && x < cc.x + cc.w && y >= cc.y && y < cc.y + cc.h) { modal_press_inside = 1; cc_press_kind = cc_hit(x, y); if (cc_press_kind == CCH_BRIGHT || cc_press_kind == CCH_VOL) cc_slider(cc_press_kind, x); return; }
    cc_close(); return;
  }
  if (lp.open && !lp.closing) {
    if (y >= 40 && y < 80 && abs(x - SW / 2) < 130) { osk_show(1); return; }
    lp.press = lp_hit(x, y); if (lp.press >= 0) { modal_press_inside = 1; lp_render(); } return;
  }
  if (mc.active) {
    if (mc.closing) return;
    if (y >= dock_top() - 10 && dock_hit(x, y) >= 0) { mc_close(0); dock_press_ev(x, y, button); return; }
    int s = mc_slot_at(x, y); modal_press_inside = s >= 0; mc.hover = s; damage_all();
    return;
  }
}
static void modal_motion(int x, int y, int pressed) {
  if (menu.open) {
    if (menu_slider >= 0 && pressed) { menu_slider_set(menu_slider, x); return; }
    int i = menu_hit(x, y);
    if (i != menu.sel && (i >= 0 || !pressed)) { menu.sel = i; menu_render(); }
    if (y < MB_H && menu.from_bar) { int b = mb_hit(x, y); if (b >= 0 && b != mb_open_item && mb_items[b].kind <= MB_MENU) { menu_close(); menu_open_bar(b); } }
    return;
  }
  if (cc.open && pressed && (cc_press_kind == CCH_BRIGHT || cc_press_kind == CCH_VOL)) { cc_slider(cc_press_kind, x); return; }
  if (spot.open && pressed) { int r = spot_row_at(x, y); if (r >= 0 && r != spot.sel) { spot.sel = r; spot_render(); } return; }
  if (mc.active && !mc.closing) { int s = mc_slot_at(x, y); if (s != mc.hover) { mc.hover = s; damage_all(); } return; }
  if (lp.open && pressed && lp.press >= 0 && lp_hit(x, y) != lp.press) { lp.press = -1; lp_render(); }
}
static void modal_release(int x, int y) {
  int inside = modal_press_inside; modal_pressed = 0;
  if (menu.open) {
    if (menu_slider >= 0) { MenuItem *m = &menu.it[menu_slider]; if (!strcmp(m->action, "slider:volume")) set_volume((int)(m->val * 100 + .5f), 1); menu_slider = -1; return; }
    int i = menu_hit(x, y);
    if (i >= 0 && (inside || now_ms() - menu.t_open > 300)) menu_activate(i);
    return;
  }
  if (spot.open && inside) { int r = spot_row_at(x, y); if (r >= 0 && r == spot.sel) spot_commit(); return; }
  if (cc.open && inside) {
    int k = cc_hit(x, y);
    if (cc_press_kind == CCH_VOL) { set_volume(volume, 1); cc_press_kind = 0; return; }
    if (k == cc_press_kind && k != CCH_BRIGHT) cc_action(k);
    cc_press_kind = 0; return;
  }
  if (lp.open && !lp.closing) {
    int p = lp.press; lp.press = -1;
    if (p >= 0 && lp_hit(x, y) == p) { int a = lp.ids[p]; lp_render(); lp_close(); app_open_or_activate(a, 0); }
    else if (!inside && !(y >= 40 && y < 80 && abs(x - SW / 2) < 130)) { osk_show(0); lp_close(); }
    else if (p >= 0) lp_render();
    return;
  }
  if (mc.active && !mc.closing) {
    int s = mc_slot_at(x, y);
    if (inside && s >= 0 && s == mc.hover) mc_close(mc.s[s].c); else mc_close(0);
  }
}

static void handle_event(XEvent *ev) {
  switch (ev->type) {
    case MapRequest: ev_map_request(&ev->xmaprequest); break;
    case ConfigureRequest: ev_configure_request(&ev->xconfigurerequest); break;
    case CreateNotify:
      if (ev->xcreatewindow.parent == root) cw_add(ev->xcreatewindow.window, 1);
      break;
    case DestroyNotify:
      if (ev->xdestroywindow.event == root) { CW *w = cw_find(ev->xdestroywindow.window); if (w) cw_remove(w); }
      { Client *c = client_of(ev->xdestroywindow.window); if (c && c->win == ev->xdestroywindow.window) unmanage(c, 1); }
      break;
    case UnmapNotify: {
      XUnmapEvent *e = &ev->xunmap;
      if (e->event == root) { CW *w = cw_find(e->window); if (w && w->mapped) { damage_cw(w); w->mapped = 0; if (!w->anim) cw_retain(w); } }
      Client *c = client_of(e->window);
      if (c && c->win == e->window && (e->event == c->frame || (!c->frame && e->event == root) || e->send_event)) {
        if (c->ignore_unmap > 0 && !e->send_event) c->ignore_unmap--;
        else if (!c->minimized || e->send_event) unmanage(c, 0);
      }
      break; }
    case MapNotify:
      if (ev->xmap.event == root) {
        CW *w = cw_find(ev->xmap.window);
        if (w) {
          w->mapped = 1; w->has_content = 0; cw_free_pic(w); cw_body_invalidate(w);
          if (w->override && !w->c) {
            unsigned long n; long *t = get_prop(w->id, A_NET_WM_TYPE, XA_ATOM, &n); w->popup = 0;
            for (unsigned long i = 0; t && i < n; i++) if ((Atom)t[i] == A_NET_TYPE_POPUP || (Atom)t[i] == A_NET_TYPE_DROPDOWN || (Atom)t[i] == A_NET_TYPE_MENU || (Atom)t[i] == A_NET_TYPE_COMBO || (Atom)t[i] == A_NET_TYPE_TOOLTIP) w->popup = 1;
            if (t) XFree(t);
            if (w->id == bar_in || w->id == dock_in || w->id == modal_in || w->id == notif_in || w->id == osk_in || w->id == key_sink || w->id == wm_check) w->ours = 1;
          }
          Client *c = client_of(w->id);
          if (c && c->frame == w->id) { w->c = c; c->cw = w; }
          else if (c && !c->frame && c->win == w->id) { w->c = c; c->cw = w; }
          damage_cw(w);
        }
      }
      break;
    case ConfigureNotify:
      if (ev->xconfigure.event == root) {
        XConfigureEvent *e = &ev->xconfigure; CW *w = cw_find(e->window);
        if (e->window == root) break;
        if (w) {
          int resized = w->w != e->width || w->h != e->height;
          if (w->mapped && !w->anim) damage_cw(w);
          int moved = w->x != e->x || w->y != e->y;
          if (moved && !resized) w->cfg_serial = e->serial;
          w->x = e->x; w->y = e->y; w->w = e->width; w->h = e->height; w->bw = e->border_width;
          if (resized) { if (w->anim) cw_retain(w); else cw_free_pic(w); }
          if (resized || moved) cw_body_invalidate(w);
          int idx = cw_index(w); Window cur_above = idx > 0 ? stack[idx - 1]->id : None;
          if (cur_above != e->above) cw_restack(w, e->above);
          if (w->mapped && !w->anim) damage_cw(w);
        }
      }
      break;
    case ReparentNotify:
      if (ev->xreparent.event == root || ev->xreparent.parent == root) {
        if (ev->xreparent.parent == root) cw_add(ev->xreparent.window, 1);
        else { CW *w = cw_find(ev->xreparent.window); if (w) cw_remove(w); }
      }
      break;
    case CirculateNotify:
      if (ev->xcirculate.event == root) { CW *w = cw_find(ev->xcirculate.window); if (w) cw_restack(w, ev->xcirculate.place == PlaceOnTop ? stack[nstack - 1]->id : None); }
      break;
    case PropertyNotify: ev_property(&ev->xproperty); break;
    case ClientMessage: ev_client_message(&ev->xclient); break;
    case Expose: if (ev->xexpose.count == 0) { Client *c = client_of(ev->xexpose.window); if (c && c->frame == ev->xexpose.window) frame_draw(c); } break;
    case KeyPress: on_key_event(&ev->xkey); break;
    case KeyRelease: {
      KeySym ks = XkbKeycodeToKeysym(dpy, ev->xkey.keycode, 0, 0);
      if (sw.open && (ks == XK_Control_L || ks == XK_Control_R || ks == XK_Alt_L || ks == XK_Alt_R)) sw_close(1);
      break; }
    case ButtonPress: {
      XButtonEvent *e = &ev->xbutton; Window w = e->window;
      if (prof) LOG("press %lx sub %lx at %d,%d button %d\n", w, e->subwindow, e->x_root, e->y_root, e->button);
      if (asleep) break;
      if (w == bar_in) { if (e->button <= 3) { bar_pressed = 1; bar_press(e->x_root, e->y_root); } break; }
      if (w == dock_in) { if (e->button == 1 || e->button == 3) dock_press_ev(e->x_root, e->y_root, e->button); break; }
      if (w == modal_in) { modal_press(e->x_root, e->y_root, e->button); break; }
      if (w == notif_in) { notif_until = now_ms(); anim_kick(); break; }
      if (w == osk_in) { osk_press(e->x_root, e->y_root); break; }
      Client *c = client_of(w);
      if (c && c->frame == w) { if (dock_peek) dock_hide_peek(); if (overlay_open()) close_overlays(); frame_press(c, e); break; }
      if (c && c->win == w) { /* click-to-focus passive grab */ if (dock_peek) dock_hide_peek(); activate(c); XAllowEvents(dpy, ReplayPointer, e->time); break; }
      if (w == root) { if (dock_peek) dock_hide_peek(); close_overlays(); focus(0); }
      break; }
    case ButtonRelease: {
      XButtonEvent *e = &ev->xbutton; Window w = e->window;
      if (drag.kind) { drag_release(e->x_root, e->y_root); break; }
      if (w == bar_in) { if (bar_pressed && menu.open) modal_release(e->x_root, e->y_root); bar_pressed = 0; break; }
      if (w == dock_in) { dock_release_ev(e->x_root, e->y_root); break; }
      if (w == modal_in) { modal_release(e->x_root, e->y_root); break; }
      if (w == osk_in) { osk_release(e->x_root, e->y_root); break; }
      break; }
    case MotionNotify: {
      while (XCheckTypedWindowEvent(dpy, ev->xmotion.window, MotionNotify, ev)) {} /* compress */
      XMotionEvent *e = &ev->xmotion; Window w = e->window; int pressed = (e->state & (Button1Mask | Button3Mask)) != 0;
      if (drag.kind) { drag_motion(e->x_root, e->y_root); break; }
      if (w == bar_in) { if (bar_pressed && menu.open) modal_motion(e->x_root, e->y_root, 1); break; }
      if (w == dock_in) { dock_motion(e->x_root, e->y_root, pressed); break; }
      if (w == modal_in) { modal_motion(e->x_root, e->y_root, pressed); break; }
      if (w == osk_in) { if (pressed && osk.press >= 0) { int k = osk_key_at(e->x_root, e->y_root); if (k >= 0 && k != osk.press) { osk.press = k; osk_pop(k); } } break; }
      Client *c = client_of(w); if (c && c->frame == w) frame_motion(c, e);
      break; }
    case EnterNotify: if (ev->xcrossing.window == dock_in && ev->xcrossing.mode == NotifyNormal && !(ev->xcrossing.state & Button1Mask)) dock_motion(ev->xcrossing.x_root, ev->xcrossing.y_root, 0); break;
    case LeaveNotify:
      if (ev->xcrossing.window == dock_in && ev->xcrossing.mode == NotifyNormal) dock_leave();
      else { Client *c = client_of(ev->xcrossing.window); if (c && c->frame == ev->xcrossing.window && c->tl_hover >= 0) { c->tl_hover = -1; frame_draw(c); } }
      break;
    case MappingNotify: XRefreshKeyboardMapping(&ev->xmapping); keys_grab(); break;
    default:
      if (ev->type == damage_ev + XDamageNotify) on_damage((XDamageNotifyEvent *)ev);
      break;
  }
}

/* ------------------------------------------------------------------ control FIFO */
static int fifo_fd = -1, fifo2_fd = -1;
static void handle_cmd(char *l) {
  l[strcspn(l, "\r\n")] = 0;
  LOG("cmd: %s\n", l);
  char *arg = strchr(l, ' '); if (arg) *arg++ = 0;
  if (!strcmp(l, "home")) { close_overlays(); }
  else if (!strcmp(l, "cc")) { if (cc.open) cc_close(); else cc_open(); }
  else if (!strcmp(l, "lock")) lock_screen();
  else if (!strcmp(l, "unlock")) unlock_screen();
  else if (!strcmp(l, "library") || !strcmp(l, "launchpad")) launchpad_toggle();
  else if (!strcmp(l, "spotlight")) { if (spot.open) spot_close(); else spot_open(arg && !strcmp(arg, "kbd") ? 0 : 1); }
  else if (!strcmp(l, "mc")) mc_toggle();
  else if (!strcmp(l, "switcher")) { if (sw.open) sw_close(1); else sw_open(1); }
  else if (!strcmp(l, "reload")) { load_apps(); dock_load_pins(); dock_relayout(); menubar_render(); }
  else if (!strcmp(l, "launch") && arg) { int a = app_by_id(arg); app_open_or_activate(a, 0); }
  else if (!strcmp(l, "notify") && arg) { char *b = strchr(arg, '|'); if (b) *b++ = 0; notify(arg, b ? b : ""); }
  else if (!strcmp(l, "osk")) osk_show(arg ? (!strcmp(arg, "on") ? 1 : !strcmp(arg, "off") ? 0 : !osk.on) : !osk.on);
  else if (!strcmp(l, "screenshot")) take_screenshot(arg && !strcmp(arg, "window"));
  else if (!strcmp(l, "dark")) set_dark(1);
  else if (!strcmp(l, "light")) set_dark(0);
  else if (!strcmp(l, "dock_autohide")) set_dock_autohide(arg ? (!strcmp(arg, "on") || !strcmp(arg, "1") ? 1 : !strcmp(arg, "off") || !strcmp(arg, "0") ? 0 : !dock_autohide) : !dock_autohide);
  else if (!strcmp(l, "sleep")) sleep_display(1);
  else if (!strcmp(l, "wake")) sleep_display(0);
  else if (!strcmp(l, "action") && arg) run_action(arg);
  else if (!strcmp(l, "menu") && arg) { int i = atoi(arg); if (i >= 0 && i < nmb) { close_overlays(); bar_press(mb_items[i].r.x + 4, 4); } }
  else if (!strcmp(l, "dock") && arg) { int i = atoi(arg); if (i >= 0 && i < ndock) dock_activate(i); }
  else if (!strcmp(l, "minimize")) { if (focused) client_minimize(focused); }
  else if (!strcmp(l, "zoom")) { if (focused) client_zoom(focused, 1); }
  else if (!strcmp(l, "geom") && arg && focused) { int x, y, w, h; if (sscanf(arg, "%d %d %d %d", &x, &y, &w, &h) == 4) { focused->maximized = 0; focused->x = x; focused->y = y; focused->w = w; focused->h = h; apply_geom(focused, 1); } }
  else if (!strcmp(l, "anim")) { anim_speed = arg ? atof(arg) : 1; }
  else if (!strcmp(l, "stats")) {
    FILE *f = fopen("/tmp/mshell.stats", "w");
    if (f) { fprintf(f, "frames %d paint_ms_total %.1f avg %.2f last %.2f clients %d stack %d anim_speed %.2f\n", nframes, paint_ms_total, nframes ? paint_ms_total / nframes : 0, last_paint_ms, nclients, nstack, anim_speed);
      for (int i = 0; i < nclients; i++) fprintf(f, "client %lx app %d '%s' %d,%d %dx%d min %d max %d\n", clients[i]->win, clients[i]->app, clients[i]->title, clients[i]->x, clients[i]->y, clients[i]->w, clients[i]->h, clients[i]->minimized, clients[i]->maximized);
      fclose(f); }
  }
  else if (!strcmp(l, "quit")) exit(0);
}
static void fifo_read(int *fd, const char *path) {
  char buf[1024]; int n = read(*fd, buf, sizeof buf - 1);
  if (n <= 0) { close(*fd); *fd = open(path, O_RDONLY | O_NONBLOCK); return; }
  buf[n] = 0;
  for (char *l = strtok(buf, "\n"); l; l = strtok(0, "\n")) handle_cmd(l);
}
static int ctl(int argc, char **argv) {
  if (argc < 3) { fprintf(stderr, "usage: mshell ctl <cmd> [arg]\n"); return 2; }
  int fd = open(FIFO, O_WRONLY | O_NONBLOCK); if (fd < 0) { fprintf(stderr, "mshell not running\n"); return 1; }
  char b[600]; snprintf(b, sizeof b, "%s%s%s\n", argv[2], argc > 3 ? " " : "", argc > 3 ? argv[3] : "");
  if (argc > 4) { size_t l = strlen(b) - 1; for (int i = 4; i < argc; i++) l += snprintf(b + l, sizeof b - l, " %s", argv[i]); snprintf(b + l, sizeof b - l, "\n"); }
  if (write(fd, b, strlen(b)) < 0) return 1; close(fd); return 0;
}

/* ------------------------------------------------------------------ init */
static void load_assets(void) {
  wall_px = load_rgb(MS "/assets/wallpaper.png", SW, SH);
  if (dark) { u32 *d = load_rgb(MS "/assets/wallpaper-dark.png", SW, SH); if (d) { free(wall_px); wall_px = d; } }
  if (!wall_px) { wall_px = malloc((size_t)SW * SH * 4); for (int i = 0; i < SW * SH; i++) wall_px[i] = 0xFF3A4A8A; }
  u32 *blur = load_rgb(dark ? MS "/assets/wall-blur-dark.png" : MS "/assets/wall-blur.png", SW, SH);
  if (!blur) { blur = malloc((size_t)SW * SH * 4); memcpy(blur, wall_px, (size_t)SW * SH * 4); box_blur(blur, SW, SH, 12); }
  u32 *mcp = load_rgb(dark ? MS "/assets/wall-mc-dark.png" : MS "/assets/wall-mc.png", SW, SH);
  Canvas c = {SW, SH, wall_px}; pic_from_canvas(&wall, &c, 0);
  c.px = blur; pic_from_canvas(&wall_blur, &c, 0);
  if (mcp) { c.px = mcp; pic_from_canvas(&wall_mc, &c, 0); free(mcp); } else { c.px = wall_px; pic_from_canvas(&wall_mc, &c, 0); }
  /* keep only the strips the CPU needs (menu bar and dock glass); everything else is composited on the server */
  free(wall_bar_px); free(wall_dock_px);
  wall_bar_px = malloc((size_t)SW * MB_H * 4); memcpy(wall_bar_px, blur, (size_t)SW * MB_H * 4);
  wall_dock_px = malloc((size_t)SW * DOCK_H * 4); memcpy(wall_dock_px, blur + (size_t)dock_top() * SW, (size_t)SW * DOCK_H * 4);
  free(blur);
  free(wall_px); wall_px = 0; /* the server has it; keep only the blurred copy for glass surfaces */
  load_builtin_pic(&pic_launchpad, "launchpad", DOCK_IC_MAX); load_builtin_pic(&pic_mission, "mission", DOCK_IC_MAX);
  load_builtin_pic(&pic_downloads, "downloads", DOCK_IC_MAX); load_builtin_pic(&pic_trash, "trash", DOCK_IC_MAX); load_builtin_pic(&pic_trash_full, "trash-full", DOCK_IC_MAX);
}
static void shell_init(void) {
  bar_in = mk_input(0, 0, SW, MB_H, IN_MASK);
  dock_in = mk_input(0, dock_top(), SW, DOCK_H, IN_MASK);
  modal_in = mk_input(0, 0, SW, SH, IN_MASK);
  notif_in = mk_input(SW - NOTIF_W - 10, MB_H + 4, NOTIF_W, NOTIF_H, IN_MASK);
  osk_in = mk_input(0, SH - OSK_H, SW, OSK_H, IN_MASK);
  dock_bg_build(); dock_load_pins(); dock_relayout();
  menubar_render(); L_bar.vis = 1;
  update_input_windows();
}

int main(int argc, char **argv) {
  if (argc > 1 && !strcmp(argv[1], "ctl")) return ctl(argc, argv);
  signal(SIGCHLD, SIG_IGN); signal(SIGPIPE, SIG_IGN);
  prof = getenv("MSHELL_PROF") != 0;
  logf_ = fopen("/tmp/mshell.log", "a");
  double t_start = now_ms();
  dirty = 1;
  dpy = XOpenDisplay(0); if (!dpy) { fprintf(stderr, "mshell: cannot open display\n"); return 1; }
  scr = DefaultScreen(dpy); root = RootWindow(dpy, scr); vis = DefaultVisual(dpy, scr); cmap = DefaultColormap(dpy, scr); depth = DefaultDepth(dpy, scr);
  SW = DisplayWidth(dpy, scr); SH = DisplayHeight(dpy, scr);
  int ev, er, ma, mi_;
  if (!XCompositeQueryExtension(dpy, &ev, &er) || !XDamageQueryExtension(dpy, &damage_ev, &damage_err) || !XFixesQueryExtension(dpy, &xfixes_ev, &xfixes_err) || !XRenderQueryExtension(dpy, &ev, &er) || !XTestQueryExtension(dpy, &ev, &er, &ma, &mi_)) {
    fprintf(stderr, "mshell: missing X extensions\n"); return 1;
  }
  XCompositeQueryVersion(dpy, &ma, &mi_); XFixesQueryVersion(dpy, &ma, &mi_); XDamageQueryVersion(dpy, &ma, &mi_);
  LOG("  connected after %.0f ms\n", now_ms() - t_start);
  init_atoms();
  XVisualInfo vi; if (XMatchVisualInfo(dpy, scr, 32, TrueColor, &vi)) { avis = vi.visual; acmap = XCreateColormap(dpy, root, avis, AllocNone); }
  fmt_rgb = XRenderFindVisualFormat(dpy, vis); fmt_argb = XRenderFindStandardFormat(dpy, PictStandardARGB32); fmt_a8 = XRenderFindStandardFormat(dpy, PictStandardA8);
  if (!avis) { fprintf(stderr, "mshell: no 32-bit visual\n"); return 1; }
  { Pixmap p16 = XCreatePixmap(dpy, root, 1, 1, depth), p32 = XCreatePixmap(dpy, root, 1, 1, 32); gc16 = XCreateGC(dpy, p16, 0, 0); gc32 = XCreateGC(dpy, p32, 0, 0); XFreePixmap(dpy, p16); XFreePixmap(dpy, p32); }
  imlib_set_cache_size(0); imlib_set_font_cache_size(0);
  { char a[16]; read_str(UI "/state/appearance", a, sizeof a); dark = !strcmp(a, "dark"); clock24 = read_int(UI "/state/clock24", 0); dock_autohide = read_int(UI "/state/dock_autohide", 0); }
#define PH(x) do { double _t = now_ms(); x; LOG("  init %-16s %6.1f ms\n", #x, now_ms() - _t); } while (0)
  PH(sys_poll(1));
  PH(load_apps());
  PH(wm_init());
  PH(load_assets());
  PH(comp_init());
  PH(shell_init());
  PH(workarea_update());
  PH(wm_adopt_existing());
  dock_vis_k = dock_want_visible() ? 1.f : 0.f; dock_update_input();
  PH(keys_grab());
  PH(evdev_open());
  PH(sn_open());
  mkfifo(FIFO, 0666); fifo_fd = open(FIFO, O_RDONLY | O_NONBLOCK);
  unlink(FIFO_COMPAT); mkfifo(FIFO_COMPAT, 0666); fifo2_fd = open(FIFO_COMPAT, O_RDONLY | O_NONBLOCK);
  if (argc > 1 && !strcmp(argv[1], "--lock")) lock_screen();
  PH(paint(); XSync(dpy, False));
  LOG("mshell up in %.0f ms (%dx%d depth %d, stats page %s)\n", now_ms() - t_start, SW, SH, depth, sn ? "yes" : "no");

  double next_frame = 0, next_poll = now_ms() + 5000, next_slow = now_ms() + 30000, anim_slow_until = 0;
  time_t last_min = time(0) / 60;
  int slow_frames = 0; double last_frame_t = 0;
  int xfd = ConnectionNumber(dpy);
  for (;;) {
    while (XPending(dpy)) { XEvent e; XNextEvent(dpy, &e); handle_event(&e); }
    double now = now_ms();
    dock_check_long();
    if (dock_peek && dock_peek_until > 0 && now >= dock_peek_until && dock_press < 0 && !(menu.open && !menu.from_bar)) dock_hide_peek();
    int animating = anim_count > 0 || anim_wanted;
    if (animating && now >= next_frame) {
      anim_wanted = 0;
      anims_tick(now);
      if (shell_anims_tick(now) || anim_count > 0) anim_wanted = 1;
      paint(); XSync(dpy, False);
      double t = now_ms();
      /* frame-budget guard: if animation frames keep missing ~2 vsyncs, switch animations to instant */
      if (last_frame_t && anim_wanted) { if (t - last_frame_t > 48) slow_frames++; else if (slow_frames > 0) slow_frames--; }
      if (slow_frames >= 6 && anim_speed > 0) { anim_speed = 0; anim_slow_until = t + 20000; slow_frames = 0; LOG("animations too slow: instant mode for 20 s\n"); }
      last_frame_t = anim_wanted ? t : 0;
      next_frame = next_frame_time(t);
      continue;
    } else if (!animating && dirty) { paint(); XFlush(dpy); last_frame_t = 0; }
    if (anim_speed <= 0 && anim_slow_until && now > anim_slow_until) { anim_speed = 1; anim_slow_until = 0; }
    /* timers */
    if (time(0) / 60 != last_min) { last_min = time(0) / 60; menubar_render(); if (lk.on && !lk.leaving) lock_render(); }
    if (now >= next_poll) {
      next_poll = now + 5000;
      if (sys_poll(0)) { menubar_render(); if (cc.open) cc_render(); }
      struct stat st; if (!stat(UI "/apps.json", &st) && st.st_mtime != apps_mtime) { load_apps(); dock_relayout(); }
      static int starting_seen; int s = 0; for (int i = 0; i < napps; i++) if (apps[i].pid > 0 && now - apps[i].t_launch < 13000) s = 1;
      if (s || starting_seen) dock_relayout(); starting_seen = s;
    }
    if (now >= next_slow) { next_slow = now + 30000; dock_check_trash(); }
    if (vol_pending >= 0 && now - vol_last_set > 120) set_volume(vol_pending, 1);
    XFlush(dpy);
    if (XPending(dpy)) continue;
    struct pollfd pf[7]; int np = 0;
    pf[np].fd = xfd; pf[np++].events = POLLIN;
    if (fifo_fd >= 0) { pf[np].fd = fifo_fd; pf[np++].events = POLLIN; }
    if (fifo2_fd >= 0) { pf[np].fd = fifo2_fd; pf[np++].events = POLLIN; }
    if (ev_touch >= 0) { pf[np].fd = ev_touch; pf[np++].events = POLLIN; }
    if (ev_keys >= 0) { pf[np].fd = ev_keys; pf[np++].events = POLLIN; }
    if (ev_pon >= 0) { pf[np].fd = ev_pon; pf[np++].events = POLLIN; }
    if (ev_hall >= 0) { pf[np].fd = ev_hall; pf[np++].events = POLLIN; }
    int timeout;
    if (anim_count > 0 || anim_wanted) timeout = (int)fmax(0, next_frame - now_ms());
    else {
      double nm = (60 - time(0) % 60) * 1000.0; double tt = fmin(nm, next_poll - now);
      if (dock_press >= 0) tt = fmin(tt, 50); if (vol_pending >= 0) tt = fmin(tt, 130);
      if (dock_peek && dock_peek_until > 0) tt = fmin(tt, fmax(50, dock_peek_until - now));
      timeout = (int)fmax(1, tt);
    }
    if (poll(pf, np, timeout) > 0) {
      for (int i = 1; i < np; i++) {
        if (!(pf[i].revents & (POLLIN | POLLHUP))) continue;
        if (pf[i].fd == fifo_fd) fifo_read(&fifo_fd, FIFO);
        else if (pf[i].fd == fifo2_fd) fifo_read(&fifo2_fd, FIFO_COMPAT);
        else if (pf[i].fd == ev_touch) touch_read();
        else keys_read(pf[i].fd);
      }
    }
  }
}

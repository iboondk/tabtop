/* apps.c — app registry (/root/ui/apps.json), icons, window -> app matching, launching */

typedef struct {
  char id[48], name[64], icon[200], exec[300], cat[32];
  int pid; double t_launch;
  Pic dock;              /* DOCK_IC_MAX premultiplied icon with soft shadow (scaled by XRender in the dock) */
  u32 *ic[4]; int ics[4]; /* CPU copies at a few sizes */
  double bounce_t0;      /* launch bounce start (0 = none) */
  J menus; int menus_loaded;
  int virt;              /* not in apps.json (window of an unknown program) */
} App;
static App apps[MAXAPPS]; static int napps; static time_t apps_mtime;

static int app_by_id(const char *id) { for (int i = 0; i < napps; i++) if (!strcmp(apps[i].id, id)) return i; return -1; }

/* squircle-masked icon, S px, with ~6% padding and a soft shadow (macOS Big Sur grid) */
static u32 *make_icon(App *a, int S, int shadow) {
  char p[300]; u32 *src = 0; int pad = shadow ? (int)(S * .07f + .5f) : 0, I = S - 2 * pad;
  const char *cands[4] = {a->icon[0] == '/' ? a->icon : 0, 0, 0, 0};
  char p1[300], p2[300], p3[300];
  snprintf(p1, sizeof p1, UI "/icons/%s.png", a->id); cands[1] = p1;
  snprintf(p2, sizeof p2, MS "/icons/%s.png", a->id); cands[2] = p2;
  snprintf(p3, sizeof p3, "/opt/apps/%s/icon.png", a->id); cands[3] = p3;
  for (int i = 0; i < 4 && !src; i++) if (cands[i]) src = load_scaled(cands[i], I, 0);
  (void)p;
  u32 *px = calloc((size_t)S * S, 4);
  if (!src) { /* placeholder: tinted squircle with the initial */
    src = calloc((size_t)I * I, 4);
    unsigned h = 5381; for (const char *c = a->id; *c; c++) h = h * 33 + *c;
    u32 c1 = RGBA(90 + h % 120, 110 + (h >> 8) % 100, 160 + (h >> 16) % 90, 255);
    for (int i = 0; i < I * I; i++) src[i] = c1;
  }
  int opaque_corners = CA(src[1 * I + 1]) > 200;
  Canvas c = {S, S, px};
  if (shadow) shadow_rr(&c, pad + 1, pad + 2, I - 2, I - 2, I * .225f, S * .03f + .6f, .30f);
  float hs = I / 2.f;
  for (int y = 0; y < I; y++) for (int x = 0; x < I; x++) {
    u32 q = src[y * I + x]; float cov = 1;
    if (opaque_corners) {
      float dx = fabsf(x + .5f - hs) / hs, dy = fabsf(y + .5f - hs) / hs;
      float k = powf(powf(dx, 5) + powf(dy, 5), .2f);
      cov = clampf(.5f - (k - 1) * hs, 0, 1);
    }
    if (cov <= 0) continue;
    int k8 = (int)(cov * 256);
    u32 s = RGBA(CR(q) * k8 >> 8, CG(q) * k8 >> 8, CB(q) * k8 >> 8, CA(q) * k8 >> 8);
    px_over_pm(&px[(y + pad) * S + x + pad], s, 1);
  }
  free(src);
  return px;
}
static u32 *app_icon(App *a, int S) {
  for (int i = 0; i < 4; i++) if (a->ic[i] && a->ics[i] == S) return a->ic[i];
  int slot = 0; for (int i = 0; i < 4; i++) if (!a->ic[i]) { slot = i; break; }
  if (a->ic[slot]) free(a->ic[slot]);
  a->ic[slot] = make_icon(a, S, S >= 40); a->ics[slot] = S;
  return a->ic[slot];
}
static Picture app_dock_pic(App *a) {
  if (!a->dock.pic) {
    u32 *px = make_icon(a, DOCK_IC_MAX, 1);
    Canvas c = {DOCK_IC_MAX, DOCK_IC_MAX, px}; pic_from_canvas(&a->dock, &c, 1); free(px);
    XRenderSetPictureFilter(dpy, a->dock.pic, "bilinear", 0, 0);
  }
  return a->dock.pic;
}
static void app_free_icons(App *a) { for (int i = 0; i < 4; i++) { free(a->ic[i]); a->ic[i] = 0; } pic_free(&a->dock); }

static void load_apps(void) {
  struct stat st; if (!stat(UI "/apps.json", &st)) apps_mtime = st.st_mtime;
  J root_j; memset(&root_j, 0, sizeof root_j);
  App old[MAXAPPS]; int oldn = napps; memcpy(old, apps, sizeof(App) * napps);
  napps = 0;
  if (j_load(UI "/apps.json", &root_j)) {
    J *arr = root_j.t == 4 ? &root_j : j_get(&root_j, "apps");
    for (int i = 0; arr && i < arr->na && napps < MAXAPPS; i++) {
      J *o = &arr->a[i]; if (o->t != 5) continue;
      App a; memset(&a, 0, sizeof a);
      snprintf(a.id, sizeof a.id, "%s", j_str(o, "id", ""));
      snprintf(a.name, sizeof a.name, "%s", j_str(o, "name", a.id));
      snprintf(a.icon, sizeof a.icon, "%s", j_str(o, "icon", ""));
      snprintf(a.exec, sizeof a.exec, "%s", j_str(o, "exec", ""));
      snprintf(a.cat, sizeof a.cat, "%s", j_str(o, "category", ""));
      if (!a.id[0] || !a.exec[0]) continue;
      if (!strcmp(a.id, "keyboard")) continue; /* the shell has its own keyboard (menu bar / Control Center) */
      apps[napps++] = a;
    }
    j_free(&root_j);
  }
  if (!napps) { App a; memset(&a, 0, sizeof a); strcpy(a.id, "terminal"); strcpy(a.name, "Terminal"); strcpy(a.exec, "st"); apps[napps++] = a; }
  /* keep runtime state + icons of apps that still exist */
  for (int j = 0; j < oldn; j++) {
    int i = app_by_id(old[j].id);
    if (i >= 0 && !old[j].virt) { apps[i].pid = old[j].pid; apps[i].t_launch = old[j].t_launch; if (!strcmp(apps[i].icon, old[j].icon)) { memcpy(apps[i].ic, old[j].ic, sizeof old[j].ic); memcpy(apps[i].ics, old[j].ics, sizeof old[j].ics); apps[i].dock = old[j].dock; } else app_free_icons(&old[j]); apps[i].menus = old[j].menus; apps[i].menus_loaded = old[j].menus_loaded; }
    else if (old[j].virt && napps < MAXAPPS) apps[napps++] = old[j];
    else { app_free_icons(&old[j]); j_free(&old[j].menus); }
  }
}
/* pseudo app for windows that are not in apps.json */
static int app_virtual(const char *cls, const char *title) {
  const char *key = cls[0] ? cls : title;
  for (int i = 0; i < napps; i++) if (apps[i].virt && !strcmp(apps[i].id, key)) return i;
  if (napps >= MAXAPPS) return -1;
  App *a = &apps[napps]; memset(a, 0, sizeof *a); a->virt = 1;
  snprintf(a->id, sizeof a->id, "%s", key); snprintf(a->name, sizeof a->name, "%s", key);
  char *dot = strchr(a->name, '.'); if (dot && dot != a->name) *dot = 0;
  if (a->name[0] >= 'a' && a->name[0] <= 'z') a->name[0] -= 32;
  if (!strcasecmp(a->name, "netsurf-gtk3") || !strcasecmp(a->name, "Netsurf-gtk3")) snprintf(a->name, sizeof a->name, "NetSurf");
  if (!strcasecmp(key, "st-256color") || !strcasecmp(key, "st")) snprintf(a->name, sizeof a->name, "Terminal");
  return napps++;
}

/* window -> app: launched pid (or an ancestor), WM_CLASS == id, exact command line, unique path token, class heuristics */
static int pid_ppid(int pid) {
  char p[64], b[512]; snprintf(p, sizeof p, "/proc/%d/stat", pid); FILE *f = fopen(p, "r"); if (!f) return 0;
  int n = fread(b, 1, sizeof b - 1, f); fclose(f); if (n <= 0) return 0; b[n] = 0;
  char *e = strrchr(b, ')'); int pp = 0; if (e && sscanf(e + 2, "%*c %d", &pp) == 1) return pp; return 0;
}
static int cmdline_of(int pid, char *out, int max) {
  char p[64]; snprintf(p, sizeof p, "/proc/%d/cmdline", pid); FILE *f = fopen(p, "r"); if (!f) return 0;
  int n = fread(out, 1, max - 1, f); fclose(f); if (n <= 0) return 0;
  for (int i = 0; i < n; i++) if (!out[i]) out[i] = ' ';
  while (n > 0 && out[n - 1] == ' ') n--; out[n] = 0; return n;
}
static int match_app(const char *cls, const char *inst, int pid) {
  for (int i = 0; i < napps; i++) if (!apps[i].virt && (!strcasecmp(apps[i].id, cls) || !strcasecmp(apps[i].id, inst))) return i;
  if (pid > 1) {
    for (int p = pid, d = 0; p > 1 && d < 8; d++, p = pid_ppid(p))
      for (int i = 0; i < napps; i++) if (apps[i].pid == p && !apps[i].virt) return i;
    char cmd[512];
    if (cmdline_of(pid, cmd, sizeof cmd)) {
      int best = -1; size_t bl = 0;
      for (int i = 0; i < napps; i++) {
        if (apps[i].virt) continue;
        char ex[300]; snprintf(ex, sizeof ex, "%s", apps[i].exec);
        for (char *t = strtok(ex, " '\""); t; t = strtok(0, " '\"")) {
          if (!strchr(t, '/') || !strncmp(t, "/usr/", 5) || !strncmp(t, "/bin/", 5) || strlen(t) <= bl) continue;
          char dir[300]; snprintf(dir, sizeof dir, "%s", t); char *sl = strrchr(dir, '/'); if (sl && sl != dir) *sl = 0; /* /opt/apps/x/run -> /opt/apps/x */
          if (!strstr(cmd, t) && !strstr(cmd, dir)) continue;
          int uniq = 1; for (int j = 0; j < napps; j++) if (j != i && strstr(apps[j].exec, dir)) uniq = 0;
          if (uniq) { best = i; bl = strlen(t); }
        }
      }
      if (best >= 0) return best;
    }
  }
  for (int i = 0; i < napps; i++) if (!apps[i].virt && (!strcasecmp(apps[i].name, cls))) return i;
  /* "st" exec matches class st-256color; netsurf etc. */
  int hit = -1, nhit = 0;
  for (int i = 0; i < napps; i++) {
    if (apps[i].virt) continue;
    char ex[64]; sscanf(apps[i].exec, "%63s", ex); char *b = strrchr(ex, '/'); b = b ? b + 1 : ex;
    size_t bl = strlen(b);
    if (bl && (!strcasecmp(b, cls) || (!strncasecmp(b, cls, bl) && (cls[bl] == '-' || cls[bl] == '.')))) { hit = i; nhit++; }
  }
  if (nhit == 1) return hit;
  if (!strncasecmp(cls, "st", 2) && (cls[2] == 0 || cls[2] == '-')) { int t = app_by_id("terminal"); if (t >= 0) return t; }
  if (!strncasecmp(cls, "netsurf", 7) || !strncasecmp(inst, "netsurf", 7)) { int t = app_by_id("browser"); if (t >= 0) return t; }
  return -1;
}

static void spawn(const char *cmd) {
  pid_t p = fork();
  if (p == 0) {
    setsid(); for (int fd = 3; fd < 256; fd++) close(fd);
    int nul = open("/dev/null", O_RDWR); if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
    execl("/bin/sh", "sh", "-c", cmd, (char *)0); _exit(127);
  }
}
static void app_spawn(int ai, const char *arg) {
  App *a = &apps[ai]; if (a->virt) return;
  a->t_launch = now_ms(); a->bounce_t0 = now_ms();
  pid_t p = fork();
  if (p == 0) {
    setsid(); for (int fd = 3; fd < 256; fd++) close(fd);
    int nul = open("/dev/null", O_RDWR); if (nul >= 0) dup2(nul, 0);
    char log[128]; snprintf(log, sizeof log, "/tmp/app-%s.log", a->id);
    int lf = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644); if (lf >= 0) { dup2(lf, 1); dup2(lf, 2); }
    char cmd[700]; snprintf(cmd, sizeof cmd, "exec %s%s%s", a->exec, arg ? " " : "", arg ? arg : "");
    execl("/bin/sh", "sh", "-c", cmd, (char *)0); _exit(127);
  }
  a->pid = p;
  LOG("launch %s pid %d at %.0f\n", a->id, p, a->t_launch);
}

/* menus.json of an app (or null) */
static J *app_menus(int ai) {
  if (ai < 0) return 0;
  App *a = &apps[ai];
  if (!a->menus_loaded) {
    a->menus_loaded = 1; char p[300]; snprintf(p, sizeof p, "/opt/apps/%s/menus.json", a->id);
    if (!a->virt) j_load(p, &a->menus);
  }
  J *m = j_get(&a->menus, "menus");
  return m && m->t == 4 ? m : 0;
}

/*
 * mshell — macOS-style laptop desktop for the Yoga Tab 3 (1280x800 RGB565, Xorg fbdev + libshadowneon).
 * One process = reparenting window manager + XRender compositor + shell UI (menu bar, dock, menus,
 * Spotlight, Launchpad, Control Center, Mission Control, app switcher, notifications, on-screen keyboard,
 * lock screen). Unity build: mshell.c includes every part. See build.sh.
 *
 * Performance rules (see build/perf/DISPLAY.md): every damaged pixel costs a 3.8 ns/px rotation in the X
 * server's display path, so the compositor repaints only damaged regions, paints opaque windows with SRC
 * copies (0.8 ns/px) top-down with occlusion culling, keeps alpha blending to small areas (shadows are
 * 9-slice strips, rounded corners are 4 small masked composites), and the shell UI is drawn from
 * pre-rendered server-side pictures. Animations run on wall time and are paced to the panel's vsync via
 * the shim's stats page (/tmp/.shadowneon); they fall back to instant when frames get too slow.
 */
#define _GNU_SOURCE
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/Xatom.h>
#include <X11/Xproto.h>
#include <X11/keysym.h>
#include <X11/XF86keysym.h>
#include <X11/XKBlib.h>
#include <X11/cursorfont.h>
#include <X11/extensions/shape.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/Xdamage.h>
#include <X11/extensions/Xfixes.h>
#include <X11/extensions/Xrender.h>
#include <X11/extensions/XTest.h>
#include <X11/Xcursor/Xcursor.h>
#include <X11/Xft/Xft.h>
#include <Imlib2.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <math.h>
#include <time.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <errno.h>
#include <poll.h>
#include <dirent.h>
#include <ctype.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <linux/input.h>
#include <linux/wireless.h>

#define UI "/root/ui"
#define MS "/root/shell"
#define FIFO "/tmp/mshell.fifo"
#define FIFO_COMPAT "/tmp/tshell.fifo"

typedef uint32_t u32;
typedef uint16_t u16;

/* ------------------------------------------------------------------ metrics (px; 1280x800 at ~149 ppi) */
#define MB_H 30          /* menu bar */
#define TB_H 32          /* window title bar */
#define WIN_R 10         /* window corner radius */
#define MARGIN 20        /* invisible resize border around windows (touch-friendly) */
#define DOCK_IC 54       /* dock icon size at rest */
#define DOCK_IC_MAX 80   /* magnified */
#define DOCK_PAD 8
#define DOCK_GAP 8
#define DOCK_BOTTOM 6
#define DOCK_H (DOCK_IC + 2 * DOCK_PAD)
#define MAXC 96
#define MAXW 256
#define MAXAPPS 96

#define CA(p) ((p) >> 24)
#define CR(p) (((p) >> 16) & 255)
#define CG(p) (((p) >> 8) & 255)
#define CB(p) ((p) & 255)
#define RGBA(r, g, b, a) (((u32)(a) << 24) | ((u32)(r) << 16) | ((u32)(g) << 8) | (u32)(b))

static Display *dpy; static int scr; static Window root; static Visual *vis; static Colormap cmap; static int depth;
static int SW = 1280, SH = 800;
static Visual *avis; static Colormap acmap; /* 32-bit ARGB visual for translucent layers */
static XRenderPictFormat *fmt_rgb, *fmt_argb, *fmt_a8;
static GC gc16, gc32;
static int dark; /* appearance */
static int prof; /* MSHELL_PROF=1: timing logs */
static FILE *logf_;
#define LOG(...) do { if (logf_) { fprintf(logf_, __VA_ARGS__); fflush(logf_); } } while (0)

static double now_ms(void) { struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts); return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6; }
static int clampi(int v, int a, int b) { return v < a ? a : v > b ? b : v; }
static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }
static int mini(int a, int b) { return a < b ? a : b; }
static int maxi(int a, int b) { return a > b ? a : b; }
static float ease_out(float t) { t = clampf(t, 0, 1); return 1 - (1 - t) * (1 - t) * (1 - t); }
static float ease_io(float t) { t = clampf(t, 0, 1); return t < .5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2; }
/* critically-damped-ish spring with a little overshoot (macOS window/dock feel) */
static float spring(float t) { t = clampf(t, 0, 1); return 1 - expf(-6.5f * t) * cosf(4.2f * t); }

typedef struct { int x, y, w, h; } Rect;
static int r_hit(Rect r, int x, int y) { return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h; }
static Rect r_union(Rect a, Rect b) {
  if (a.w <= 0 || a.h <= 0) return b; if (b.w <= 0 || b.h <= 0) return a;
  int x0 = mini(a.x, b.x), y0 = mini(a.y, b.y), x1 = maxi(a.x + a.w, b.x + b.w), y1 = maxi(a.y + a.h, b.y + b.h);
  Rect r = {x0, y0, x1 - x0, y1 - y0}; return r;
}
static int r_isect(Rect a, Rect b) { return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h; }

/* ------------------------------------------------------------------ atoms */
static Atom A_WM_PROTOCOLS, A_WM_DELETE, A_WM_TAKE_FOCUS, A_WM_STATE, A_WM_CHANGE_STATE, A_UTF8,
  A_NET_SUPPORTED, A_NET_CHECK, A_NET_CLIENT_LIST, A_NET_CLIENT_LIST_STACKING, A_NET_ACTIVE, A_NET_CLOSE,
  A_NET_WM_NAME, A_NET_WM_PID, A_NET_WM_STATE, A_NET_STATE_MAXV, A_NET_STATE_MAXH, A_NET_STATE_FS, A_NET_STATE_HIDDEN,
  A_NET_STATE_ABOVE, A_NET_STATE_MODAL, A_NET_STATE_SKIP_TB, A_NET_STATE_SKIP_PG, A_NET_STATE_DEMANDS_ATTENTION,
  A_NET_WM_TYPE, A_NET_TYPE_NORMAL, A_NET_TYPE_DIALOG, A_NET_TYPE_UTILITY, A_NET_TYPE_SPLASH, A_NET_TYPE_DOCK,
  A_NET_TYPE_DESKTOP, A_NET_TYPE_TOOLBAR, A_NET_TYPE_MENU, A_NET_TYPE_POPUP, A_NET_TYPE_DROPDOWN, A_NET_TYPE_TOOLTIP,
  A_NET_TYPE_NOTIFICATION, A_NET_TYPE_COMBO, A_NET_WORKAREA, A_NET_FRAME_EXTENTS, A_NET_REQ_FRAME_EXTENTS,
  A_NET_NUMBER_OF_DESKTOPS, A_NET_CURRENT_DESKTOP, A_NET_WM_DESKTOP, A_NET_DESKTOP_GEOMETRY, A_NET_DESKTOP_VIEWPORT,
  A_NET_MOVERESIZE, A_NET_MOVERESIZE_WINDOW, A_NET_STRUT, A_NET_STRUT_PARTIAL, A_NET_WM_ICON, A_NET_CM_S0,
  A_MOTIF_HINTS, A_NET_WM_ALLOWED_ACTIONS, A_NET_WM_WINDOW_OPACITY, A_MS_OSK, A_NET_SHOWING_DESKTOP;

static void init_atoms(void) {
#define AT(v, n) v = XInternAtom(dpy, n, False)
  AT(A_WM_PROTOCOLS, "WM_PROTOCOLS"); AT(A_WM_DELETE, "WM_DELETE_WINDOW"); AT(A_WM_TAKE_FOCUS, "WM_TAKE_FOCUS");
  AT(A_WM_STATE, "WM_STATE"); AT(A_WM_CHANGE_STATE, "WM_CHANGE_STATE"); AT(A_UTF8, "UTF8_STRING");
  AT(A_NET_SUPPORTED, "_NET_SUPPORTED"); AT(A_NET_CHECK, "_NET_SUPPORTING_WM_CHECK"); AT(A_NET_CLIENT_LIST, "_NET_CLIENT_LIST");
  AT(A_NET_CLIENT_LIST_STACKING, "_NET_CLIENT_LIST_STACKING"); AT(A_NET_ACTIVE, "_NET_ACTIVE_WINDOW"); AT(A_NET_CLOSE, "_NET_CLOSE_WINDOW");
  AT(A_NET_WM_NAME, "_NET_WM_NAME"); AT(A_NET_WM_PID, "_NET_WM_PID"); AT(A_NET_WM_STATE, "_NET_WM_STATE");
  AT(A_NET_STATE_MAXV, "_NET_WM_STATE_MAXIMIZED_VERT"); AT(A_NET_STATE_MAXH, "_NET_WM_STATE_MAXIMIZED_HORZ");
  AT(A_NET_STATE_FS, "_NET_WM_STATE_FULLSCREEN"); AT(A_NET_STATE_HIDDEN, "_NET_WM_STATE_HIDDEN"); AT(A_NET_STATE_ABOVE, "_NET_WM_STATE_ABOVE");
  AT(A_NET_STATE_MODAL, "_NET_WM_STATE_MODAL"); AT(A_NET_STATE_SKIP_TB, "_NET_WM_STATE_SKIP_TASKBAR"); AT(A_NET_STATE_SKIP_PG, "_NET_WM_STATE_SKIP_PAGER");
  AT(A_NET_STATE_DEMANDS_ATTENTION, "_NET_WM_STATE_DEMANDS_ATTENTION");
  AT(A_NET_WM_TYPE, "_NET_WM_WINDOW_TYPE"); AT(A_NET_TYPE_NORMAL, "_NET_WM_WINDOW_TYPE_NORMAL"); AT(A_NET_TYPE_DIALOG, "_NET_WM_WINDOW_TYPE_DIALOG");
  AT(A_NET_TYPE_UTILITY, "_NET_WM_WINDOW_TYPE_UTILITY"); AT(A_NET_TYPE_SPLASH, "_NET_WM_WINDOW_TYPE_SPLASH"); AT(A_NET_TYPE_DOCK, "_NET_WM_WINDOW_TYPE_DOCK");
  AT(A_NET_TYPE_DESKTOP, "_NET_WM_WINDOW_TYPE_DESKTOP"); AT(A_NET_TYPE_TOOLBAR, "_NET_WM_WINDOW_TYPE_TOOLBAR"); AT(A_NET_TYPE_MENU, "_NET_WM_WINDOW_TYPE_MENU");
  AT(A_NET_TYPE_POPUP, "_NET_WM_WINDOW_TYPE_POPUP_MENU"); AT(A_NET_TYPE_DROPDOWN, "_NET_WM_WINDOW_TYPE_DROPDOWN_MENU"); AT(A_NET_TYPE_TOOLTIP, "_NET_WM_WINDOW_TYPE_TOOLTIP");
  AT(A_NET_TYPE_NOTIFICATION, "_NET_WM_WINDOW_TYPE_NOTIFICATION"); AT(A_NET_TYPE_COMBO, "_NET_WM_WINDOW_TYPE_COMBO");
  AT(A_NET_WORKAREA, "_NET_WORKAREA"); AT(A_NET_FRAME_EXTENTS, "_NET_FRAME_EXTENTS"); AT(A_NET_REQ_FRAME_EXTENTS, "_NET_REQUEST_FRAME_EXTENTS");
  AT(A_NET_NUMBER_OF_DESKTOPS, "_NET_NUMBER_OF_DESKTOPS"); AT(A_NET_CURRENT_DESKTOP, "_NET_CURRENT_DESKTOP"); AT(A_NET_WM_DESKTOP, "_NET_WM_DESKTOP");
  AT(A_NET_DESKTOP_GEOMETRY, "_NET_DESKTOP_GEOMETRY"); AT(A_NET_DESKTOP_VIEWPORT, "_NET_DESKTOP_VIEWPORT");
  AT(A_NET_MOVERESIZE, "_NET_WM_MOVERESIZE"); AT(A_NET_MOVERESIZE_WINDOW, "_NET_MOVERESIZE_WINDOW");
  AT(A_NET_STRUT, "_NET_WM_STRUT"); AT(A_NET_STRUT_PARTIAL, "_NET_WM_STRUT_PARTIAL"); AT(A_NET_WM_ICON, "_NET_WM_ICON");
  AT(A_NET_CM_S0, "_NET_WM_CM_S0"); AT(A_MOTIF_HINTS, "_MOTIF_WM_HINTS"); AT(A_NET_WM_ALLOWED_ACTIONS, "_NET_WM_ALLOWED_ACTIONS");
  AT(A_NET_WM_WINDOW_OPACITY, "_NET_WM_WINDOW_OPACITY"); AT(A_MS_OSK, "_MSHELL_OSK"); AT(A_NET_SHOWING_DESKTOP, "_NET_SHOWING_DESKTOP");
#undef AT
}

/* ------------------------------------------------------------------ forward declarations */
typedef struct Client Client;
typedef struct CW CW;
static void damage_rect(int x, int y, int w, int h);
static void damage_all(void);
static void schedule_paint(void);
static void anim_kick(void);
static void shell_frontmost_changed(void);
static void menubar_render(void);
static void dock_relayout(void);
static void dock_damage(void);
static void spawn(const char *cmd);
static void notify(const char *title, const char *body);
static void osk_show(int on);
static int overlay_open(void);
static void close_overlays(void);
static void workarea_update(void);
static Rect dock_icon_rect_for_app(int app);
static void update_input_windows(void);
static void load_assets(void);
static int dock_autohide;
static int mc_is_active(void);
static void dock_update_input(void);
static void dock_reveal(int from_touch);
static void dock_hide_peek(void);
static void set_dock_autohide(int on);

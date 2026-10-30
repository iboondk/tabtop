/* gtkscroll: realistic scrolling load. A 1000x700 GTK window with a 3000-line text view is scrolled by
   SCROLL_STEP px (default 12) on every frame-clock tick for 180 ticks, like a kinetic finger scroll.
   Prints tick pacing (ms between ticks) and its own CPU; the Xorg side is measured by the caller.
   gcc -O2 -o gtkscroll gtkscroll.c $(pkg-config --cflags --libs gtk+-3.0) */
#include <gtk/gtk.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <time.h>
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static GtkAdjustment *adj; static int ticks, N = 180, step = 12, started; static double t0, tl, mx, *dt;
static double cpu(void) { struct rusage u; getrusage(RUSAGE_SELF, &u); return u.ru_utime.tv_sec * 1e3 + u.ru_utime.tv_usec / 1e3 + u.ru_stime.tv_sec * 1e3 + u.ru_stime.tv_usec / 1e3; }
static double c0;
static int cmp(const void *a, const void *b) { double x = *(double *)a, y = *(double *)b; return x < y ? -1 : x > y; }
static gboolean tick(GtkWidget *w, GdkFrameClock *fc, gpointer u) {
  if (!started) return G_SOURCE_CONTINUE;
  double t = now();
  if (ticks == 0) { t0 = t; c0 = cpu(); }
  else dt[ticks - 1] = t - tl;
  tl = t;
  if (ticks == N) {
    double wall = t - t0, c = cpu() - c0; qsort(dt, N, sizeof *dt, cmp);
    g_print("scroll %d ticks x %d px: wall %.0f ms (%.1f fps), tick interval med %.1f p90 %.1f max %.1f ms, app CPU %.0f ms\n",
            N, step, wall, N * 1000.0 / wall, dt[N / 2], dt[N * 9 / 10], dt[N - 1], c);
    gtk_main_quit(); return G_SOURCE_REMOVE;
  }
  double v = gtk_adjustment_get_value(adj) + step;
  if (v > gtk_adjustment_get_upper(adj) - gtk_adjustment_get_page_size(adj)) v = 0;
  gtk_adjustment_set_value(adj, v);
  ticks++;
  return G_SOURCE_CONTINUE;
}
static gboolean go(gpointer u) { started = 1; return G_SOURCE_REMOVE; }
int main(int c, char **v) {
  gtk_init(&c, &v);
  if (getenv("SCROLL_STEP")) step = atoi(getenv("SCROLL_STEP"));
  if (getenv("SCROLL_N")) N = atoi(getenv("SCROLL_N"));
  dt = calloc(N + 1, sizeof *dt);
  GtkWidget *w = gtk_window_new(GTK_WINDOW_TOPLEVEL), *sw = gtk_scrolled_window_new(0, 0), *tv = gtk_text_view_new();
  gtk_window_set_title(GTK_WINDOW(w), "gtkscroll"); gtk_window_set_default_size(GTK_WINDOW(w), 1000, 700);
  GString *s = g_string_new(0);
  for (int i = 0; i < 3000; i++) g_string_append_printf(s, "%04d  The quick brown fox jumps over the lazy dog. Pack my box with five dozen liquor jugs.\n", i);
  gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv)), s->str, -1);
  gtk_container_add(GTK_CONTAINER(sw), tv); gtk_container_add(GTK_CONTAINER(w), sw);
  adj = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(sw));
  gtk_widget_add_tick_callback(tv, tick, 0, 0);
  gtk_widget_show_all(w);
  g_timeout_add(1500, go, 0);
  gtk_main(); return 0;
}

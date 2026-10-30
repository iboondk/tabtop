/* gtkhello: time from exec to first frame drawn for a small GTK3 window (C), then exit.
   gcc -O2 -o gtkhello gtkhello.c $(pkg-config --cflags --libs gtk+-3.0) */
#include <gtk/gtk.h>
#include <time.h>
#include <stdlib.h>
static double t0;
static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e3 + t.tv_nsec / 1e6; }
static gboolean drawn(GtkWidget *w, cairo_t *cr, gpointer u) { static int n; if (!n++) { g_print("first draw at %.0f ms after main()\n", now() - t0); g_timeout_add(getenv("HOLD") ? 1000 * atoi(getenv("HOLD")) : 0, (GSourceFunc)gtk_main_quit, 0); } return FALSE; }
int main(int c, char **v) {
  t0 = now(); gtk_init(&c, &v); g_print("gtk_init %.0f ms\n", now() - t0);
  GtkWidget *w = gtk_window_new(GTK_WINDOW_TOPLEVEL), *b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
  gtk_window_set_title(GTK_WINDOW(w), "gtkhello-c"); gtk_window_set_default_size(GTK_WINDOW(w), 500, 400);
  for (int i = 0; i < 8; i++) gtk_box_pack_start(GTK_BOX(b), gtk_button_new_with_label("Button"), 0, 0, 0);
  gtk_box_pack_start(GTK_BOX(b), gtk_entry_new(), 0, 0, 0);
  gtk_container_add(GTK_CONTAINER(w), b); g_signal_connect_after(w, "draw", G_CALLBACK(drawn), 0);
  gtk_widget_show_all(w); gtk_main(); return 0;
}

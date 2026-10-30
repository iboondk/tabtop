/* tinject — inject real touchscreen events into /dev/input/event0 (hideep-ts, MT protocol B) so the whole
 * path (kernel evdev -> libinput -> Xorg -> mshell/apps) is exercised exactly like a finger.
 * Screen coordinates are landscape 1280x800; the panel is portrait: raw_x = 800 - sy, raw_y = sx.
 * usage: tinject tap X Y
 *        tinject drag X1 Y1 X2 Y2 STEPS STEP_MS      (one finger)
 *        tinject swipe3 X Y DX DY STEPS STEP_MS       (three fingers, for gestures)
 *        tinject hold X Y MS
 * build: gcc -O2 -o tinject tinject.c */
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
static int fd; static int tid = 100;
static void em(int type, int code, int val) {
  struct input_event e; memset(&e, 0, sizeof e); e.type = type; e.code = code; e.value = val;
  if (write(fd, &e, sizeof e) != sizeof e) perror("write");
}
static void syn(void) { em(EV_SYN, SYN_REPORT, 0); }
static void fingers(int n, const int *sx, const int *sy, int down) {
  for (int i = 0; i < n; i++) {
    em(EV_ABS, ABS_MT_SLOT, i);
    if (down == 1) em(EV_ABS, ABS_MT_TRACKING_ID, tid + i);
    if (down >= 0) { em(EV_ABS, ABS_MT_POSITION_X, 800 - sy[i]); em(EV_ABS, ABS_MT_POSITION_Y, sx[i]); em(EV_ABS, ABS_MT_TOUCH_MAJOR, 6); em(EV_ABS, ABS_MT_PRESSURE, 40); }
    else em(EV_ABS, ABS_MT_TRACKING_ID, -1);
  }
  if (down == 1) em(EV_KEY, BTN_TOUCH, 1);
  if (down < 0) em(EV_KEY, BTN_TOUCH, 0);
  syn();
}
static void ms(int m) { usleep(m * 1000); }
int main(int argc, char **argv) {
  if (argc < 4) { fprintf(stderr, "usage: see source\n"); return 2; }
  fd = open("/dev/input/event0", O_WRONLY); if (fd < 0) { perror("event0"); return 1; }
  tid = 100 + (int)(time(0) % 1000) * 4;
  if (!strcmp(argv[1], "tap")) {
    int x = atoi(argv[2]), y = atoi(argv[3]);
    fingers(1, &x, &y, 1); ms(60); fingers(1, &x, &y, -1);
  } else if (!strcmp(argv[1], "hold")) {
    int x = atoi(argv[2]), y = atoi(argv[3]); fingers(1, &x, &y, 1); ms(atoi(argv[4])); fingers(1, &x, &y, -1);
  } else if (!strcmp(argv[1], "drag") && argc >= 8) {
    int x1 = atoi(argv[2]), y1 = atoi(argv[3]), x2 = atoi(argv[4]), y2 = atoi(argv[5]), n = atoi(argv[6]), st = atoi(argv[7]);
    int x = x1, y = y1; fingers(1, &x, &y, 1); ms(st);
    for (int i = 1; i <= n; i++) { x = x1 + (x2 - x1) * i / n; y = y1 + (y2 - y1) * i / n; fingers(1, &x, &y, 0); ms(st); }
    fingers(1, &x, &y, -1);
  } else if (!strcmp(argv[1], "swipe3") && argc >= 8) {
    int x = atoi(argv[2]), y = atoi(argv[3]), dx = atoi(argv[4]), dy = atoi(argv[5]), n = atoi(argv[6]), st = atoi(argv[7]);
    int xs[3] = {x - 60, x, x + 60}, ys[3] = {y, y - 20, y}, cx[3], cy[3];
    fingers(3, xs, ys, 1); ms(st);
    for (int i = 1; i <= n; i++) { for (int k = 0; k < 3; k++) { cx[k] = xs[k] + dx * i / n; cy[k] = ys[k] + dy * i / n; } fingers(3, cx, cy, 0); ms(st); }
    fingers(3, cx, cy, -1);
  }
  close(fd); return 0;
}

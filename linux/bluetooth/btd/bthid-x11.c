/*
 * bthid-x11.c - lightweight on-demand Bluetooth HID -> X11 (XTest) input bridge.
 *
 * Xorg runs with AutoAddDevices=false (no udevd hotplug), so kernel input nodes
 * created by btd via /dev/uhid (Bus=0005) are not opened by Xorg automatically.
 * This daemon polls any Bus=0005 /dev/input/eventN devices and forwards mouse
 * movement, wheel, buttons, and keyboard keys (evdev keycode + 8) via XTest.
 * It exits automatically 10 seconds after the last Bluetooth HID device leaves.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <unistd.h>
#include <X11/Xlib.h>
#include <X11/extensions/XTest.h>

#define MAX_DEVS 16

typedef struct {
    int fd;
    char path[64];
    int dx, dy;
} dev_t_;

static dev_t_ devs[MAX_DEVS];
static int ndevs;
static volatile sig_atomic_t stop_req;

static void on_sig(int s) { (void)s; stop_req = 1; }

static int has_path(const char *p) {
    for (int i = 0; i < ndevs; i++)
        if (strcmp(devs[i].path, p) == 0) return 1;
    return 0;
}

static void add_dev(const char *p) {
    if (ndevs >= MAX_DEVS || has_path(p)) return;
    int fd = open(p, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) return;
    devs[ndevs].fd = fd;
    snprintf(devs[ndevs].path, sizeof devs[ndevs].path, "%s", p);
    devs[ndevs].dx = devs[ndevs].dy = 0;
    ndevs++;
}

static void remove_dev(int idx) {
    if (idx < 0 || idx >= ndevs) return;
    close(devs[idx].fd);
    devs[idx] = devs[ndevs - 1];
    ndevs--;
}

static void scan_bt_inputs(void) {
    FILE *f = fopen("/proc/bus/input/devices", "r");
    if (!f) return;
    char line[512];
    int is_bt = 0;
    while (fgets(line, sizeof line, f)) {
        if (line[0] == '\n') { is_bt = 0; continue; }
        if (line[0] == 'I' && line[1] == ':') {
            is_bt = (strstr(line, "Bus=0005") != NULL);
        } else if (is_bt && line[0] == 'H' && line[1] == ':') {
            char *p = strstr(line, "Handlers=");
            if (!p) continue;
            p += 9;
            char *tok = strtok(p, " \t\r\n");
            while (tok) {
                if (strncmp(tok, "event", 5) == 0) {
                    char devp[64];
                    snprintf(devp, sizeof devp, "/dev/input/%s", tok);
                    add_dev(devp);
                }
                tok = strtok(NULL, " \t\r\n");
            }
        }
    }
    fclose(f);
}

static int btn_to_x11(unsigned short code) {
    switch (code) {
        case BTN_LEFT:   return 1;
        case BTN_MIDDLE: return 2;
        case BTN_RIGHT:  return 3;
        case BTN_SIDE:   return 8;
        case BTN_EXTRA:  return 9;
        default:         return 0;
    }
}

int main(void) {
    int lfd = open("/tmp/bthid-x11.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0666);
    if (lfd < 0 || flock(lfd, LOCK_EX | LOCK_NB) < 0) return 0; /* already running */

    signal(SIGTERM, on_sig);
    signal(SIGINT, on_sig);
    signal(SIGPIPE, SIG_IGN);

    const char *disp = getenv("DISPLAY");
    if (!disp || !disp[0]) disp = ":0";
    Display *dpy = NULL;
    for (int i = 0; i < 20 && !dpy && !stop_req; i++) {
        dpy = XOpenDisplay(disp);
        if (!dpy) usleep(250000);
    }
    if (!dpy) return 1;
    int evb, errb, maj, min;
    if (!XTestQueryExtension(dpy, &evb, &errb, &maj, &min)) {
        XCloseDisplay(dpy);
        return 1;
    }

    int empty_ticks = 0;
    while (!stop_req) {
        scan_bt_inputs();
        if (ndevs == 0) {
            if (++empty_ticks >= 10) break; /* exit cleanly when no BT HID devices remain */
            usleep(1000000);
            continue;
        }
        empty_ticks = 0;

        struct pollfd pfds[MAX_DEVS];
        for (int i = 0; i < ndevs; i++) {
            pfds[i].fd = devs[i].fd;
            pfds[i].events = POLLIN;
            pfds[i].revents = 0;
        }
        int r = poll(pfds, ndevs, 1500);
        if (r <= 0) continue;

        int dirty = 0;
        for (int i = ndevs - 1; i >= 0; i--) {
            if (pfds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) {
                remove_dev(i);
                continue;
            }
            if (!(pfds[i].revents & POLLIN)) continue;
            struct input_event ev;
            for (;;) {
                ssize_t n = read(devs[i].fd, &ev, sizeof ev);
                if (n < 0) {
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    remove_dev(i);
                    break;
                }
                if (n != (ssize_t)sizeof ev) {
                    remove_dev(i);
                    break;
                }
                if (ev.type == EV_REL) {
                    if (ev.code == REL_X) devs[i].dx += ev.value;
                    else if (ev.code == REL_Y) devs[i].dy += ev.value;
                    else if (ev.code == REL_WHEEL && ev.value != 0) {
                        int b = ev.value > 0 ? 4 : 5;
                        int cnt = ev.value > 0 ? ev.value : -ev.value;
                        if (cnt > 8) cnt = 8;
                        for (int k = 0; k < cnt; k++) {
                            XTestFakeButtonEvent(dpy, b, True, CurrentTime);
                            XTestFakeButtonEvent(dpy, b, False, CurrentTime);
                        }
                        dirty = 1;
                    } else if (ev.code == REL_HWHEEL && ev.value != 0) {
                        int b = ev.value > 0 ? 7 : 6;
                        XTestFakeButtonEvent(dpy, b, True, CurrentTime);
                        XTestFakeButtonEvent(dpy, b, False, CurrentTime);
                        dirty = 1;
                    }
                } else if (ev.type == EV_KEY) {
                    int btn = btn_to_x11(ev.code);
                    if (btn) {
                        XTestFakeButtonEvent(dpy, btn, ev.value != 0, CurrentTime);
                        dirty = 1;
                    } else if (ev.code > 0 && ev.code < 248 && (ev.value == 0 || ev.value == 1)) {
                        XTestFakeKeyEvent(dpy, (unsigned int)(ev.code + 8), ev.value == 1, CurrentTime);
                        dirty = 1;
                    }
                } else if (ev.type == EV_SYN && ev.code == SYN_REPORT) {
                    if (devs[i].dx || devs[i].dy) {
                        XTestFakeRelativeMotionEvent(dpy, devs[i].dx, devs[i].dy, CurrentTime);
                        devs[i].dx = devs[i].dy = 0;
                        dirty = 1;
                    }
                }
            }
        }
        if (dirty) XFlush(dpy);
    }

    for (int i = 0; i < ndevs; i++) close(devs[i].fd);
    XCloseDisplay(dpy);
    return 0;
}

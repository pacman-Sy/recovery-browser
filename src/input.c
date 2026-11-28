#define _GNU_SOURCE
#include "rb.h"
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <errno.h>
#include <sys/ioctl.h>
#include <sys/poll.h>
#include <linux/input.h>

typedef struct { int fd; int maxx, maxy; int has_mt; } Dev;

static Dev g_dev[16];
static int g_ndev;

static int has_bit(const unsigned long *bits, int bit) {
    return (bits[bit / (8 * sizeof(long))] >> (bit % (8 * sizeof(long)))) & 1;
}

int input_open(Input *in, int sw, int sh) {
    memset(in, 0, sizeof *in);
    in->sw = sw;
    in->sh = sh;
    in->x = -1;
    in->y = -1;
    g_ndev = 0;
    for (int i = 0; i < 32 && g_ndev < 16; i++) {
        char path[64];
        snprintf(path, sizeof path, "/dev/input/event%d", i);
        int fd = open(path, O_RDWR | O_NONBLOCK);
        if (fd < 0) continue;
        unsigned long evbits[8] = {0};
        if (ioctl(fd, EVIOCGBIT(0, sizeof evbits), evbits) < 0) { close(fd); continue; }
        int touch = has_bit(evbits, EV_ABS) || has_bit(evbits, EV_KEY);
        if (!touch) { close(fd); continue; }
        struct input_absinfo ai;
        int maxx = sw, maxy = sh, mt = 0;
        if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_X), &ai) == 0 && ai.maximum > 0) {
            maxx = ai.maximum;
            mt = 1;
        } else if (ioctl(fd, EVIOCGABS(ABS_X), &ai) == 0 && ai.maximum > 0) {
            maxx = ai.maximum;
        }
        if (ioctl(fd, EVIOCGABS(ABS_MT_POSITION_Y), &ai) == 0 && ai.maximum > 0) {
            maxy = ai.maximum;
            mt = 1;
        } else if (ioctl(fd, EVIOCGABS(ABS_Y), &ai) == 0 && ai.maximum > 0) {
            maxy = ai.maximum;
        }
        g_dev[g_ndev].fd = fd;
        g_dev[g_ndev].maxx = maxx;
        g_dev[g_ndev].maxy = maxy;
        g_dev[g_ndev].has_mt = mt;
        in->fds[g_ndev] = fd;
        g_ndev++;
    }
    in->nfds = g_ndev;
    return g_ndev ? 0 : -1;
}

void input_close(Input *in) {
    for (int i = 0; i < in->nfds; i++) close(in->fds[i]);
    in->nfds = 0;
}

static void scale(Dev *d, int sw, int sh, int *x, int *y) {
    if (d->maxx > 0) *x = (int)((long)*x * sw / d->maxx);
    if (d->maxy > 0) *y = (int)((long)*y * sh / d->maxy);
}

int input_poll(Input *in, Event *ev, int timeout_ms) {
    memset(ev, 0, sizeof *ev);
    ev->t = EVT_NONE;
    struct pollfd pfd[16];
    for (int i = 0; i < in->nfds; i++) {
        pfd[i].fd = in->fds[i];
        pfd[i].events = POLLIN;
    }
    int pr = poll(pfd, (nfds_t)in->nfds, timeout_ms);
    if (pr <= 0) return 0;

    for (int di = 0; di < in->nfds; di++) {
        if (!(pfd[di].revents & POLLIN)) continue;
        Dev *d = &g_dev[di];
        struct input_event iev[64];
        ssize_t n;
        while ((n = read(d->fd, iev, sizeof iev)) > 0) {
            int cnt = (int)(n / (ssize_t)sizeof(struct input_event));
            int rx = in->x, ry = in->y;
            int pressed = in->down;
            for (int k = 0; k < cnt; k++) {
                struct input_event *e = &iev[k];
                if (e->type == EV_ABS) {
                    if (e->code == ABS_MT_POSITION_X || e->code == ABS_X) rx = e->value;
                    else if (e->code == ABS_MT_POSITION_Y || e->code == ABS_Y) ry = e->value;
                    else if (e->code == ABS_MT_TRACKING_ID) {
                        if (e->value < 0) { pressed = 0; }
                        else { pressed = 1; }
                    }
                } else if (e->type == EV_KEY) {
                    if (e->code == BTN_TOUCH) {
                        pressed = e->value ? 1 : 0;
                    } else if (e->code >= BTN_MISC && e->code <= BTN_TASK) {
                        pressed = e->value ? 1 : 0;
                    } else {
                        ev->t = EVT_KEY;
                        ev->key = e->code;
                        ev->pressed = e->value ? 1 : 0;
                        return 1;
                    }
                }
            }
            if (rx != in->x || ry != in->y || pressed != in->down) {
                int sx = rx, sy = ry;
                scale(d, in->sw, in->sh, &sx, &sy);
                in->x = rx; in->y = ry;
                if (pressed && !in->down) {
                    in->down = 1;
                    ev->t = EVT_DOWN; ev->x = sx; ev->y = sy; ev->pressed = 1;
                    return 1;
                } else if (!pressed && in->down) {
                    in->down = 0;
                    ev->t = EVT_UP; ev->x = sx; ev->y = sy; ev->pressed = 0;
                    return 1;
                } else if (pressed) {
                    ev->t = EVT_MOVE; ev->x = sx; ev->y = sy; ev->pressed = 1;
                    return 1;
                }
            }
        }
    }
    return 0;
}

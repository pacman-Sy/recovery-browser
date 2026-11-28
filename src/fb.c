#define _GNU_SOURCE
#include "rb.h"
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/fb.h>

int fb_open(FB *fb) {
    memset(fb, 0, sizeof *fb);
    const char *paths[] = { "/dev/graphics/fb0", "/dev/fb0", "/dev/fb/0", NULL };
    int fd = -1;
    for (int i = 0; paths[i]; i++) {
        fd = open(paths[i], O_RDWR);
        if (fd >= 0) break;
    }
    if (fd < 0) return -1;

    struct fb_var_screeninfo vi;
    struct fb_fix_screeninfo fi;
    if (ioctl(fd, FBIOGET_VSCREENINFO, &vi) < 0 ||
        ioctl(fd, FBIOGET_FSCREENINFO, &fi) < 0) {
        close(fd);
        return -1;
    }
    /* force the visible page to the top of video memory and unblank */
    vi.xoffset = 0;
    vi.yoffset = 0;
    ioctl(fd, FBIOPUT_VSCREENINFO, &vi);
    ioctl(fd, FBIOBLANK, FB_BLANK_UNBLANK);
    fb->fd = fd;
    fb->w = (int)vi.xres;
    fb->h = (int)vi.yres;
    fb->bpp = (int)vi.bits_per_pixel;
    fb->line = (int)fi.line_length;
    fb->ro = (int)vi.red.offset;
    fb->go = (int)vi.green.offset;
    fb->bo = (int)vi.blue.offset;
    fb->maplen = fi.smem_len ? fi.smem_len : (size_t)fb->line * (size_t)fb->h;
    fb->map = mmap(NULL, fb->maplen, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (fb->map == MAP_FAILED) {
        close(fd);
        fb->map = NULL;
        return -1;
    }
    logmsg("fb: %dx%d bpp=%d line=%d xoff=%d yoff=%d vsync=%d smem=%zu maplen=%zu ro=%d go=%d bo=%d",
           fb->w, fb->h, fb->bpp, fb->line, (int)vi.xoffset, (int)vi.yoffset,
           (int)vi.vmode, fi.smem_len, fb->maplen, fb->ro, fb->go, fb->bo);
    fb->px = xcalloc((size_t)fb->w * (size_t)fb->h, sizeof(uint32_t));
    /* best-effort: unblank, disable cursor blink, keep backlight on */
    int bf = open("/sys/class/graphics/fb0/blank", O_WRONLY);
    if (bf >= 0) { write(bf, "0\n", 2); close(bf); }
    int cb = open("/sys/class/graphics/fbcon/cursor_blink", O_WRONLY);
    if (cb >= 0) { write(cb, "0\n", 2); close(cb); }
    int wl = open("/sys/power/wake_lock", O_WRONLY);
    if (wl >= 0) { write(wl, "rbrowse\n", 8); close(wl); }
    /* backlight: try common names */
    const char *bl_names[] = { "backlight", "panel", "lcd-backlight", "mtk", "s6e3fa3", NULL };
    for (int i = 0; bl_names[i]; i++) {
        char path[128];
        snprintf(path, sizeof path, "/sys/class/backlight/%s/brightness", bl_names[i]);
        int fd = open(path, O_WRONLY);
        if (fd >= 0) { write(fd, "255\n", 4); close(fd); logmsg("fb: set brightness on %s", bl_names[i]); }
        snprintf(path, sizeof path, "/sys/class/backlight/%s/bl_power", bl_names[i]);
        fd = open(path, O_WRONLY);
        if (fd >= 0) { write(fd, "0\n", 2); close(fd); }
        snprintf(path, sizeof path, "/sys/class/backlight/%s/max_brightness", bl_names[i]);
        fd = open(path, O_RDONLY);
        if (fd >= 0) {
            char buf[32]; int n = (int)read(fd, buf, sizeof buf - 1);
            if (n > 0) { buf[n]=0; logmsg("fb: backlight %s max_brightness=%s", bl_names[i], buf); }
            close(fd);
        }
    }
    /* begonia: backlight lives under /sys/class/leds/lcd-backlight */
    const char *led_names[] = { "lcd-backlight", "backlight", NULL };
    for (int i = 0; led_names[i]; i++) {
        char path[128];
        snprintf(path, sizeof path, "/sys/class/leds/%s/brightness", led_names[i]);
        /* read max_brightness and set to max */
        char maxbuf[32] = "255";
        char maxpath[128];
        snprintf(maxpath, sizeof maxpath, "/sys/class/leds/%s/max_brightness", led_names[i]);
        int mfd = open(maxpath, O_RDONLY);
        if (mfd >= 0) {
            int n = (int)read(mfd, maxbuf, sizeof maxbuf - 1);
            if (n > 0) { maxbuf[n] = 0; /* trim newline */ for (int j = 0; maxbuf[j]; j++) if (maxbuf[j] == '\n') maxbuf[j] = 0; }
            close(mfd);
        }
        char valbuf[64];
        snprintf(valbuf, sizeof valbuf, "%s\n", maxbuf);
        int fd = open(path, O_WRONLY);
        if (fd >= 0) {
            if (write(fd, valbuf, strlen(valbuf)) > 0) logmsg("fb: set leds brightness on %s to %s", led_names[i], maxbuf);
            close(fd);
        }
        snprintf(path, sizeof path, "/sys/class/leds/%s/max_brightness", led_names[i]);
        fd = open(path, O_RDONLY);
        if (fd >= 0) {
            char buf[32]; int n = (int)read(fd, buf, sizeof buf - 1);
            if (n > 0) { buf[n]=0; logmsg("fb: leds %s max_brightness=%s", led_names[i], buf); }
            close(fd);
        }
    }
    /* fb0 blank/power */
    {
        int fd = open("/sys/class/graphics/fb0/blank", O_WRONLY);
        if (fd >= 0) { if (write(fd, "0\n", 2) > 0) logmsg("fb: wrote 0 to fb0/blank"); close(fd); }
        fd = open("/sys/class/graphics/fb0/power/control", O_WRONLY);
        if (fd >= 0) { if (write(fd, "on\n", 3) > 0) logmsg("fb: set fb0/power/control=on"); close(fd); }
        fd = open("/sys/class/graphics/fb0/state", O_WRONLY);
        if (fd >= 0) { if (write(fd, "0\n", 2) > 0) logmsg("fb: wrote 0 to fb0/state"); close(fd); }
    }
    /* MediaTek-specific: try disp sysfs */
    const char *mtk_paths[] = {
        "/sys/kernel/mtk_disp", "/sys/class/graphics/fb0/state",
        "/sys/devices/virtual/graphics/fbcon/blank",
        NULL
    };
    for (int i = 0; mtk_paths[i]; i++) {
        int fd = open(mtk_paths[i], O_WRONLY);
        if (fd >= 0) { write(fd, "0\n", 2); close(fd); logmsg("fb: wrote 0 to %s", mtk_paths[i]); }
    }
    int cbb = open("/sys/class/graphics/fbcon/blank", O_WRONLY);
    if (cbb >= 0) { write(cbb, "0\n", 2); close(cbb); }
    /* try pan via sysfs */
    {
        int fd = open("/sys/class/graphics/fb0/pan", O_WRONLY);
        if (fd >= 0) {
            char buf[32];
            int n = snprintf(buf, sizeof buf, "0 0\n");
            if (write(fd, buf, (size_t)n) > 0) logmsg("fb: wrote '0 0' to fb0/pan");
            close(fd);
        }
    }
    return 0;
}

void fb_close(FB *fb) {
    if (fb->map && fb->map != MAP_FAILED) munmap(fb->map, fb->maplen);
    if (fb->fd >= 0) close(fb->fd);
    free(fb->px);
    memset(fb, 0, sizeof *fb);
    fb->fd = -1;
}

static inline uint32_t pack(FB *fb, uint32_t c) {
    uint32_t r = (c >> 16) & 0xff, g = (c >> 8) & 0xff, b = c & 0xff;
    return (r << fb->ro) | (g << fb->go) | (b << fb->bo);
}

void fb_present(FB *fb) {
    logmsg("fb: present called map=%p px=%p", (void*)fb->map, (void*)fb->px);
    if (!fb->map || !fb->px) return;
    ioctl(fb->fd, FBIOBLANK, FB_BLANK_UNBLANK);
    /* number of framebuffers in video memory */
    size_t one = (size_t)fb->line * (size_t)fb->h;
    int nbuf = (one > 0 && fb->maplen >= one) ? (int)(fb->maplen / one) : 1;
    if (nbuf < 1) nbuf = 1;
    if (nbuf > 4) nbuf = 4;
    for (int b = 0; b < nbuf; b++) {
        size_t base = (size_t)b * one;
        if (fb->bpp == 32) {
            for (int y = 0; y < fb->h; y++) {
                uint32_t *dst = (uint32_t *)(fb->map + base + (size_t)y * fb->line);
                const uint32_t *src = fb->px + (size_t)y * fb->w;
                for (int x = 0; x < fb->w; x++) dst[x] = pack(fb, src[x]);
            }
        } else if (fb->bpp == 16) {
            for (int y = 0; y < fb->h; y++) {
                uint16_t *dst = (uint16_t *)(fb->map + base + (size_t)y * fb->line);
                const uint32_t *src = fb->px + (size_t)y * fb->w;
                for (int x = 0; x < fb->w; x++) {
                    uint32_t c = src[x];
                    uint32_t r = (c >> 19) & 0x1f, g = (c >> 10) & 0x3f, bb = (c >> 3) & 0x1f;
                    dst[x] = (uint16_t)((r << 11) | (g << 5) | bb);
                }
            }
        }
    }
    /* wait for vsync then pan */
    int vs = 0;
    ioctl(fb->fd, FBIO_WAITFORVSYNC, &vs);
    struct fb_var_screeninfo vi;
    if (ioctl(fb->fd, FBIOGET_VSCREENINFO, &vi) == 0) {
        int oldy = vi.yoffset;
        vi.xoffset = 0; vi.yoffset = 0;
        int pr = ioctl(fb->fd, FBIOPAN_DISPLAY, &vi);
        logmsg("fb: present nbuf=%d yoff_before=%d pan_result=%d vsync=%d", nbuf, oldy, pr, vs);
        /* sysfs pan fallback */
        int pfd = open("/sys/class/graphics/fb0/pan", O_WRONLY);
        if (pfd >= 0) {
            char buf[32]; int n = snprintf(buf, sizeof buf, "0 0\n");
            write(pfd, buf, (size_t)n);
            close(pfd);
        }
    }
}

void fb_fill(FB *fb, int x, int y, int w, int h, uint32_t c) {
    int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    int x1 = x + w > fb->w ? fb->w : x + w;
    int y1 = y + h > fb->h ? fb->h : y + h;
    if (x1 <= x0 || y1 <= y0) return;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = fb->px + (size_t)yy * fb->w;
        for (int xx = x0; xx < x1; xx++) row[xx] = c;
    }
}

void fb_blend(FB *fb, int x, int y, uint32_t c, uint8_t a) {
    if (x < 0 || y < 0 || x >= fb->w || y >= fb->h) return;
    uint32_t *p = &fb->px[(size_t)y * fb->w + x];
    uint32_t d = *p;
    uint32_t ia = 255u - a;
    uint32_t r = (((c >> 16) & 0xff) * a + ((d >> 16) & 0xff) * ia) / 255;
    uint32_t g = (((c >> 8) & 0xff) * a + ((d >> 8) & 0xff) * ia) / 255;
    uint32_t b = ((c & 0xff) * a + (d & 0xff) * ia) / 255;
    *p = 0xff000000u | (r << 16) | (g << 8) | b;
}

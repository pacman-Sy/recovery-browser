#define _GNU_SOURCE
#include "rb.h"

static void blit_scaled(FB *fb, const uint8_t *src, int sw, int sh,
                        int dx, int dy, int dw, int dh) {
    if (dw <= 0 || dh <= 0 || sw <= 0 || sh <= 0) return;
    for (int y = 0; y < dh; y++) {
        int sy = (int)((long)y * sh / dh);
        if (sy >= sh) sy = sh - 1;
        int py = dy + y;
        if (py < 0 || py >= fb->h) continue;
        const uint8_t *row = src + (size_t)sy * (size_t)sw * 4;
        for (int x = 0; x < dw; x++) {
            int sx = (int)((long)x * sw / dw);
            if (sx >= sw) sx = sw - 1;
            int px = dx + x;
            if (px < 0 || px >= fb->w) continue;
            const uint8_t *p = row + (size_t)sx * 4;
            uint32_t c = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
            uint8_t a = p[3];
            if (a == 255) fb->px[(size_t)py * fb->w + px] = c;
            else if (a) fb_blend(fb, px, py, c, a);
        }
    }
}

void render_layout(FB *fb, Layout *l, int scroll_y, int clip_y0, int clip_y1, int scale) {
    if (!l) return;
    for (int i = 0; i < l->n; i++) {
        Op *op = &l->ops[i];
        int y = op->y * scale - scroll_y;
        int h = op->h * scale;
        if (y + h < clip_y0 || y > clip_y1) continue;
        int x = op->x * scale;
        int w = op->w * scale;
        if (op->t == OP_RECT) {
            if (op->h <= 0) continue;
            int yy0 = y < clip_y0 ? clip_y0 : y;
            int yy1 = y + h > clip_y1 ? clip_y1 : y + h;
            if (yy1 > yy0) fb_fill(fb, x, yy0, w, yy1 - yy0, op->color);
        } else if (op->t == OP_TEXT) {
            if (!op->text) continue;
            int baseline = y + font_ascent(op->px * scale);
            if (baseline < clip_y0 - op->px * scale || y > clip_y1) continue;
            font_draw(fb, x, baseline, op->text, op->len, op->px * scale,
                      op->color, op->bold, op->underline);
        } else if (op->t == OP_IMG) {
            if (!op->img) continue;
            int yy0 = y < clip_y0 ? clip_y0 : y;
            int yy1 = y + h > clip_y1 ? clip_y1 : y + h;
            if (yy1 <= yy0) continue;
            blit_scaled(fb, op->img, op->iw, op->ih, x, y, w, h);
        }
    }
}

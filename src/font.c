#define _GNU_SOURCE
#include "rb.h"

#define STB_TRUETYPE_IMPLEMENTATION
#include "stb_truetype.h"

static stbtt_fontinfo g_font;
static unsigned char *g_data;
static int g_ok;

typedef struct {
    int cp, px, bold;
    int w, h, xoff, yoff, adv;
    unsigned char *bm;
} Glyph;

static Glyph *g_cache;
static int g_ncache, g_ccap;

typedef struct { int px; float scale, ascent, descent, linegap; } Size;
static Size g_sizes[64];
static int g_nsizes;

static Size *get_size(int px) {
    for (int i = 0; i < g_nsizes; i++)
        if (g_sizes[i].px == px) return &g_sizes[i];
    if (g_nsizes >= 64) return &g_sizes[0];
    Size *s = &g_sizes[g_nsizes++];
    s->px = px;
    s->scale = stbtt_ScaleForPixelHeight(&g_font, (float)px);
    int a, d, l;
    stbtt_GetFontVMetrics(&g_font, &a, &d, &l);
    s->ascent = a * s->scale;
    s->descent = d * s->scale;
    s->linegap = l * s->scale;
    return s;
}

static int utf8_next(const char *s, int n, int *i) {
    if (*i >= n) return -1;
    unsigned char c = (unsigned char)s[*i];
    if (c < 0x80) { (*i)++; return c; }
    int need, cp;
    if ((c & 0xe0) == 0xc0) { need = 1; cp = c & 0x1f; }
    else if ((c & 0xf0) == 0xe0) { need = 2; cp = c & 0x0f; }
    else if ((c & 0xf8) == 0xf0) { need = 3; cp = c & 0x07; }
    else { (*i)++; return 0xfffd; }
    if (*i + need >= n) { (*i)++; return 0xfffd; }
    for (int k = 1; k <= need; k++) {
        unsigned char cc = (unsigned char)s[*i + k];
        if ((cc & 0xc0) != 0x80) { (*i)++; return 0xfffd; }
        cp = (cp << 6) | (cc & 0x3f);
    }
    *i += need + 1;
    return cp;
}

static Glyph *glyph_get(int cp, int px, int bold) {
    for (int i = 0; i < g_ncache; i++)
        if (g_cache[i].cp == cp && g_cache[i].px == px && g_cache[i].bold == bold)
            return &g_cache[i];
    if (g_ncache >= g_ccap) {
        g_ccap = g_ccap ? g_ccap * 2 : 256;
        g_cache = xrealloc(g_cache, (size_t)g_ccap * sizeof(Glyph));
    }
    Glyph *g = &g_cache[g_ncache++];
    memset(g, 0, sizeof *g);
    g->cp = cp; g->px = px; g->bold = bold;
    Size *sz = get_size(px);
    int gi = stbtt_FindGlyphIndex(&g_font, cp);
    if (gi) {
        int adv, lsb;
        stbtt_GetGlyphHMetrics(&g_font, gi, &adv, &lsb);
        g->adv = (int)(adv * sz->scale + 0.5f);
        g->bm = stbtt_GetGlyphBitmap(&g_font, sz->scale, sz->scale, gi,
                                    &g->w, &g->h, &g->xoff, &g->yoff);
    }
    if (!g->bm) g->adv = px / 2;
    return g;
}

int font_init(const char *ttf) {
    FILE *f = fopen(ttf, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return -1; }
    g_data = xmalloc((size_t)n);
    if (fread(g_data, 1, (size_t)n, f) != (size_t)n) { fclose(f); return -1; }
    fclose(f);
    if (!stbtt_InitFont(&g_font, g_data, stbtt_GetFontOffsetForIndex(g_data, 0)))
        return -1;
    g_ok = 1;
    return 0;
}

int font_line_h(int px) {
    if (!g_ok) return px * 3 / 2;
    Size *s = get_size(px);
    return (int)(s->ascent - s->descent + s->linegap + 0.5f);
}

int font_ascent(int px) {
    if (!g_ok) return px;
    Size *s = get_size(px);
    return (int)(s->ascent + 0.5f);
}

int font_w(const char *s, int n, int px, int bold) {
    if (!g_ok) return (n * px) / 2;
    int i = 0, w = 0;
    while (i < n) {
        int cp = utf8_next(s, n, &i);
        if (cp < 0) break;
        Glyph *g = glyph_get(cp, px, bold);
        w += g->adv + (bold ? 1 : 0);
    }
    return w;
}

void font_draw(FB *fb, int x, int baseline, const char *s, int n, int px,
               uint32_t color, int bold, int underline) {
    if (!g_ok || n <= 0) return;
    int i = 0, cx = x;
    while (i < n) {
        int cp = utf8_next(s, n, &i);
        if (cp < 0) break;
        Glyph *g = glyph_get(cp, px, bold);
        if (g->bm) {
            for (int yy = 0; yy < g->h; yy++) {
                const unsigned char *row = g->bm + (size_t)yy * g->w;
                int py = baseline + g->yoff + yy;
                for (int xx = 0; xx < g->w; xx++) {
                    unsigned char a = row[xx];
                    if (!a) continue;
                    fb_blend(fb, cx + g->xoff + xx, py, color, a);
                    if (bold) fb_blend(fb, cx + g->xoff + xx + 1, py, color, a);
                }
            }
        }
        cx += g->adv + (bold ? 1 : 0);
    }
    if (underline) {
        int w = cx - x;
        fb_fill(fb, x, baseline + px / 8 + 1, w, (px >= 24) ? 2 : 1, color);
    }
}

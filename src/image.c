#define _GNU_SOURCE
#include "rb.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_GIF
#define STBI_ONLY_BMP
#define STBI_NO_STDIO
#include "stb_image.h"

typedef struct {
    char *url;
    uint8_t *px;
    int w, h;
} Img;

static Img *g_imgs;
static int g_n, g_cap;
static char g_base[4096];

void image_set_base(const char *base) {
    snprintf(g_base, sizeof g_base, "%s", base ? base : "");
}

static const char *resolve(const char *src) {
    static char out[4096];
    if (!src) return NULL;
    if (strstr(src, "://")) return src;
    if (src[0] == '/' && g_base[0]) {
        Url u;
        if (url_parse(g_base, &u) == 0) {
            snprintf(out, sizeof out, "%s://%s%s", u.scheme, u.host, src);
            return out;
        }
    }
    if (g_base[0]) { url_join(g_base, src, out, sizeof out); return out; }
    return src;
}

const uint8_t *image_get(const char *url, int *w, int *h) {
    *w = *h = 0;
    if (!url || !*url) return NULL;
    const char *u = resolve(url);
    if (!u) return NULL;
    for (int i = 0; i < g_n; i++) {
        if (!strcmp(g_imgs[i].url, u)) {
            *w = g_imgs[i].w;
            *h = g_imgs[i].h;
            return g_imgs[i].px;
        }
    }
    if (g_n >= g_cap) {
        g_cap = g_cap ? g_cap * 2 : 16;
        g_imgs = xrealloc(g_imgs, (size_t)g_cap * sizeof(Img));
    }
    Img *im = &g_imgs[g_n];
    memset(im, 0, sizeof *im);
    im->url = xstrdup(u);

    unsigned char *data = NULL;
    size_t dlen = 0;
    if (!strncasecmp(u, "http://", 7) || !strncasecmp(u, "https://", 8)) {
        HttpResp r;
        char err[256];
        if (http_get(u, &r, err, sizeof err) == 0) {
            data = (unsigned char *)r.body;
            dlen = r.len;
            free(r.ctype);
            free(r.url);
        }
    } else if (!strncasecmp(u, "file://", 7)) {
        FILE *f = fopen(u + 7, "rb");
        if (f) {
            fseek(f, 0, SEEK_END);
            long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (n > 0 && n < (16 << 20)) {
                data = xmalloc((size_t)n);
                if (fread(data, 1, (size_t)n, f) == (size_t)n) dlen = (size_t)n;
            }
            fclose(f);
        }
    }
    if (!data) { g_n++; return NULL; }

    int cw = 0, ch = 0, comp = 0;
    stbi_uc *px = stbi_load_from_memory(data, (int)dlen, &cw, &ch, &comp, 4);
    free(data);
    if (!px || cw <= 0 || ch <= 0 || cw > 4096 || ch > 4096) {
        if (px) stbi_image_free(px);
        g_n++;
        return NULL;
    }
    im->px = px;
    im->w = cw;
    im->h = ch;
    g_n++;
    *w = cw;
    *h = ch;
    return px;
}

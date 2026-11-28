#define _GNU_SOURCE
#include "rb.h"
#include <unistd.h>
#include <signal.h>

static void on_signal(int sig) {
    (void)sig;
    _exit(0);
}

static void dump_text(Node *n, Buf *b) {
    if (n->type == N_TEXT) { if (n->text) buf_add(b, n->text, (size_t)n->textlen); return; }
    if (n->type == N_ELEM) {
        if (!strcasecmp(n->tag, "script") || !strcasecmp(n->tag, "style") ||
            !strcasecmp(n->tag, "head")) return;
        int block = !strcasecmp(n->tag, "p") || !strcasecmp(n->tag, "div") ||
                    !strcasecmp(n->tag, "br") || !strcasecmp(n->tag, "li") ||
                    !strcasecmp(n->tag, "h1") || !strcasecmp(n->tag, "h2") ||
                    !strcasecmp(n->tag, "h3") || !strcasecmp(n->tag, "tr");
        if (block) buf_addc(b, '\n');
    }
    for (Node *c = n->first; c; c = c->next) dump_text(c, b);
}

static int render_url(const char *url, const char *out, int width) {
    HttpResp r;
    char err[512];
    if (http_get(url, &r, err, sizeof err) < 0) { fprintf(stderr, "fetch: %s\n", err); return 1; }
    Node *doc = html_parse(r.body, r.len);
    css_style_tree(doc);
    js_run(doc, url);
    /* JS may have added nodes; style them before layout */
    css_style_tree(doc);
    int scale = width / 400;
    if (scale < 1) scale = 1;
    if (scale > 3) scale = 3;
    Layout *lay = layout_build(doc, width / scale);
    FB fb;
    memset(&fb, 0, sizeof fb);
    fb.w = width;
    fb.h = lay->height * scale + 8;
    if (fb.h < 200) fb.h = 200;
    if (fb.h > 8000) fb.h = 8000;
    fb.px = xcalloc((size_t)fb.w * (size_t)fb.h, sizeof(uint32_t));
    fb_fill(&fb, 0, 0, fb.w, fb.h, 0xffffffff);
    render_layout(&fb, lay, 0, 0, fb.h, scale);
    FILE *f = fopen(out, "wb");
    if (!f) { fprintf(stderr, "cannot write %s\n", out); return 1; }
    fprintf(f, "P6\n%d %d\n255\n", fb.w, fb.h);
    for (int y = 0; y < fb.h; y++)
        for (int x = 0; x < fb.w; x++) {
            uint32_t c = fb.px[(size_t)y * fb.w + x];
            unsigned char p[3] = { (unsigned char)(c >> 16), (unsigned char)(c >> 8), (unsigned char)c };
            fwrite(p, 1, 3, f);
        }
    fclose(f);
    fprintf(stderr, "wrote %s (%dx%d, %d ops)\n", out, fb.w, fb.h, lay->n);
    free(fb.px);
    layout_free(lay);
    html_free(doc);
    http_resp_free(&r);
    return 0;
}

static int dump_url(const char *url) {
    HttpResp r;
    char err[512];
    if (http_get(url, &r, err, sizeof err) < 0) {
        fprintf(stderr, "fetch: %s\n", err);
        return 1;
    }
    fprintf(stderr, "status %d, %zu bytes, type %s\n", r.status, r.len,
            r.ctype ? r.ctype : "?");
    Node *doc = html_parse(r.body, r.len);
    css_style_tree(doc);
    js_run(doc, url);
    Buf b;
    buf_init(&b);
    dump_text(doc, &b);
    if (b.p) printf("%s\n", b.p);
    buf_free(&b);
    html_free(doc);
    http_resp_free(&r);
    return 0;
}

int main(int argc, char **argv) {
    const char *assets = "/tmp/rbrowse";
    const char *url = NULL;
    const char *dump = NULL;
    const char *render = NULL, *render_out = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--assets") && i + 1 < argc) assets = argv[++i];
        else if (!strcmp(argv[i], "--url") && i + 1 < argc) url = argv[++i];
        else if (!strcmp(argv[i], "--dump") && i + 1 < argc) dump = argv[++i];
        else if (!strcmp(argv[i], "--render") && i + 2 < argc) { render = argv[++i]; render_out = argv[++i]; }
        else if (!strcmp(argv[i], "--version")) { printf("rbrowse %s\n", RB_VERSION); return 0; }
        else if (!strcmp(argv[i], "--help")) {
            printf("rbrowse %s - framebuffer web browser\n", RB_VERSION);
            printf("usage: rbrowse [--assets DIR] [--url URL] [--dump URL]\n");
            return 0;
        } else if (argv[i][0] != '-') url = argv[i];
    }
    signal(SIGTERM, on_signal);
    signal(SIGINT, on_signal);
    ui_set_assets(assets);
    if (render) {
        char ca[600];
        snprintf(ca, sizeof ca, "%s/cacert.pem", assets);
        tls_set_ca(ca);
        char ttf[600];
        snprintf(ttf, sizeof ttf, "%s/Roboto-Regular.ttf", assets);
        if (font_init(ttf) < 0) { fprintf(stderr, "font: %s\n", ttf); return 1; }
        return render_url(render, render_out, 1080);
    }
    if (dump) {
        char ca[600];
        snprintf(ca, sizeof ca, "%s/cacert.pem", assets);
        tls_set_ca(ca);
        return dump_url(dump);
    }
    logmsg("rbrowse %s starting (assets=%s)", RB_VERSION, assets);
    return ui_main(url);
}

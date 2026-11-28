#ifndef RB_H
#define RB_H

#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#define RB_VERSION "1.0.0"

/* ------------------------------------------------------------------ util */
void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t sz);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);
void die(const char *fmt, ...) __attribute__((noreturn));
void logmsg(const char *fmt, ...);

typedef struct { char *p; size_t n, cap; } Buf;
void buf_init(Buf *b);
void buf_free(Buf *b);
void buf_add(Buf *b, const void *p, size_t n);
void buf_adds(Buf *b, const char *s);
void buf_addc(Buf *b, char c);
void buf_addf(Buf *b, const char *fmt, ...);
char *buf_take(Buf *b);

/* -------------------------------------------------------------------- fb */
typedef struct {
    int fd, w, h, bpp, line;
    uint32_t *px;
    uint8_t *map;
    size_t maplen;
    int ro, go, bo;
} FB;

int  fb_open(FB *fb);
void fb_close(FB *fb);
void fb_present(FB *fb);
void fb_fill(FB *fb, int x, int y, int w, int h, uint32_t c);
void fb_blend(FB *fb, int x, int y, uint32_t c, uint8_t a);
static inline uint32_t rgb(int r, int g, int b) {
    return 0xff000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

/* ------------------------------------------------------------------ font */
int  font_init(const char *ttf);
int  font_line_h(int px);
int  font_ascent(int px);
int  font_w(const char *s, int n, int px, int bold);
void font_draw(FB *fb, int x, int baseline, const char *s, int n, int px,
               uint32_t color, int bold, int underline);

/* ----------------------------------------------------------------- input */
typedef enum { EVT_NONE, EVT_DOWN, EVT_MOVE, EVT_UP, EVT_KEY } EvType;
typedef struct { EvType t; int x, y; int key; int pressed; } Event;
typedef struct { int fds[16]; int nfds; int x, y, down; int sw, sh; } Input;

int  input_open(Input *in, int sw, int sh);
void input_close(Input *in);
int  input_poll(Input *in, Event *ev, int timeout_ms);

/* ------------------------------------------------------------------- url */
typedef struct {
    char scheme[16];
    char host[256];
    char path[4096];
    int  port;
} Url;

int  url_parse(const char *s, Url *u);
void url_join(const char *base, const char *rel, char *out, size_t n);

/* ------------------------------------------------------------------- net */
int net_resolve(const char *host, char *ip, size_t iplen);
int net_connect(const char *ip, int port);
int net_send_all(int fd, const void *p, size_t n);

/* ------------------------------------------------------------------- tls */
typedef struct Tls Tls;
Tls *tls_connect(const char *host, int fd, char *err, size_t errlen);
int  tls_read(Tls *t, void *p, size_t n);
int  tls_write(Tls *t, const void *p, size_t n);
void tls_close(Tls *t);
void tls_set_ca(const char *path);

/* ------------------------------------------------------------------ http */
typedef struct {
    int status;
    char *body;
    size_t len;
    char *ctype;
    char *url;
} HttpResp;

int  http_get(const char *url, HttpResp *r, char *err, size_t errlen);
void http_resp_free(HttpResp *r);

/* ------------------------------------------------------------------- dom */
enum { N_DOC, N_ELEM, N_TEXT };

typedef struct Attr { char *k, *v; } Attr;

typedef struct Style {
    uint32_t color, bg;
    int has_bg;
    int px, bold, italic, underline;
    int mt, mr, mb, ml;
    int pt, pr, pb, pl;
    int bw; uint32_t bc; int has_bc;
    int display;   /* 0 inline, 1 block, 2 none, 3 list-item */
    int align;     /* 0 left, 1 center, 2 right */
    int width, height; /* -1 = auto */
    int lh;        /* 0 = auto */
    int pre;
} Style;

typedef struct Node Node;
struct Node {
    int type;
    char *tag;
    char *text;
    int textlen;
    Attr *attrs;
    int nattrs;
    Node *parent, *first, *last, *next;
    Style *st;
    int mh;   /* measured margin-box height */
    int id;
    void *cache;
};

Node *node_new(int type);
void  node_append(Node *parent, Node *child);
void  node_remove(Node *child);
const char *node_attr(Node *n, const char *k);
void  node_set_attr(Node *n, const char *k, const char *v);
int   node_has_class(Node *n, const char *cls);
void  html_free(Node *n);
Node *html_parse(const char *s, size_t n);
Node *html_parse_fragment(Node *ctx, const char *s, size_t n);

/* ------------------------------------------------------------------- css */
void css_style_tree(Node *doc);

/* ---------------------------------------------------------------- layout */
typedef enum { OP_RECT, OP_TEXT, OP_IMG } OpType;
typedef struct {
    OpType t;
    int x, y, w, h;
    uint32_t color;
    char *text; int len;
    int px, bold, italic, underline;
    Node *link;
    const uint8_t *img; int iw, ih;
} Op;

typedef struct { int x, y, w, h; char *href; } LinkBox;

typedef struct {
    Op *ops; int n, cap;
    LinkBox *links; int nl, lcap;
    int height;
} Layout;

Layout *layout_build(Node *doc, int width);
void    layout_free(Layout *l);
void    render_layout(FB *fb, Layout *l, int scroll_y, int clip_y0, int clip_y1, int scale);

/* ----------------------------------------------------------------- image */
const uint8_t *image_get(const char *url, int *w, int *h);
void image_set_base(const char *base);

/* -------------------------------------------------------------------- js */
void js_init(void);
void js_run(Node *doc, const char *baseurl);
void js_fire(Node *n, const char *type);
void js_pump(void);
int  js_dirty(void);
void js_clear_dirty(void);
void js_set_nav(void (*cb)(const char *url));
void js_set_alert(void (*cb)(const char *msg));

/* -------------------------------------------------------------------- ui */
int ui_main(const char *start_url);
void ui_set_assets(const char *dir);

#endif

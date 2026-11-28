#define _GNU_SOURCE
#include "rb.h"
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>

static FB g_fb;
static Input g_in;
static Layout *g_lay;
static Node *g_doc;
static char g_url[4096];
static char g_addr[4096];
static int g_addrlen;
static int g_scale = 1;
static int g_bar_h = 56, g_status_h = 24;
static int g_scroll, g_maxscroll;
static int g_kb, g_focus;
static int g_loading;
static int g_hist_n, g_hist_i;
static char *g_hist[64];
static char g_pending[4096];
static int g_has_pending;
static int g_running = 1;
static int g_exit_prompt = 0;
static int g_exit_yes_x, g_exit_yes_y, g_exit_yes_w, g_exit_yes_h;
static int g_exit_no_x, g_exit_no_y, g_exit_no_w, g_exit_no_h;
static char g_assets[512];

void ui_set_assets(const char *dir) {
    snprintf(g_assets, sizeof g_assets, "%s", dir ? dir : "/tmp/rbrowse");
}

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }

static void nav_cb(const char *url) {
    snprintf(g_pending, sizeof g_pending, "%s", url);
    g_has_pending = 1;
}

static void alert_cb(const char *msg) {
    logmsg("alert: %s", msg);
}

static void draw_text(int x, int y, const char *s, int px, uint32_t c) {
    font_draw(&g_fb, x, y + font_ascent(px), s, (int)strlen(s), px, c, 0, 0);
}

static void draw_text_clip(int x, int y, int maxw, const char *s, int px, uint32_t c) {
    int n = (int)strlen(s);
    int w = font_w(s, n, px, 0);
    if (w <= maxw) { draw_text(x, y, s, px, c); return; }
    int lo = 0, hi = n;
    while (lo < hi) {
        int mid = (lo + hi + 1) / 2;
        if (font_w(s, mid, px, 0) <= maxw) lo = mid; else hi = mid - 1;
    }
    font_draw(&g_fb, x, y + font_ascent(px), s, lo, px, c, 0, 0);
}

static void redraw(void);

static void show_loading(const char *url) {
    fb_fill(&g_fb, 0, 0, g_fb.w, g_fb.h, rgb(250, 250, 250));
    int px = 16 * g_scale;
    draw_text(20 * g_scale, g_fb.h / 2 - px, "Loading", px, rgb(40, 40, 40));
    draw_text(20 * g_scale, g_fb.h / 2 + px / 2, url, px / 2, rgb(90, 90, 90));
    fb_present(&g_fb);
}

static void free_page(void) {
    if (g_lay) { layout_free(g_lay); g_lay = NULL; }
    if (g_doc) { html_free(g_doc); g_doc = NULL; }
}

static void push_history(const char *u) {
    if (g_hist_n > 0 && g_hist_i >= 0 && !strcmp(g_hist[g_hist_i], u)) return;
    for (int i = g_hist_i + 1; i < g_hist_n; i++) free(g_hist[i]);
    if (g_hist_i + 1 < g_hist_n) g_hist_n = g_hist_i + 1;
    if (g_hist_n >= 64) {
        free(g_hist[0]);
        memmove(g_hist, g_hist + 1, 63 * sizeof(char *));
        g_hist_n--;
        g_hist_i--;
    }
    g_hist[g_hist_n++] = xstrdup(u);
    g_hist_i = g_hist_n - 1;
}

static void relayout(void) {
    if (!g_doc) return;
    css_style_tree(g_doc);
    if (g_lay) layout_free(g_lay);
    int cssw = g_fb.w / g_scale;
    g_lay = layout_build(g_doc, cssw);
    g_maxscroll = imax(0, g_lay->height * g_scale - (g_fb.h - g_bar_h - g_status_h));
    if (g_scroll > g_maxscroll) g_scroll = g_maxscroll;
}

static void navigate(const char *url, int push) {
    if (!url || !*url) return;
    snprintf(g_url, sizeof g_url, "%s", url);
    snprintf(g_addr, sizeof g_addr, "%s", url);
    g_addrlen = (int)strlen(g_addr);
    g_loading = 1;
    g_kb = 0;
    g_focus = 0;
    show_loading(url);
    if (push) push_history(url);

    HttpResp r;
    char err[512];
    if (http_get(url, &r, err, sizeof err) < 0) {
        free_page();
        g_doc = html_parse("<html><body><h2>Cannot load page</h2><p></p></body></html>", 52);
        Node *p = NULL;
        for (Node *c = g_doc->first; c; c = c->next)
            if (c->type == N_ELEM) for (Node *q = c->first; q; q = q->next)
                if (q->type == N_ELEM && !strcasecmp(q->tag, "p")) p = q;
        if (p) {
            Node *t = node_new(N_TEXT);
            char msg[700];
            snprintf(msg, sizeof msg, "%s", err);
            t->text = xstrdup(msg);
            t->textlen = (int)strlen(msg);
            node_append(p, t);
        }
        g_loading = 0;
        image_set_base(url);
        relayout();
        redraw();
        return;
    }

    free_page();
    const char *ct = r.ctype ? r.ctype : "";
    if (strstr(ct, "text/plain") || strstr(ct, "application/json")) {
        Buf b;
        buf_init(&b);
        buf_adds(&b, "<html><body><pre>");
        for (size_t i = 0; i < r.len; i++) {
            char c = r.body[i];
            if (c == '<') buf_adds(&b, "&lt;");
            else if (c == '>') buf_adds(&b, "&gt;");
            else if (c == '&') buf_adds(&b, "&amp;");
            else buf_addc(&b, c);
        }
        buf_adds(&b, "</pre></body></html>");
        g_doc = html_parse(b.p, b.n);
        buf_free(&b);
    } else {
        g_doc = html_parse(r.body, r.len);
    }
    image_set_base(r.url ? r.url : url);
    js_set_nav(nav_cb);
    js_set_alert(alert_cb);
    js_run(g_doc, url);
    g_loading = 0;
    relayout();
    g_scroll = 0;
    http_resp_free(&r);
    g_has_pending = 0;
    redraw();
}

static void follow_link(const char *href) {
    char next[4096];
    url_join(g_url, href, next, sizeof next);
    navigate(next, 1);
}

static int link_at(int x, int y, char *out, size_t n) {
    if (!g_lay) return 0;
    int cx = x / g_scale;
    int cy = (y - g_bar_h + g_scroll) / g_scale;
    for (int i = 0; i < g_lay->nl; i++) {
        LinkBox *b = &g_lay->links[i];
        if (cx >= b->x && cx < b->x + b->w && cy >= b->y && cy < b->y + b->h) {
            snprintf(out, n, "%s", b->href);
            return 1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------- keyboard */
static const char *KB_ROWS[] = {
    "1234567890",
    "qwertyuiop",
    "asdfghjkl",
    "zxcvbnm",
    "/:.-_?&=%@",
    NULL
};

static int kb_top(void) {
    return g_fb.h - 6 * (30 * g_scale) - 8;
}

static void kb_rect(int row, int idx, int *x, int *y, int *w, int *h) {
    int rows = 6;
    int kh = (g_fb.h - kb_top() - 8) / rows;
    int kw = (g_fb.w - 8) / 10;
    *h = kh - 4;
    *y = kb_top() + row * kh + 2;
    if (row < 5) {
        *x = 4 + idx * kw;
        *w = kw - 4;
    } else {
        int total = 10;
        if (idx == 0) { *x = 4; *w = kw * 5 - 4; }
        else if (idx == 1) { *x = 4 + kw * 5; *w = kw * 2 - 4; }
        else if (idx == 2) { *x = 4 + kw * 7; *w = kw * 2 - 4; }
        else { *x = 4 + kw * 9; *w = kw - 4; }
        (void)total;
    }
}

static void kb_draw(void) {
    int top = kb_top();
    fb_fill(&g_fb, 0, top, g_fb.w, g_fb.h - top, rgb(225, 225, 228));
    int px = 16 * g_scale;
    for (int r = 0; r < 5; r++) {
        int n = (int)strlen(KB_ROWS[r]);
        for (int i = 0; i < n; i++) {
            int x, y, w, h;
            kb_rect(r, i, &x, &y, &w, &h);
            fb_fill(&g_fb, x, y, w, h, rgb(255, 255, 255));
            char s[2] = { KB_ROWS[r][i], 0 };
            int tw = font_w(s, 1, px, 0);
            draw_text(x + (w - tw) / 2, y + (h - font_line_h(px)) / 2, s, px, rgb(30, 30, 30));
        }
    }
    int x, y, w, h;
    kb_rect(5, 0, &x, &y, &w, &h);
    fb_fill(&g_fb, x, y, w, h, rgb(255, 255, 255));
    draw_text(x + 10, y + (h - font_line_h(px)) / 2, "space", px, rgb(30, 30, 30));
    kb_rect(5, 1, &x, &y, &w, &h);
    fb_fill(&g_fb, x, y, w, h, rgb(255, 255, 255));
    draw_text(x + 10, y + (h - font_line_h(px)) / 2, "del", px, rgb(30, 30, 30));
    kb_rect(5, 2, &x, &y, &w, &h);
    fb_fill(&g_fb, x, y, w, h, rgb(180, 200, 240));
    draw_text(x + 10, y + (h - font_line_h(px)) / 2, "go", px, rgb(20, 20, 20));
    kb_rect(5, 3, &x, &y, &w, &h);
    fb_fill(&g_fb, x, y, w, h, rgb(230, 200, 200));
    draw_text(x + 8, y + (h - font_line_h(px)) / 2, "x", px, rgb(60, 20, 20));
}

static void kb_hit(int x, int y) {
    int top = kb_top();
    if (y < top) return;
    for (int r = 0; r < 6; r++) {
        int n = r < 5 ? (int)strlen(KB_ROWS[r]) : 4;
        for (int i = 0; i < n; i++) {
            int rx, ry, rw, rh;
            kb_rect(r, i, &rx, &ry, &rw, &rh);
            if (x >= rx && x < rx + rw && y >= ry && y < ry + rh) {
                if (r < 5) {
                    if (g_addrlen < (int)sizeof g_addr - 1) {
                        g_addr[g_addrlen++] = KB_ROWS[r][i];
                        g_addr[g_addrlen] = 0;
                    }
                } else if (i == 0) {
                    if (g_addrlen < (int)sizeof g_addr - 1) {
                        g_addr[g_addrlen++] = ' ';
                        g_addr[g_addrlen] = 0;
                    }
                } else if (i == 1) {
                    if (g_addrlen > 0) g_addr[--g_addrlen] = 0;
                } else if (i == 2) {
                    g_kb = 0;
                    g_focus = 0;
                    navigate(g_addr, 1);
                } else {
                    g_kb = 0;
                    g_focus = 0;
                }
                redraw();
                return;
            }
        }
    }
}

/* ---------------------------------------------------------------- chrome */
static void redraw(void) {
    fb_fill(&g_fb, 0, 0, g_fb.w, g_fb.h, rgb(255, 255, 255));
    int content_y = g_bar_h;
    int content_h = g_fb.h - g_bar_h - g_status_h;
    if (content_h < 10) content_h = 10;
    if (g_lay)
        render_layout(&g_fb, g_lay, g_scroll, content_y, content_y + content_h, g_scale);

    /* top bar */
    fb_fill(&g_fb, 0, 0, g_fb.w, g_bar_h, rgb(242, 242, 244));
    fb_fill(&g_fb, 0, g_bar_h - 1, g_fb.w, 1, rgb(200, 200, 205));
    int btn = g_bar_h;
    int px = 16 * g_scale;
    draw_text(btn / 4, (g_bar_h - font_line_h(px)) / 2, "<", px, rgb(30, 30, 30));
    draw_text(btn + btn / 4, (g_bar_h - font_line_h(px)) / 2, ">", px, rgb(30, 30, 30));
    draw_text(2 * btn + btn / 4, (g_bar_h - font_line_h(px)) / 2, "R", px, rgb(30, 30, 30));
    int ax = 3 * btn + 6;
    int aw = g_fb.w - ax - 2 * btn - 6;
    if (aw > 20) {
        fb_fill(&g_fb, ax, 6, aw, g_bar_h - 12, rgb(255, 255, 255));
        if (g_focus) {
            fb_fill(&g_fb, ax, 6, aw, 2, rgb(60, 120, 220));
            fb_fill(&g_fb, ax, g_bar_h - 8, aw, 2, rgb(60, 120, 220));
        }
        char shown[4096];
        snprintf(shown, sizeof shown, "%s", g_addr);
        draw_text_clip(ax + 8, (g_bar_h - font_line_h(px)) / 2, aw - 16, shown, px, rgb(30, 30, 30));
        int gox = g_fb.w - 2 * btn + btn / 4;
        draw_text(gox, (g_bar_h - font_line_h(px)) / 2, "Kb", px, rgb(20, 90, 200));
        int gox2 = g_fb.w - btn + btn / 4;
        draw_text(gox2, (g_bar_h - font_line_h(px)) / 2, "Go", px, rgb(20, 90, 200));
    }

    /* status */
    int sy = g_fb.h - g_status_h;
    fb_fill(&g_fb, 0, sy, g_fb.w, g_status_h, rgb(242, 242, 244));
    fb_fill(&g_fb, 0, sy, g_fb.w, 1, rgb(210, 210, 214));
    char st[512];
    if (g_loading) snprintf(st, sizeof st, "Loading...");
    else if (g_lay) snprintf(st, sizeof st, "%d%%", g_maxscroll ? (int)((long)g_scroll * 100 / g_maxscroll) : 100);
    else snprintf(st, sizeof st, "ready");
    draw_text_clip(8, sy + 2, g_fb.w - 16, st, 12 * g_scale, rgb(90, 90, 90));

    if (g_exit_prompt) {
        fb_fill(&g_fb, 0, 0, g_fb.w, g_fb.h, 0x88000000);
        int bw = 260 * g_scale, bh = 140 * g_scale;
        int bx = (g_fb.w - bw) / 2, by = (g_fb.h - bh) / 2;
        fb_fill(&g_fb, bx, by, bw, bh, rgb(250, 250, 250));
        fb_fill(&g_fb, bx, by, bw, 2, rgb(60, 120, 220));
        int px = 18 * g_scale;
        const char *msg = "Exit browser?";
        int tw = font_w(msg, (int)strlen(msg), px, 1);
        draw_text(bx + (bw - tw) / 2, by + 16 * g_scale, msg, px, rgb(30, 30, 30));
        int btnw = 90 * g_scale, btnh = 36 * g_scale;
        int byy = by + bh - btnh - 16 * g_scale;
        g_exit_yes_x = bx + 24 * g_scale; g_exit_yes_y = byy;
        g_exit_yes_w = btnw; g_exit_yes_h = btnh;
        g_exit_no_x = bx + bw - btnw - 24 * g_scale; g_exit_no_y = byy;
        g_exit_no_w = btnw; g_exit_no_h = btnh;
        fb_fill(&g_fb, g_exit_yes_x, g_exit_yes_y, g_exit_yes_w, g_exit_yes_h, rgb(200, 60, 60));
        const char *y = "Yes";
        int yw = font_w(y, 3, px, 1);
        draw_text(g_exit_yes_x + (btnw - yw) / 2, g_exit_yes_y + (btnh - font_line_h(px)) / 2, y, px, rgb(255, 255, 255));
        fb_fill(&g_fb, g_exit_no_x, g_exit_no_y, g_exit_no_w, g_exit_no_h, rgb(220, 220, 225));
        const char *n = "No";
        int nw = font_w(n, 2, px, 1);
        draw_text(g_exit_no_x + (btnw - nw) / 2, g_exit_no_y + (btnh - font_line_h(px)) / 2, n, px, rgb(30, 30, 30));
    }
    if (g_kb) kb_draw();
    fb_present(&g_fb);
}

static void go_back(void) {
    if (g_hist_i > 0) {
        g_hist_i--;
        navigate(g_hist[g_hist_i], 0);
    }
}

static void go_fwd(void) {
    if (g_hist_i + 1 < g_hist_n) {
        g_hist_i++;
        navigate(g_hist[g_hist_i], 0);
    }
}

static void handle_tap(int x, int y) {
    if (y >= g_fb.h - g_status_h) { g_exit_prompt = 1; redraw(); return; }
    if (g_exit_prompt) {
        if (x >= g_exit_yes_x && x < g_exit_yes_x + g_exit_yes_w &&
            y >= g_exit_yes_y && y < g_exit_yes_y + g_exit_yes_h) { g_running = 0; return; }
        if (x >= g_exit_no_x && x < g_exit_no_x + g_exit_no_w &&
            y >= g_exit_no_y && y < g_exit_no_y + g_exit_no_h) { g_exit_prompt = 0; redraw(); return; }
        return;
    }
    if (y < g_bar_h) {
        int btn = g_bar_h;
        if (x < btn) { go_back(); return; }
        if (x < 2 * btn) { go_fwd(); return; }
        if (x < 3 * btn) { navigate(g_url, 0); return; }
        if (x >= g_fb.w - 2 * btn && x < g_fb.w - btn) { g_kb = !g_kb; g_focus = g_kb; redraw(); return; }
        if (x >= g_fb.w - btn) { g_kb = 0; g_focus = 0; navigate(g_addr, 1); return; }
        g_focus = 1;
        g_kb = 1;
        redraw();
        return;
    }
    if (g_kb && y >= kb_top()) { kb_hit(x, y); return; }
    char href[4096];
    if (link_at(x, y, href, sizeof href)) {
        follow_link(href);
        return;
    }
    if (g_focus) { g_focus = 0; g_kb = 0; redraw(); }
}

static void key_char(int key, int shift) {
    char c = 0;
    if (key >= 2 && key <= 11) c = (char)('1' + key - 2);
    else if (key >= 16 && key <= 25) c = (char)((shift ? 'Q' : 'q') + key - 16);
    else if (key >= 30 && key <= 38) c = (char)((shift ? 'A' : 'a') + key - 30);
    else if (key >= 44 && key <= 50) c = (char)((shift ? 'Z' : 'z') + key - 44);
    else if (key == 57) c = ' ';
    else if (key == 13) c = '\n';
    else if (key == 52) c = '.';
    else if (key == 53) c = '/';
    else if (key == 12) c = '-';
    else if (key == 86) c = '_';
    else if (key == 2 && shift) c = '@';
    if (c == '\n') {
        if (g_focus) { g_kb = 0; g_focus = 0; navigate(g_addr, 1); }
        return;
    }
    if (c && g_focus && g_addrlen < (int)sizeof g_addr - 1) {
        g_addr[g_addrlen++] = c;
        g_addr[g_addrlen] = 0;
        redraw();
    }
}

static void handle_key(int key, int pressed) {
    if (!pressed) return;
    if (key == 1) { g_running = 0; return; }        /* ESC */
    if (key == 116 || key == 142 || key == 125) { g_exit_prompt = 1; redraw(); return; }  /* POWER/SLEEP */
    if (key == 14) {                                /* backspace */
        if (g_focus && g_addrlen > 0) { g_addr[--g_addrlen] = 0; redraw(); }
        return;
    }
    if (!g_focus) {
        if (key == 103) { if (g_scroll > 0) g_scroll -= 60 * g_scale; redraw(); } /* up */
        else if (key == 108) { g_scroll += 60 * g_scale; if (g_scroll > g_maxscroll) g_scroll = g_maxscroll; redraw(); }
        return;
    }
    key_char(key, 0);
}

int ui_main(const char *start_url) {
    if (fb_open(&g_fb) < 0) die("no framebuffer");
    g_scale = g_fb.w / 400;
    if (g_scale < 1) g_scale = 1;
    if (g_scale > 3) g_scale = 3;
    g_bar_h = imax(48, 18 * g_scale);
    g_status_h = imax(20, 8 * g_scale);

    char ttf[600];
    snprintf(ttf, sizeof ttf, "%s/Roboto-Regular.ttf", g_assets);
    if (font_init(ttf) < 0) die("font: %s", ttf);
    char ca[600];
    snprintf(ca, sizeof ca, "%s/cacert.pem", g_assets);
    tls_set_ca(ca);

    input_open(&g_in, g_fb.w, g_fb.h);
    js_init();
    js_set_nav(nav_cb);
    js_set_alert(alert_cb);

    fb_fill(&g_fb, 0, 0, g_fb.w, g_fb.h, rgb(255, 255, 255));
    fb_present(&g_fb);

    navigate(start_url ? start_url : "https://duckduckgo.com/html/", 1);

    int down_x = 0, down_y = 0, moved = 0, drag = 0, start_scroll = 0;
    long last_present = 0;
    while (g_running) {
        Event ev;
        long now = (long)time(NULL) * 1000;
        if (now - last_present > 200) { redraw(); last_present = now; }
        if (g_has_pending) {
            g_has_pending = 0;
            navigate(g_pending, 1);
        }
        js_pump();
        if (js_dirty()) {
            js_clear_dirty();
            relayout();
            redraw();
        }
        if (!input_poll(&g_in, &ev, 100)) continue;
        if (ev.t == EVT_KEY) { handle_key(ev.key, ev.pressed); continue; }
        if (ev.t == EVT_DOWN) {
            down_x = ev.x; down_y = ev.y; moved = 0; drag = 0; start_scroll = g_scroll;
        } else if (ev.t == EVT_MOVE) {
            int dy = ev.y - down_y;
            if (!moved && abs(dy) > 12 && ev.y >= g_bar_h) { drag = 1; moved = 1; }
            if (drag) {
                g_scroll = start_scroll - dy;
                if (g_scroll < 0) g_scroll = 0;
                if (g_scroll > g_maxscroll) g_scroll = g_maxscroll;
                redraw();
            } else if (abs(ev.x - down_x) > 12) moved = 1;
        } else if (ev.t == EVT_UP) {
            if (!moved) handle_tap(ev.x, ev.y);
            drag = 0;
        }
    }
    free_page();
    input_close(&g_in);
    fb_close(&g_fb);
    return 0;
}

#define _GNU_SOURCE
#include "rb.h"
#include <ctype.h>

static void op_push(Layout *L, Op op) {
    if (L->n >= L->cap) {
        L->cap = L->cap ? L->cap * 2 : 256;
        L->ops = xrealloc(L->ops, (size_t)L->cap * sizeof(Op));
    }
    L->ops[L->n++] = op;
}

static void link_push(Layout *L, int x, int y, int w, int h, const char *href) {
    if (!href) return;
    L->links = xrealloc(L->links, (size_t)(L->nl + 1) * sizeof(LinkBox));
    LinkBox *b = &L->links[L->nl++];
    b->x = x; b->y = y; b->w = w; b->h = h;
    b->href = xstrdup(href);
}

typedef struct {
    Layout *L;
    int x0, right;
    int cx, cy;
    int line_h;
    int line_start;
    int line_indent;
    Style *line_style;
} Flow;

static void flow_flush(Flow *f) {
    if (f->line_h == 0) return;
    int avail = f->right - f->x0;
    int w = f->cx - f->x0;
    int shift = 0;
    if (f->line_style) {
        if (f->line_style->align == 1) shift = (avail - w) / 2;
        else if (f->line_style->align == 2) shift = avail - w;
    }
    if (shift > 0) {
        for (int i = f->line_start; i < f->L->n; i++) f->L->ops[i].x += shift;
        for (int i = 0; i < f->L->nl; i++)
            if (f->L->links[i].y >= f->cy && f->L->links[i].y < f->cy + f->line_h)
                f->L->links[i].x += shift;
    }
    f->cy += f->line_h;
    f->cx = f->x0;
    f->line_h = 0;
    f->line_start = f->L->n;
}

static void flow_newline(Flow *f, int min_h) {
    if (f->line_h == 0) f->line_h = min_h;
    flow_flush(f);
}

static int space_w(Style *st) {
    return font_w(" ", 1, st->px, st->bold);
}

static void flow_word(Flow *f, const char *s, int len, Style *st, Node *link, int space_before) {
    if (len <= 0) return;
    int w = font_w(s, len, st->px, st->bold);
    int sw = space_before ? space_w(st) : 0;
    if (f->cx > f->x0 && f->cx + sw + w > f->right) flow_newline(f, 0);
    if (f->cx > f->x0) f->cx += sw;
    if (f->line_h == 0) {
        f->line_h = font_line_h(st->px);
        f->line_style = st;
        f->line_indent = f->cx - f->x0;
    } else {
        int lh = font_line_h(st->px);
        if (lh > f->line_h) f->line_h = lh;
    }
    Op op;
    memset(&op, 0, sizeof op);
    op.t = OP_TEXT;
    op.x = f->cx;
    op.y = f->cy;
    op.w = w;
    op.h = font_line_h(st->px);
    op.color = st->color;
    op.text = xstrndup(s, (size_t)len);
    op.len = len;
    op.px = st->px;
    op.bold = st->bold;
    op.italic = st->italic;
    op.underline = st->underline;
    op.link = link;
    op_push(f->L, op);
    if (link) {
        const char *href = node_attr(link, "href");
        if (href) link_push(f->L, f->cx, f->cy, w, f->line_h, href);
    }
    f->cx += w;
}

static void flow_image(Flow *f, Node *n, Style *st) {
    const char *src = node_attr(n, "src");
    if (!src) return;
    int iw = 0, ih = 0;
    const uint8_t *px = image_get(src, &iw, &ih);
    if (!px || iw <= 0 || ih <= 0) return;
    int maxw = f->right - f->x0;
    int w = iw, h = ih;
    if (w > maxw) { h = (int)((long)ih * maxw / iw); w = maxw; }
    if (f->cx > f->x0 && f->cx + w > f->right) flow_newline(f, 0);
    if (f->line_h < h) f->line_h = h;
    Op op;
    memset(&op, 0, sizeof op);
    op.t = OP_IMG;
    op.x = f->cx;
    op.y = f->cy + (f->line_h - h);
    op.w = w;
    op.h = h;
    op.img = px;
    op.iw = iw;
    op.ih = ih;
    op_push(f->L, op);
    if (f->cx > f->x0) f->cx += 2;
    f->cx += w;
}

static void flow_inline(Flow *f, Node *n, Style *st, Node *link, int space_before);

static void flow_text(Flow *f, const char *s, int len, Style *st, Node *link, int space_before) {
    if (st->pre) {
        int i = 0, start = 0;
        while (i <= len) {
            if (i == len || s[i] == '\n') {
                if (i > start) flow_word(f, s + start, i - start, st, link, 0);
                flow_newline(f, font_line_h(st->px));
                start = i + 1;
            }
            i++;
        }
        return;
    }
    int i = 0, start = -1;
    int sp = space_before;
    while (i <= len) {
        int is_space = (i == len) || isspace((unsigned char)s[i]);
        if (is_space) {
            if (start >= 0) {
                flow_word(f, s + start, i - start, st, link, sp);
                sp = 1;
                start = -1;
            }
            sp = 1;
        } else if (start < 0) start = i;
        i++;
    }
}

static void flow_inline(Flow *f, Node *n, Style *st, Node *link, int space_before) {
    for (Node *c = n->first; c; c = c->next) {
        if (c->type == N_TEXT) {
            flow_text(f, c->text ? c->text : "", c->textlen, st, link, space_before);
            space_before = 1;
            continue;
        }
        if (c->type != N_ELEM) continue;
        Style *cs = c->st ? c->st : st;
        if (cs->display == 2) continue;
        if (!strcasecmp(c->tag, "br")) {
            flow_newline(f, font_line_h(cs->px));
            space_before = 0;
            continue;
        }
        if (!strcasecmp(c->tag, "img")) {
            flow_image(f, c, cs);
            space_before = 0;
            continue;
        }
        Node *l2 = link;
        if (!strcasecmp(c->tag, "a") && node_attr(c, "href")) l2 = c;
        if (cs->display == 1 || cs->display == 3) {
            /* block inside inline context: break and let caller handle; approximate as inline */
        }
        flow_inline(f, c, cs, l2, space_before);
        space_before = 1;
    }
}

static int layout_node(Node *n, int x, int y, int width, Layout *L, int in_flow);

static int layout_block(Node *n, int x, int y, int width, Layout *L) {
    Style *st = n->st;
    if (!st || st->display == 2) return 0;
    if (!strcasecmp(n->tag, "br")) return 0;
    if (!strcasecmp(n->tag, "img")) {
        Flow f = { L, x, x + width, x, y, 0, L->n, 0, st };
        flow_image(&f, n, st);
        flow_flush(&f);
        return f.cy - y;
    }

    int outer_w = width - st->ml - st->mr;
    if (st->width >= 0 && st->width < outer_w) outer_w = st->width;
    if (outer_w < 8) outer_w = 8;
    int bx = x + st->ml;
    int cy = y + st->mt;
    int bg_index = -1;
    if (st->has_bg) {
        Op op;
        memset(&op, 0, sizeof op);
        op.t = OP_RECT;
        op.x = bx; op.y = cy; op.w = outer_w; op.h = 0;
        op.color = st->bg;
        bg_index = L->n;
        op_push(L, op);
    }
    int inner_x = bx + st->bw + st->pl;
    int inner_w = outer_w - 2 * st->bw - st->pl - st->pr;
    if (inner_w < 8) inner_w = 8;
    int inner_y = cy + st->bw + st->pt;

    if (st->display == 3) {
        Op op;
        memset(&op, 0, sizeof op);
        op.t = OP_TEXT;
        op.x = inner_x;
        op.y = inner_y;
        op.px = st->px;
        op.color = st->color;
        op.text = xstrdup("\xe2\x80\xa2");
        op.len = 3;
        op.bold = st->bold;
        op_push(L, op);
        inner_x += st->px;
        inner_w -= st->px;
    }

    Flow f = { L, inner_x, inner_x + inner_w, inner_x, inner_y, 0, L->n, 0, st };

    for (Node *c = n->first; c; c = c->next) {
        if (c->type == N_TEXT) {
            flow_text(&f, c->text ? c->text : "", c->textlen, st, NULL, 0);
            continue;
        }
        if (c->type != N_ELEM) continue;
        Style *cs = c->st ? c->st : st;
        if (cs->display == 2) continue;
        if (!strcasecmp(c->tag, "br")) { flow_newline(&f, font_line_h(st->px)); continue; }
        if (cs->display == 1 || cs->display == 3) {
            flow_flush(&f);
            int h = layout_block(c, inner_x, f.cy, inner_w, L);
            f.cy += h;
            f.cx = f.x0;
            f.line_h = 0;
            f.line_start = L->n;
        } else {
            Node *link = NULL;
            if (!strcasecmp(c->tag, "a") && node_attr(c, "href")) link = c;
            flow_inline(&f, c, cs, link, 1);
        }
    }
    flow_flush(&f);
    int bottom = f.cy;
    int total_h = bottom - cy + st->pb + st->bw;
    if (st->height >= 0 && st->height > total_h) total_h = st->height;
    if (total_h < 1) total_h = 1;
    if (bg_index >= 0) L->ops[bg_index].h = total_h;
    if (st->bw > 0 && st->has_bc) {
        Op op;
        memset(&op, 0, sizeof op);
        op.t = OP_RECT;
        op.color = st->bc;
        op.x = bx; op.y = cy; op.w = outer_w; op.h = st->bw;
        op_push(L, op);
        op.y = cy + total_h - st->bw; op_push(L, op);
        op.x = bx; op.y = cy; op.w = st->bw; op.h = total_h; op_push(L, op);
        op.x = bx + outer_w - st->bw; op_push(L, op);
    }
    return total_h + st->mt + st->mb;
}

static int layout_node(Node *n, int x, int y, int width, Layout *L, int in_flow) {
    (void)in_flow;
    if (n->type == N_TEXT) return 0;
    return layout_block(n, x, y, width, L);
}

Layout *layout_build(Node *doc, int width) {
    Layout *L = xcalloc(1, sizeof *L);
    L->cap = 512;
    L->ops = xcalloc((size_t)L->cap, sizeof(Op));
    L->n = 0;
    int y = 0;
    Node *root = NULL;
    for (Node *c = doc->first; c; c = c->next) {
        if (c->type == N_ELEM && !strcasecmp(c->tag, "html")) { root = c; break; }
    }
    if (!root) root = doc;
    for (Node *c = root->first; c; c = c->next) {
        if (c->type != N_ELEM) continue;
        int h = layout_block(c, 0, y, width, L);
        y += h;
    }
    L->height = y;
    return L;
}

void layout_free(Layout *l) {
    if (!l) return;
    for (int i = 0; i < l->n; i++) free(l->ops[i].text);
    for (int i = 0; i < l->nl; i++) free(l->links[i].href);
    free(l->ops);
    free(l->links);
    free(l);
}

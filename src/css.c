#define _GNU_SOURCE
#include "rb.h"
#include <ctype.h>

typedef struct { char *sel; char *decls; int spec; } Rule;

static Rule *g_rules;
static int g_nrules, g_rcap;

static Style *style_new(void) {
    Style *s = xcalloc(1, sizeof *s);
    s->color = 0xff202020;
    s->bg = 0xffffffff;
    s->has_bg = 1;
    s->px = 16;
    s->display = 0;
    s->width = -1;
    s->height = -1;
    return s;
}

static uint32_t parse_color(const char *v) {
    if (!v) return 0;
    while (*v == ' ') v++;
    if (*v == '#') {
        unsigned int r = 0, g = 0, b = 0;
        if (strlen(v) == 7) sscanf(v + 1, "%02x%02x%02x", &r, &g, &b);
        else if (strlen(v) == 4) {
            unsigned int rr, gg, bb;
            sscanf(v + 1, "%1x%1x%1x", &rr, &gg, &bb);
            r = rr * 17; g = gg * 17; b = bb * 17;
        }
        return rgb((int)r, (int)g, (int)b);
    }
    if (!strncasecmp(v, "rgb", 3)) {
        int r = 0, g = 0, b = 0;
        const char *p = strchr(v, '(');
        if (p) sscanf(p + 1, "%d,%d,%d", &r, &g, &b);
        return rgb(r, g, b);
    }
    struct { const char *n; uint32_t c; } tab[] = {
        {"black",0xff000000},{"white",0xffffffff},{"red",0xffd32f2f},
        {"green",0xff2e7d32},{"blue",0xff1565c0},{"gray",0xff808080},
        {"grey",0xff808080},{"silver",0xffc0c0c0},{"yellow",0xffffeb3b},
        {"orange",0xfff57c00},{"purple",0xff7b1fa2},{"navy",0xff000080},
        {"teal",0xff008080},{"maroon",0xff800000},{"olive",0xff808000},
        {"lime",0xff00ff00},{"aqua",0xff00ffff},{"fuchsia",0xffff00ff},
        {"transparent",0x00000000},{NULL,0}
    };
    for (int i = 0; tab[i].n; i++)
        if (!strcasecmp(v, tab[i].n)) return tab[i].c;
    return 0xff202020;
}

static int pxval(const char *v, int base) {
    if (!v) return 0;
    while (*v == ' ') v++;
    char *end = NULL;
    double d = strtod(v, &end);
    if (end == v) return 0;
    if (!strncmp(end, "em", 2)) return (int)(d * base);
    if (!strncmp(end, "pt", 2)) return (int)(d * 96.0 / 72.0);
    if (*end == '%') return (int)(d * base / 100.0);
    return (int)d;
}

static int kw_size(const char *v) {
    if (!strcasecmp(v, "xx-small")) return 10;
    if (!strcasecmp(v, "x-small")) return 12;
    if (!strcasecmp(v, "small")) return 14;
    if (!strcasecmp(v, "medium")) return 16;
    if (!strcasecmp(v, "large")) return 18;
    if (!strcasecmp(v, "x-large")) return 24;
    if (!strcasecmp(v, "xx-large")) return 32;
    return -1;
}

static void set_margin(Style *s, const char *v) {
    int vals[4] = {0}, n = 0;
    char tmp[256];
    snprintf(tmp, sizeof tmp, "%s", v);
    char *save = NULL;
    for (char *t = strtok_r(tmp, " \t", &save); t && n < 4; t = strtok_r(NULL, " \t", &save))
        vals[n++] = pxval(t, s->px);
    if (n == 1) { s->mt = s->mr = s->mb = s->ml = vals[0]; }
    else if (n == 2) { s->mt = s->mb = vals[0]; s->mr = s->ml = vals[1]; }
    else if (n == 3) { s->mt = vals[0]; s->mr = s->ml = vals[1]; s->mb = vals[2]; }
    else if (n >= 4) { s->mt = vals[0]; s->mr = vals[1]; s->mb = vals[2]; s->ml = vals[3]; }
}

static void set_pad(Style *s, const char *v) {
    int vals[4] = {0}, n = 0;
    char tmp[256];
    snprintf(tmp, sizeof tmp, "%s", v);
    char *save = NULL;
    for (char *t = strtok_r(tmp, " \t", &save); t && n < 4; t = strtok_r(NULL, " \t", &save))
        vals[n++] = pxval(t, s->px);
    if (n == 1) { s->pt = s->pr = s->pb = s->pl = vals[0]; }
    else if (n == 2) { s->pt = s->pb = vals[0]; s->pr = s->pl = vals[1]; }
    else if (n == 3) { s->pt = vals[0]; s->pr = s->pl = vals[1]; s->pb = vals[2]; }
    else if (n >= 4) { s->pt = vals[0]; s->pr = vals[1]; s->pb = vals[2]; s->pl = vals[3]; }
}

static void apply_decls(Style *s, const char *decls) {
    char tmp[4096];
    snprintf(tmp, sizeof tmp, "%s", decls);
    char *save = NULL;
    for (char *d = strtok_r(tmp, ";", &save); d; d = strtok_r(NULL, ";", &save)) {
        char *colon = strchr(d, ':');
        if (!colon) continue;
        *colon = 0;
        char *k = d, *v = colon + 1;
        while (*k == ' ') k++;
        while (*v == ' ') v++;
        char *ke = k + strlen(k);
        while (ke > k && isspace((unsigned char)ke[-1])) *--ke = 0;
        char *ve = v + strlen(v);
        while (ve > v && isspace((unsigned char)ve[-1])) *--ve = 0;
        if (!strcasecmp(k, "color")) s->color = parse_color(v);
        else if (!strcasecmp(k, "background-color")) { s->bg = parse_color(v); s->has_bg = 1; }
        else if (!strcasecmp(k, "background")) {
            if (v[0] == '#' || isalpha((unsigned char)v[0])) {
                uint32_t c = parse_color(v);
                if (c != 0xff202020 || !strncasecmp(v, "black", 5)) { s->bg = c; s->has_bg = 1; }
            }
        }
        else if (!strcasecmp(k, "font-size")) {
            int kw = kw_size(v);
            s->px = kw > 0 ? kw : pxval(v, s->px);
            if (s->px < 8) s->px = 8;
            if (s->px > 96) s->px = 96;
        }
        else if (!strcasecmp(k, "font-weight"))
            s->bold = (!strcasecmp(v, "bold") || atoi(v) >= 600);
        else if (!strcasecmp(k, "font-style")) s->italic = !strcasecmp(v, "italic");
        else if (!strcasecmp(k, "text-decoration")) {
            if (strstr(v, "underline")) s->underline = 1;
            if (strstr(v, "none")) s->underline = 0;
        }
        else if (!strcasecmp(k, "text-align")) {
            if (!strcasecmp(v, "center")) s->align = 1;
            else if (!strcasecmp(v, "right")) s->align = 2;
            else s->align = 0;
        }
        else if (!strcasecmp(k, "margin")) set_margin(s, v);
        else if (!strcasecmp(k, "margin-top")) s->mt = pxval(v, s->px);
        else if (!strcasecmp(k, "margin-right")) s->mr = pxval(v, s->px);
        else if (!strcasecmp(k, "margin-bottom")) s->mb = pxval(v, s->px);
        else if (!strcasecmp(k, "margin-left")) s->ml = pxval(v, s->px);
        else if (!strcasecmp(k, "padding")) set_pad(s, v);
        else if (!strcasecmp(k, "padding-top")) s->pt = pxval(v, s->px);
        else if (!strcasecmp(k, "padding-right")) s->pr = pxval(v, s->px);
        else if (!strcasecmp(k, "padding-bottom")) s->pb = pxval(v, s->px);
        else if (!strcasecmp(k, "padding-left")) s->pl = pxval(v, s->px);
        else if (!strcasecmp(k, "display")) {
            if (!strcasecmp(v, "none")) s->display = 2;
            else if (!strcasecmp(v, "block")) s->display = 1;
            else if (!strcasecmp(v, "inline")) s->display = 0;
            else if (!strcasecmp(v, "list-item")) s->display = 3;
        }
        else if (!strcasecmp(k, "width")) s->width = (v[0] == 'a') ? -1 : pxval(v, s->px);
        else if (!strcasecmp(k, "height")) s->height = (v[0] == 'a') ? -1 : pxval(v, s->px);
        else if (!strcasecmp(k, "line-height")) s->lh = pxval(v, s->px);
        else if (!strcasecmp(k, "white-space")) s->pre = !strcasecmp(v, "pre") || !strcasecmp(v, "pre-wrap");
        else if (!strcasecmp(k, "border")) {
            s->bw = 1; s->has_bc = 1; s->bc = 0xffcccccc;
            const char *hash = strchr(v, '#');
            if (hash) s->bc = parse_color(hash);
            else if (strstr(v, "solid") || strstr(v, "1px")) { s->bw = 1; }
        }
        else if (!strcasecmp(k, "border-width")) s->bw = pxval(v, 1);
        else if (!strcasecmp(k, "border-color")) { s->bc = parse_color(v); s->has_bc = 1; }
    }
}

static void ua_defaults(Style *s, const char *tag) {
    static const char *blocks[] = {
        "html","body","div","p","h1","h2","h3","h4","h5","h6","ul","ol","li",
        "table","tr","form","header","footer","nav","section","article","aside",
        "main","blockquote","pre","figure","hr","center","address","fieldset",
        "dl","dt","dd","td","th","tbody","thead","caption","details","summary", NULL
    };
    for (int i = 0; blocks[i]; i++)
        if (!strcasecmp(tag, blocks[i])) { s->display = 1; break; }
    if (!strcasecmp(tag, "body")) { s->mt = s->mb = 8; s->ml = s->mr = 8; }
    if (!strcasecmp(tag, "p")) { s->mt = 12; s->mb = 12; }
    if (!strcasecmp(tag, "h1")) { s->px = 32; s->bold = 1; s->mt = 16; s->mb = 12; }
    if (!strcasecmp(tag, "h2")) { s->px = 26; s->bold = 1; s->mt = 16; s->mb = 10; }
    if (!strcasecmp(tag, "h3")) { s->px = 22; s->bold = 1; s->mt = 14; s->mb = 8; }
    if (!strcasecmp(tag, "h4")) { s->px = 19; s->bold = 1; s->mt = 12; s->mb = 6; }
    if (!strcasecmp(tag, "h5")) { s->px = 17; s->bold = 1; s->mt = 10; s->mb = 4; }
    if (!strcasecmp(tag, "h6")) { s->px = 15; s->bold = 1; s->mt = 8; s->mb = 4; }
    if (!strcasecmp(tag, "b") || !strcasecmp(tag, "strong")) s->bold = 1;
    if (!strcasecmp(tag, "i") || !strcasecmp(tag, "em") || !strcasecmp(tag, "cite")) s->italic = 1;
    if (!strcasecmp(tag, "u") || !strcasecmp(tag, "ins")) s->underline = 1;
    if (!strcasecmp(tag, "a")) { s->color = 0xff1a5fb4; s->underline = 1; }
    if (!strcasecmp(tag, "li")) { s->display = 3; s->ml = 22; }
    if (!strcasecmp(tag, "blockquote")) { s->ml = 20; s->mr = 20; s->color = 0xff555555; }
    if (!strcasecmp(tag, "pre")) { s->pre = 1; s->bg = 0xfff5f5f5; s->has_bg = 1; s->pt = 6; s->pb = 6; }
    if (!strcasecmp(tag, "code")) { s->bg = 0xfff0f0f0; s->has_bg = 1; }
    if (!strcasecmp(tag, "hr")) { s->bw = 1; s->has_bc = 1; s->bc = 0xffdddddd; s->mt = 8; s->mb = 8; }
    if (!strcasecmp(tag, "td") || !strcasecmp(tag, "th")) { s->pt = s->pb = s->pl = s->pr = 4; s->bw = 1; s->has_bc = 1; s->bc = 0xffe0e0e0; }
    if (!strcasecmp(tag, "th")) s->bold = 1;
    if (!strcasecmp(tag, "center")) s->align = 1;
    if (!strcasecmp(tag, "head") || !strcasecmp(tag, "script") || !strcasecmp(tag, "style") ||
        !strcasecmp(tag, "title") || !strcasecmp(tag, "meta") || !strcasecmp(tag, "link") ||
        !strcasecmp(tag, "noscript") || !strcasecmp(tag, "template"))
        s->display = 2;
    if (!strcasecmp(tag, "input") || !strcasecmp(tag, "button") || !strcasecmp(tag, "select") ||
        !strcasecmp(tag, "textarea")) { s->bw = 1; s->has_bc = 1; s->bc = 0xff999999; s->pt = s->pb = 3; s->pl = s->pr = 5; }
    if (!strcasecmp(tag, "img")) { s->display = 0; }
}

static int match_compound(Node *n, const char *c, size_t len) {
    if (n->type != N_ELEM) return 0;
    size_t i = 0;
    if (len && c[0] == '*') i = 1;
    else {
        size_t j = 0;
        while (j < len && c[j] != '.' && c[j] != '#' && c[j] != ':') j++;
        if (j) {
            if (strlen(n->tag) != j || strncasecmp(n->tag, c, j)) return 0;
        }
        i = j;
    }
    while (i < len) {
        char kind = c[i++];
        size_t j = i;
        while (j < len && c[j] != '.' && c[j] != '#' && c[j] != ':') j++;
        char buf[128];
        size_t l = j - i < sizeof buf - 1 ? j - i : sizeof buf - 1;
        memcpy(buf, c + i, l);
        buf[l] = 0;
        if (kind == '.') { if (!node_has_class(n, buf)) return 0; }
        else if (kind == '#') { const char *id = node_attr(n, "id"); if (!id || strcmp(id, buf)) return 0; }
        else return 0;
        i = j;
    }
    return 1;
}

static int selector_match(Node *n, const char *sel) {
    /* split on spaces, match right to left */
    char parts[16][128];
    int np = 0;
    const char *p = sel;
    while (*p && np < 16) {
        while (*p == ' ' || *p == '>') p++;
        if (!*p) break;
        const char *e = p;
        int depth = 0;
        while (*e && (*e != ' ' || depth)) e++;
        size_t l = (size_t)(e - p);
        if (l >= sizeof parts[0]) l = sizeof parts[0] - 1;
        memcpy(parts[np], p, l);
        parts[np][l] = 0;
        np++;
        p = e;
    }
    if (!np) return 0;
    Node *cur = n;
    for (int i = np - 1; i >= 0; i--) {
        int matched = 0;
        while (cur && cur->type == N_ELEM) {
            if (match_compound(cur, parts[i], strlen(parts[i]))) { matched = 1; break; }
            if (i == np - 1) break;
            cur = cur->parent;
        }
        if (!matched) return 0;
        if (i > 0) cur = cur->parent;
    }
    return 1;
}

static int selector_spec(const char *s) {
    int spec = 0;
    for (const char *p = s; *p; p++) {
        if (*p == '#') spec += 100;
        else if (*p == '.') spec += 10;
        else if (isalpha((unsigned char)*p) && (p == s || p[-1] == ' ' || p[-1] == '>')) spec += 1;
    }
    return spec;
}

static void add_rule(const char *sel, const char *decls) {
    if (g_nrules >= g_rcap) {
        g_rcap = g_rcap ? g_rcap * 2 : 64;
        g_rules = xrealloc(g_rules, (size_t)g_rcap * sizeof(Rule));
    }
    Rule *r = &g_rules[g_nrules++];
    r->sel = xstrdup(sel);
    r->decls = xstrdup(decls);
    r->spec = selector_spec(sel);
}

static void parse_stylesheet(const char *css) {
    const char *p = css;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        if (*p == '@') {
            const char *brace = strchr(p, '{');
            if (!brace) break;
            int depth = 1;
            p = brace + 1;
            while (*p && depth) {
                if (*p == '{') depth++;
                else if (*p == '}') depth--;
                p++;
            }
            continue;
        }
        const char *brace = strchr(p, '{');
        if (!brace) break;
        const char *close = strchr(brace, '}');
        if (!close) break;
        char sel[1024];
        size_t sl = (size_t)(brace - p);
        if (sl >= sizeof sel) sl = sizeof sel - 1;
        memcpy(sel, p, sl);
        sel[sl] = 0;
        char *decls = xstrndup(brace + 1, (size_t)(close - brace - 1));
        /* comma separated selectors */
        char *save = NULL;
        for (char *s = strtok_r(sel, ",", &save); s; s = strtok_r(NULL, ",", &save)) {
            char *t = s;
            while (*t == ' ') t++;
            char *e = t + strlen(t);
            while (e > t && *e == 0) e--;
            while (e > t && isspace((unsigned char)e[-1])) *--e = 0;
            if (*t) add_rule(t, decls);
        }
        free(decls);
        p = close + 1;
    }
}

static void collect_sheets(Node *n) {
    for (Node *c = n->first; c; c = c->next) {
        if (c->type == N_ELEM) {
            if (!strcasecmp(c->tag, "style") && c->first && c->first->type == N_TEXT)
                parse_stylesheet(c->first->text);
            collect_sheets(c);
        }
    }
}

static void style_node(Node *n, Style *parent) {
    if (n->type != N_ELEM) return;
    Style *s = style_new();
    if (parent) {
        s->color = parent->color;
        s->px = parent->px;
        s->bold = parent->bold;
        s->italic = parent->italic;
        s->underline = parent->underline;
        s->align = parent->align;
        s->lh = parent->lh;
        s->pre = parent->pre;
    }
    ua_defaults(s, n->tag);
    int best = -1;
    for (int i = 0; i < g_nrules; i++) {
        if (g_rules[i].spec >= best && selector_match(n, g_rules[i].sel)) {
            apply_decls(s, g_rules[i].decls);
            best = g_rules[i].spec;
        }
    }
    const char *st = node_attr(n, "style");
    if (st) apply_decls(s, st);
    n->st = s;
    for (Node *c = n->first; c; c = c->next)
        if (c->type == N_ELEM) style_node(c, s);
}

void css_style_tree(Node *doc) {
    collect_sheets(doc);
    for (Node *c = doc->first; c; c = c->next)
        if (c->type == N_ELEM) style_node(c, NULL);
    for (int i = 0; i < g_nrules; i++) { free(g_rules[i].sel); free(g_rules[i].decls); }
    free(g_rules);
    g_rules = NULL; g_nrules = g_rcap = 0;
}

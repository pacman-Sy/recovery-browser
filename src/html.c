#define _GNU_SOURCE
#include "rb.h"
#include <ctype.h>

static int g_next_id = 1;

Node *node_new(int type) {
    Node *n = xcalloc(1, sizeof *n);
    n->type = type;
    n->id = g_next_id++;
    n->mh = 0;
    return n;
}

void node_append(Node *parent, Node *child) {
    child->parent = parent;
    child->next = NULL;
    if (parent->last) {
        parent->last->next = child;
        parent->last = child;
    } else {
        parent->first = parent->last = child;
    }
}

void node_remove(Node *child) {
    Node *p = child->parent;
    if (!p) return;
    Node *prev = NULL;
    for (Node *c = p->first; c; c = c->next) {
        if (c == child) {
            if (prev) prev->next = c->next;
            else p->first = c->next;
            if (p->last == c) p->last = prev;
            break;
        }
        prev = c;
    }
    child->parent = NULL;
    child->next = NULL;
}

const char *node_attr(Node *n, const char *k) {
    if (!n || n->type != N_ELEM) return NULL;
    for (int i = 0; i < n->nattrs; i++)
        if (!strcasecmp(n->attrs[i].k, k)) return n->attrs[i].v;
    return NULL;
}

void node_set_attr(Node *n, const char *k, const char *v) {
    for (int i = 0; i < n->nattrs; i++) {
        if (!strcasecmp(n->attrs[i].k, k)) {
            free(n->attrs[i].v);
            n->attrs[i].v = xstrdup(v ? v : "");
            return;
        }
    }
    n->attrs = xrealloc(n->attrs, (size_t)(n->nattrs + 1) * sizeof(Attr));
    n->attrs[n->nattrs].k = xstrdup(k);
    n->attrs[n->nattrs].v = xstrdup(v ? v : "");
    n->nattrs++;
}

int node_has_class(Node *n, const char *cls) {
    const char *c = node_attr(n, "class");
    if (!c) return 0;
    size_t cl = strlen(cls);
    const char *p = c;
    while (*p) {
        while (*p == ' ') p++;
        const char *e = p;
        while (*e && *e != ' ') e++;
        if ((size_t)(e - p) == cl && !strncmp(p, cls, cl)) return 1;
        p = e;
    }
    return 0;
}

void html_free(Node *n) {
    if (!n) return;
    Node *c = n->first;
    while (c) {
        Node *next = c->next;
        html_free(c);
        c = next;
    }
    free(n->tag);
    free(n->text);
    for (int i = 0; i < n->nattrs; i++) {
        free(n->attrs[i].k);
        free(n->attrs[i].v);
    }
    free(n->attrs);
    free(n->st);
    free(n);
}

static const char *void_tags[] = {
    "area","base","br","col","embed","hr","img","input","link","meta",
    "param","source","track","wbr", NULL
};

static int is_void(const char *t) {
    for (int i = 0; void_tags[i]; i++)
        if (!strcasecmp(t, void_tags[i])) return 1;
    return 0;
}

static void append_text(Node *parent, const char *s, size_t n) {
    if (!n) return;
    if (parent->last && parent->last->type == N_TEXT) {
        Node *t = parent->last;
        t->text = xrealloc(t->text, (size_t)t->textlen + n + 1);
        memcpy(t->text + t->textlen, s, n);
        t->textlen += (int)n;
        t->text[t->textlen] = 0;
        return;
    }
    Node *t = node_new(N_TEXT);
    t->text = xstrndup(s, n);
    t->textlen = (int)n;
    node_append(parent, t);
}

static void decode_entity(const char *s, size_t n, Buf *out) {
    if (n < 2) { buf_add(out, s, n); return; }
    char ent[32];
    size_t el = n - 2 < sizeof ent - 1 ? n - 2 : sizeof ent - 1;
    memcpy(ent, s + 1, el);
    ent[el] = 0;
    if (ent[0] == '#') {
        long cp = 0;
        if (ent[1] == 'x' || ent[1] == 'X') cp = strtol(ent + 2, NULL, 16);
        else cp = strtol(ent + 1, NULL, 10);
        if (cp > 0 && cp < 0x110000) {
            char u[4];
            int l;
            if (cp < 0x80) { u[0] = (char)cp; l = 1; }
            else if (cp < 0x800) {
                u[0] = (char)(0xc0 | (cp >> 6));
                u[1] = (char)(0x80 | (cp & 0x3f));
                l = 2;
            } else if (cp < 0x10000) {
                u[0] = (char)(0xe0 | (cp >> 12));
                u[1] = (char)(0x80 | ((cp >> 6) & 0x3f));
                u[2] = (char)(0x80 | (cp & 0x3f));
                l = 3;
            } else {
                u[0] = (char)(0xf0 | (cp >> 18));
                u[1] = (char)(0x80 | ((cp >> 12) & 0x3f));
                u[2] = (char)(0x80 | ((cp >> 6) & 0x3f));
                u[3] = (char)(0x80 | (cp & 0x3f));
                l = 4;
            }
            buf_add(out, u, (size_t)l);
            return;
        }
    }
    static const struct { const char *k; const char *v; } tab[] = {
        {"amp","&"},{"lt","<"},{"gt",">"},{"quot","\""},{"apos","'"},
        {"nbsp","\xc2\xa0"},{"copy","\xc2\xa9"},{"reg","\xc2\xae"},
        {"mdash","\xe2\x80\x94"},{"ndash","\xe2\x80\x93"},{"hellip","\xe2\x80\xa6"},
        {"laquo","\xc2\xab"},{"raquo","\xc2\xbb"},{"bull","\xe2\x80\xa2"},
        {"middot","\xc2\xb7"},{"times","\xc3\x97"},{"euro","\xe2\x82\xac"},
        {NULL,NULL}
    };
    for (int i = 0; tab[i].k; i++) {
        if (!strcmp(ent, tab[i].k)) { buf_adds(out, tab[i].v); return; }
    }
    buf_add(out, s, n);
}

static void flush_text(Node *parent, Buf *txt) {
    if (!txt->n) return;
    Buf dec;
    buf_init(&dec);
    const char *p = txt->p;
    const char *end = p + txt->n;
    while (p < end) {
        const char *amp = memchr(p, '&', (size_t)(end - p));
        if (!amp) { buf_add(&dec, p, (size_t)(end - p)); break; }
        buf_add(&dec, p, (size_t)(amp - p));
        const char *semi = memchr(amp, ';', (size_t)(end - amp));
        if (semi && semi - amp < 32) {
            decode_entity(amp, (size_t)(semi - amp + 1), &dec);
            p = semi + 1;
        } else {
            buf_addc(&dec, '&');
            p = amp + 1;
        }
    }
    if (dec.n) append_text(parent, dec.p, dec.n);
    buf_free(&dec);
    txt->n = 0;
    if (txt->p) txt->p[0] = 0;
}

static void implicit_close(Node *root, const char *tag) {
    static const char *pc[] = { "p","li","td","th","tr","option","dt","dd", NULL };
    int is_pc = 0;
    for (int i = 0; pc[i]; i++) if (!strcasecmp(tag, pc[i])) is_pc = 1;
    if (!is_pc) return;
    Node *n = root;
    if (n->type == N_ELEM) {
        if (!strcasecmp(tag, "li") && !strcasecmp(n->tag, "li")) { node_remove(n); return; }
        if (!strcasecmp(tag, "td") && (!strcasecmp(n->tag, "td") || !strcasecmp(n->tag, "th"))) { node_remove(n); return; }
        if (!strcasecmp(tag, "tr") && !strcasecmp(n->tag, "tr")) { node_remove(n); return; }
        if (!strcasecmp(tag, "p") && !strcasecmp(n->tag, "p")) { node_remove(n); return; }
    }
}

static int is_raw(const char *t) {
    return !strcasecmp(t, "script") || !strcasecmp(t, "style") || !strcasecmp(t, "textarea");
}

Node *html_parse(const char *s, size_t n) {
    Node *doc = node_new(N_DOC);
    doc->tag = xstrdup("#document");
    Node *cur = doc;
    Buf txt;
    buf_init(&txt);

    size_t i = 0;
    while (i < n) {
        char c = s[i];
        if (c != '<') {
            size_t j = i;
            while (j < n && s[j] != '<') j++;
            buf_add(&txt, s + i, j - i);
            i = j;
            continue;
        }
        if (i + 3 < n && !memcmp(s + i, "<!--", 4)) {
            flush_text(cur, &txt);
            const char *e = strstr(s + i + 4, "-->");
            i = e ? (size_t)(e - s) + 3 : n;
            continue;
        }
        if (i + 1 < n && s[i + 1] == '!') {
            flush_text(cur, &txt);
            const char *e = memchr(s + i, '>', n - i);
            i = e ? (size_t)(e - s) + 1 : n;
            continue;
        }
        if (i + 1 < n && s[i + 1] == '?') {
            const char *e = memchr(s + i, '>', n - i);
            i = e ? (size_t)(e - s) + 1 : n;
            continue;
        }
        if (i + 1 < n && s[i + 1] == '/') {
            flush_text(cur, &txt);
            size_t j = i + 2;
            while (j < n && (isalnum((unsigned char)s[j]) || s[j] == '-')) j++;
            char name[64];
            size_t ln = j - i - 2 < sizeof name - 1 ? j - i - 2 : sizeof name - 1;
            memcpy(name, s + i + 2, ln);
            name[ln] = 0;
            const char *e = memchr(s + j, '>', n - j);
            i = e ? (size_t)(e - s) + 1 : n;
            Node *p = cur;
            while (p && p->type == N_ELEM) {
                if (!strcasecmp(p->tag, name)) {
                    cur = p->parent ? p->parent : doc;
                    break;
                }
                p = p->parent;
            }
            if (!p || p->type != N_ELEM) cur = doc;
            continue;
        }
        /* opening tag */
        flush_text(cur, &txt);
        size_t j = i + 1;
        while (j < n && (isalnum((unsigned char)s[j]) || s[j] == '-')) j++;
        if (j == i + 1) { buf_addc(&txt, s[i]); i++; continue; }
        char name[64];
        size_t ln = j - i - 1 < sizeof name - 1 ? j - i - 1 : sizeof name - 1;
        memcpy(name, s + i + 1, ln);
        name[ln] = 0;
        for (char *q = name; *q; q++) *q = (char)tolower((unsigned char)*q);

        implicit_close(cur, name);
        Node *el = node_new(N_ELEM);
        el->tag = xstrdup(name);
        int selfclose = 0;
        while (j < n) {
            while (j < n && isspace((unsigned char)s[j])) j++;
            if (j < n && s[j] == '>') { j++; break; }
            if (j + 1 < n && s[j] == '/' && s[j + 1] == '>') { selfclose = 1; j += 2; break; }
            size_t ks = j;
            while (j < n && !isspace((unsigned char)s[j]) && s[j] != '=' && s[j] != '>' && s[j] != '/') j++;
            char key[128];
            size_t kl = j - ks < sizeof key - 1 ? j - ks : sizeof key - 1;
            memcpy(key, s + ks, kl);
            key[kl] = 0;
            while (j < n && isspace((unsigned char)s[j])) j++;
            char val[1024] = {0};
            if (j < n && s[j] == '=') {
                j++;
                while (j < n && isspace((unsigned char)s[j])) j++;
                if (j < n && (s[j] == '"' || s[j] == '\'')) {
                    char q = s[j++];
                    size_t vs = j;
                    while (j < n && s[j] != q) j++;
                    size_t vl = j - vs < sizeof val - 1 ? j - vs : sizeof val - 1;
                    memcpy(val, s + vs, vl);
                    val[vl] = 0;
                    if (j < n) j++;
                } else {
                    size_t vs = j;
                    while (j < n && !isspace((unsigned char)s[j]) && s[j] != '>') j++;
                    size_t vl = j - vs < sizeof val - 1 ? j - vs : sizeof val - 1;
                    memcpy(val, s + vs, vl);
                    val[vl] = 0;
                }
            }
            if (kl) node_set_attr(el, key, val);
        }
        node_append(cur, el);
        i = j;
        if (!is_void(name) && !selfclose) {
            cur = el;
            if (is_raw(name)) {
                char closebuf[80];
                snprintf(closebuf, sizeof closebuf, "</%s", name);
                const char *p = s + i;
                const char *e = NULL;
                while ((p = strcasestr(p, closebuf)) != NULL) { e = p; break; }
                size_t textlen = e ? (size_t)(e - (s + i)) : n - i;
                if (textlen) {
                    Node *t = node_new(N_TEXT);
                    t->text = xstrndup(s + i, textlen);
                    t->textlen = (int)textlen;
                    node_append(el, t);
                }
                if (e) {
                    const char *gt = memchr(e, '>', n - (size_t)(e - s));
                    i = gt ? (size_t)(gt - s) + 1 : n;
                } else i = n;
                cur = el->parent;
            }
        }
    }
    flush_text(cur, &txt);
    buf_free(&txt);
    return doc;
}

Node *html_parse_fragment(Node *ctx, const char *s, size_t n) {
    Node *frag = node_new(N_DOC);
    Node *doc = html_parse(s, n);
    for (Node *c = doc->first; c; ) {
        Node *next = c->next;
        node_remove(c);
        node_append(frag, c);
        c = next;
    }
    html_free(doc);
    (void)ctx;
    return frag;
}

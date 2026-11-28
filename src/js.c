#define _GNU_SOURCE
#include "rb.h"
#include "quickjs.h"
#include <ctype.h>
#include <time.h>
#include <unistd.h>

static JSRuntime *g_rt;
static JSContext *g_ctx;
static Node *g_doc;
static char g_url[4096];
static int g_dirty;
static int g_ready;
static void (*g_nav)(const char *) = NULL;
static void (*g_alert)(const char *) = NULL;

#define P(x) ((int64_t)(intptr_t)(x))
#define N(x) ((Node *)(intptr_t)(x))

static Node *walk_find(Node *n, const char *tag) {
    for (Node *c = n->first; c; c = c->next) {
        if (c->type == N_ELEM && !strcasecmp(c->tag, tag)) return c;
        Node *r = walk_find(c, tag);
        if (r) return r;
    }
    return NULL;
}

static Node *find_by_id(Node *n, const char *id) {
    for (Node *c = n->first; c; c = c->next) {
        if (c->type == N_ELEM) {
            const char *v = node_attr(c, "id");
            if (v && !strcmp(v, id)) return c;
            Node *r = find_by_id(c, id);
            if (r) return r;
        }
    }
    return NULL;
}

/* selector: space separated compounds, each tag / .class / #id / * */
static int sel_match_compound(Node *n, const char *c, size_t len) {
    if (n->type != N_ELEM) return 0;
    size_t i = 0;
    if (len && c[0] == '*') i = 1;
    else {
        size_t j = 0;
        while (j < len && c[j] != '.' && c[j] != '#') j++;
        if (j && (strlen(n->tag) != j || strncasecmp(n->tag, c, j))) return 0;
        i = j;
    }
    while (i < len) {
        char kind = c[i++];
        size_t j = i;
        while (j < len && c[j] != '.' && c[j] != '#') j++;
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

static int sel_match(Node *n, const char *sel) {
    char parts[12][96];
    int np = 0;
    const char *p = sel;
    while (*p && np < 12) {
        while (*p == ' ' || *p == '>') p++;
        if (!*p) break;
        const char *e = p;
        while (*e && *e != ' ' && *e != '>') e++;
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
        int ok = 0;
        while (cur && cur->type == N_ELEM) {
            if (sel_match_compound(cur, parts[i], strlen(parts[i]))) { ok = 1; break; }
            if (i == np - 1) break;
            cur = cur->parent;
        }
        if (!ok) return 0;
        if (i) cur = cur->parent;
    }
    return 1;
}

static void query_collect(Node *root, const char *sel, Node ***out, int *n, int *cap, int all) {
    for (Node *c = root->first; c; c = c->next) {
        if (c->type == N_ELEM) {
            if (sel_match(c, sel)) {
                if (*n >= *cap) {
                    *cap = *cap ? *cap * 2 : 16;
                    *out = xrealloc(*out, (size_t)*cap * sizeof(Node *));
                }
                (*out)[(*n)++] = c;
                if (!all) return;
            }
            query_collect(c, sel, out, n, cap, all);
            if (!all && *n) return;
        }
    }
}

static JSValue js_touch(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    g_dirty = 1;
    return JS_UNDEFINED;
}

static JSValue js_log(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    Buf b;
    buf_init(&b);
    for (int i = 0; i < argc; i++) {
        const char *s = JS_ToCString(ctx, argv[i]);
        if (s) { if (i) buf_addc(&b, ' '); buf_adds(&b, s); JS_FreeCString(ctx, s); }
    }
    logmsg("[js] %s", b.p ? b.p : "");
    buf_free(&b);
    return JS_UNDEFINED;
}

static JSValue js_alert(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    const char *s = argc ? JS_ToCString(ctx, argv[0]) : NULL;
    if (g_alert) g_alert(s ? s : "");
    if (s) JS_FreeCString(ctx, s);
    return JS_UNDEFINED;
}

static JSValue js_nav(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc && g_nav) {
        const char *s = JS_ToCString(ctx, argv[0]);
        if (s) { g_nav(s); JS_FreeCString(ctx, s); }
    }
    return JS_UNDEFINED;
}

static JSValue js_doc(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return JS_NewInt64(ctx, P(g_doc));
}

static JSValue js_body(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    Node *b = walk_find(g_doc, "body");
    return JS_NewInt64(ctx, P(b ? b : g_doc));
}

static JSValue js_head(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    Node *b = walk_find(g_doc, "head");
    return JS_NewInt64(ctx, P(b ? b : g_doc));
}

static JSValue js_title(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    Node *t = walk_find(g_doc, "title");
    if (t && t->first && t->first->type == N_TEXT)
        return JS_NewString(ctx, t->first->text);
    return JS_NewString(ctx, "");
}

static JSValue js_set_title(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    Node *t = walk_find(g_doc, "title");
    if (!t) {
        t = node_new(N_ELEM);
        t->tag = xstrdup("title");
        Node *h = walk_find(g_doc, "head");
        node_append(h ? h : g_doc, t);
    }
    for (Node *c = t->first; c; ) { Node *nx = c->next; node_remove(c); c = nx; }
    if (argc) {
        const char *s = JS_ToCString(ctx, argv[0]);
        if (s) {
            Node *tn = node_new(N_TEXT);
            tn->text = xstrdup(s);
            tn->textlen = (int)strlen(s);
            node_append(t, tn);
            JS_FreeCString(ctx, s);
        }
    }
    g_dirty = 1;
    return JS_UNDEFINED;
}

static JSValue js_create(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    const char *tag = argc ? JS_ToCString(ctx, argv[0]) : NULL;
    Node *n = node_new(N_ELEM);
    n->tag = xstrdup(tag ? tag : "div");
    for (char *p = n->tag; *p; p++) *p = (char)tolower((unsigned char)*p);
    if (tag) JS_FreeCString(ctx, tag);
    return JS_NewInt64(ctx, P(n));
}

static JSValue js_create_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    const char *s = argc ? JS_ToCString(ctx, argv[0]) : NULL;
    Node *n = node_new(N_TEXT);
    n->text = xstrdup(s ? s : "");
    n->textlen = (int)strlen(n->text);
    if (s) JS_FreeCString(ctx, s);
    return JS_NewInt64(ctx, P(n));
}

static JSValue js_append(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 2) return JS_UNDEFINED;
    int64_t pp, cp;
    JS_ToInt64(ctx, &pp, argv[0]);
    JS_ToInt64(ctx, &cp, argv[1]);
    Node *p = N(pp), *c = N(cp);
    if (p && c) { node_remove(c); node_append(p, c); g_dirty = 1; }
    return JS_UNDEFINED;
}

static JSValue js_insert_before(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 2) return JS_UNDEFINED;
    int64_t pp, cp, rp = 0;
    JS_ToInt64(ctx, &pp, argv[0]);
    JS_ToInt64(ctx, &cp, argv[1]);
    if (argc > 2) JS_ToInt64(ctx, &rp, argv[2]);
    Node *p = N(pp), *c = N(cp), *ref = rp ? N(rp) : NULL;
    if (!p || !c) return JS_UNDEFINED;
    node_remove(c);
    c->parent = p;
    if (ref && ref->parent == p) {
        Node *prev = NULL;
        for (Node *q = p->first; q && q != ref; q = q->next) prev = q;
        if (prev) { c->next = ref; prev->next = c; }
        else { c->next = p->first; p->first = c; }
    } else {
        node_append(p, c);
    }
    g_dirty = 1;
    return JS_UNDEFINED;
}

static JSValue js_remove(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc) {
        int64_t p;
        JS_ToInt64(ctx, &p, argv[0]);
        if (N(p)) { node_remove(N(p)); g_dirty = 1; }
    }
    return JS_UNDEFINED;
}

static JSValue js_parent(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int64_t p = 0;
    if (argc) JS_ToInt64(ctx, &p, argv[0]);
    Node *n = N(p);
    return JS_NewInt64(ctx, P(n && n->parent ? n->parent : NULL));
}

static JSValue js_next(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int64_t p = 0;
    if (argc) JS_ToInt64(ctx, &p, argv[0]);
    Node *n = N(p);
    return JS_NewInt64(ctx, P(n ? n->next : NULL));
}

static JSValue js_tag(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int64_t p = 0;
    if (argc) JS_ToInt64(ctx, &p, argv[0]);
    Node *n = N(p);
    return JS_NewString(ctx, n && n->tag ? n->tag : "");
}

static JSValue js_attr(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 2) return JS_NULL;
    int64_t p;
    JS_ToInt64(ctx, &p, argv[0]);
    const char *k = JS_ToCString(ctx, argv[1]);
    const char *v = k ? node_attr(N(p), k) : NULL;
    JSValue r = v ? JS_NewString(ctx, v) : JS_NULL;
    if (k) JS_FreeCString(ctx, k);
    return r;
}

static JSValue js_set_attr(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 3) return JS_UNDEFINED;
    int64_t p;
    JS_ToInt64(ctx, &p, argv[0]);
    const char *k = JS_ToCString(ctx, argv[1]);
    const char *v = JS_ToCString(ctx, argv[2]);
    if (k && N(p)) node_set_attr(N(p), k, v ? v : "");
    if (k) JS_FreeCString(ctx, k);
    if (v) JS_FreeCString(ctx, v);
    g_dirty = 1;
    return JS_UNDEFINED;
}

static JSValue js_del_attr(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 2) return JS_UNDEFINED;
    int64_t p;
    JS_ToInt64(ctx, &p, argv[0]);
    const char *k = JS_ToCString(ctx, argv[1]);
    Node *n = N(p);
    if (n && k) {
        for (int i = 0; i < n->nattrs; i++) {
            if (!strcasecmp(n->attrs[i].k, k)) {
                free(n->attrs[i].k);
                free(n->attrs[i].v);
                memmove(&n->attrs[i], &n->attrs[i + 1],
                        (size_t)(n->nattrs - i - 1) * sizeof(Attr));
                n->nattrs--;
                break;
            }
        }
    }
    if (k) JS_FreeCString(ctx, k);
    g_dirty = 1;
    return JS_UNDEFINED;
}

static JSValue js_children(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int64_t p = 0;
    if (argc) JS_ToInt64(ctx, &p, argv[0]);
    Node *n = N(p);
    JSValue arr = JS_NewArray(ctx);
    if (!n) return arr;
    uint32_t i = 0;
    for (Node *c = n->first; c; c = c->next)
        JS_SetPropertyUint32(ctx, arr, i++, JS_NewInt64(ctx, P(c)));
    return arr;
}

static void text_content(Node *n, Buf *b) {
    if (n->type == N_TEXT) { if (n->text) buf_add(b, n->text, (size_t)n->textlen); return; }
    if (n->type == N_ELEM && (!strcasecmp(n->tag, "script") || !strcasecmp(n->tag, "style"))) return;
    for (Node *c = n->first; c; c = c->next) text_content(c, b);
}

static JSValue js_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int64_t p = 0;
    if (argc) JS_ToInt64(ctx, &p, argv[0]);
    Buf b;
    buf_init(&b);
    if (N(p)) text_content(N(p), &b);
    JSValue r = JS_NewStringLen(ctx, b.p ? b.p : "", b.n);
    buf_free(&b);
    return r;
}

static void free_children(Node *n) {
    for (Node *c = n->first; c; ) {
        Node *nx = c->next;
        html_free(c);
        c = nx;
    }
    n->first = n->last = NULL;
}

static JSValue js_set_text(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 2) return JS_UNDEFINED;
    int64_t p;
    JS_ToInt64(ctx, &p, argv[0]);
    Node *n = N(p);
    if (!n) return JS_UNDEFINED;
    const char *s = JS_ToCString(ctx, argv[1]);
    if (n->type == N_TEXT) {
        free(n->text);
        n->text = xstrdup(s ? s : "");
        n->textlen = (int)strlen(n->text);
    } else {
        free_children(n);
        Node *t = node_new(N_TEXT);
        t->text = xstrdup(s ? s : "");
        t->textlen = (int)strlen(t->text);
        node_append(n, t);
    }
    if (s) JS_FreeCString(ctx, s);
    g_dirty = 1;
    return JS_UNDEFINED;
}

static void serialize(Node *n, Buf *b) {
    if (n->type == N_TEXT) {
        for (int i = 0; i < n->textlen; i++) {
            char c = n->text[i];
            if (c == '<') buf_adds(b, "&lt;");
            else if (c == '>') buf_adds(b, "&gt;");
            else if (c == '&') buf_adds(b, "&amp;");
            else buf_addc(b, c);
        }
        return;
    }
    if (n->type == N_DOC) {
        for (Node *c = n->first; c; c = c->next) serialize(c, b);
        return;
    }
    buf_addc(b, '<');
    buf_adds(b, n->tag);
    for (int i = 0; i < n->nattrs; i++) {
        buf_addc(b, ' ');
        buf_adds(b, n->attrs[i].k);
        buf_adds(b, "=\"");
        buf_adds(b, n->attrs[i].v);
        buf_addc(b, '"');
    }
    buf_addc(b, '>');
    for (Node *c = n->first; c; c = c->next) serialize(c, b);
    buf_adds(b, "</");
    buf_adds(b, n->tag);
    buf_addc(b, '>');
}

static JSValue js_html(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    int64_t p = 0;
    if (argc) JS_ToInt64(ctx, &p, argv[0]);
    Buf b;
    buf_init(&b);
    if (N(p)) for (Node *c = N(p)->first; c; c = c->next) serialize(c, &b);
    JSValue r = JS_NewStringLen(ctx, b.p ? b.p : "", b.n);
    buf_free(&b);
    return r;
}

static JSValue js_set_html(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 2) return JS_UNDEFINED;
    int64_t p;
    JS_ToInt64(ctx, &p, argv[0]);
    Node *n = N(p);
    if (!n) return JS_UNDEFINED;
    const char *s = JS_ToCString(ctx, argv[1]);
    if (s) {
        free_children(n);
        Node *frag = html_parse_fragment(n, s, strlen(s));
        for (Node *c = frag->first; c; ) {
            Node *nx = c->next;
            node_remove(c);
            node_append(n, c);
            c = nx;
        }
        html_free(frag);
        JS_FreeCString(ctx, s);
        g_dirty = 1;
    }
    return JS_UNDEFINED;
}

static JSValue js_by_id(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    const char *id = argc ? JS_ToCString(ctx, argv[0]) : NULL;
    Node *n = id ? find_by_id(g_doc, id) : NULL;
    if (id) JS_FreeCString(ctx, id);
    return JS_NewInt64(ctx, P(n));
}

static JSValue js_query(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 2) return JS_NULL;
    int64_t p;
    JS_ToInt64(ctx, &p, argv[0]);
    const char *sel = JS_ToCString(ctx, argv[1]);
    int all = 0;
    if (argc > 2) { int32_t a = 0; JS_ToInt32(ctx, &a, argv[2]); all = a; }
    Node **out = NULL;
    int n = 0, cap = 0;
    if (sel) query_collect(N(p), sel, &out, &n, &cap, all);
    if (sel) JS_FreeCString(ctx, sel);
    if (!all) {
        Node *r = n ? out[0] : NULL;
        free(out);
        return JS_NewInt64(ctx, P(r));
    }
    JSValue arr = JS_NewArray(ctx);
    for (int i = 0; i < n; i++)
        JS_SetPropertyUint32(ctx, arr, (uint32_t)i, JS_NewInt64(ctx, P(out[i])));
    free(out);
    return arr;
}

static JSValue js_style(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 3) return JS_UNDEFINED;
    int64_t p;
    JS_ToInt64(ctx, &p, argv[0]);
    Node *n = N(p);
    const char *k = JS_ToCString(ctx, argv[1]);
    const char *v = JS_ToCString(ctx, argv[2]);
    if (n && k && v) {
        Buf b;
        buf_init(&b);
        const char *old = node_attr(n, "style");
        if (old) buf_adds(&b, old);
        /* naive property replace: append, later wins in cascade */
        buf_adds(&b, ";");
        buf_adds(&b, k);
        buf_adds(&b, ":");
        buf_adds(&b, v);
        node_set_attr(n, "style", b.p ? b.p : "");
        buf_free(&b);
        g_dirty = 1;
    }
    if (k) JS_FreeCString(ctx, k);
    if (v) JS_FreeCString(ctx, v);
    return JS_UNDEFINED;
}

static JSValue js_get_style(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    (void)argc; (void)argv;
    return JS_NewString(ctx, "");
}

static JSValue js_write(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!argc) return JS_UNDEFINED;
    const char *s = JS_ToCString(ctx, argv[0]);
    if (s) {
        Node *body = walk_find(g_doc, "body");
        if (!body) body = g_doc;
        Node *frag = html_parse_fragment(body, s, strlen(s));
        for (Node *c = frag->first; c; ) {
            Node *nx = c->next;
            node_remove(c);
            node_append(body, c);
            c = nx;
        }
        html_free(frag);
        JS_FreeCString(ctx, s);
        g_dirty = 1;
    }
    return JS_UNDEFINED;
}

static JSValue js_href(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return JS_NewString(ctx, g_url);
}

static JSValue js_http(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (!argc) return JS_NULL;
    const char *u = JS_ToCString(ctx, argv[0]);
    if (!u) return JS_NULL;
    char full[4096];
    url_join(g_url, u, full, sizeof full);
    JS_FreeCString(ctx, u);
    HttpResp r;
    char err[256];
    if (http_get(full, &r, err, sizeof err) < 0) return JS_NULL;
    JSValue v = JS_NewStringLen(ctx, r.body, r.len);
    http_resp_free(&r);
    return v;
}

static void js_register(JSContext *ctx, const char *name, JSCFunction *fn, int len) {
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, name, JS_NewCFunction(ctx, fn, name, len));
    JS_FreeValue(ctx, g);
}

static const char *BOOTSTRAP =
"(function(){\n"
"  var G = globalThis;\n"
"  var E = G.__EProto = {};\n"
"  function wrap(p){ if(!p) return null; var o=Object.create(E); o.__p=p; return o; }\n"
"  G.__wrap = wrap;\n"
"  function def(n,f){ Object.defineProperty(E,n,{configurable:true,get:f}); }\n"
"  def('tagName',function(){return __tag(this.__p).toUpperCase();});\n"
"  def('nodeName',function(){return this.tagName;});\n"
"  def('parentNode',function(){return wrap(__parent(this.__p));});\n"
"  def('parentElement',function(){return this.parentNode;});\n"
"  def('nextSibling',function(){return wrap(__next(this.__p));});\n"
"  def('children',function(){return __children(this.__p).map(wrap);});\n"
"  def('childNodes',function(){return __children(this.__p).map(wrap);});\n"
"  def('firstChild',function(){var c=__children(this.__p);return c.length?wrap(c[0]):null;});\n"
"  def('lastChild',function(){var c=__children(this.__p);return c.length?wrap(c[c.length-1]):null;});\n"
"  Object.defineProperty(E,'textContent',{get:function(){return __text(this.__p);},set:function(v){__setText(this.__p,String(v));__touch();}});\n"
"  Object.defineProperty(E,'innerText',{get:function(){return __text(this.__p);},set:function(v){this.textContent=v;}});\n"
"  Object.defineProperty(E,'innerHTML',{get:function(){return __html(this.__p);},set:function(v){__setHtml(this.__p,String(v));__touch();}});\n"
"  Object.defineProperty(E,'id',{get:function(){return __attr(this.__p,'id')||'';},set:function(v){this.setAttribute('id',v);}});\n"
"  Object.defineProperty(E,'className',{get:function(){return __attr(this.__p,'class')||'';},set:function(v){this.setAttribute('class',v);}});\n"
"  Object.defineProperty(E,'style',{get:function(){var p=this.__p;return new Proxy({},{set:function(t,k,v){__style(p,k,String(v));__touch();return true;},get:function(t,k){return '';}});}});\n"
"  E.setAttribute=function(k,v){__setAttr(this.__p,k,String(v));__touch();};\n"
"  E.getAttribute=function(k){var v=__attr(this.__p,k);return v===null?null:v;};\n"
"  E.hasAttribute=function(k){return __attr(this.__p,k)!==null;};\n"
"  E.removeAttribute=function(k){__delAttr(this.__p,k);__touch();};\n"
"  E.appendChild=function(c){__append(this.__p,c.__p);__touch();return c;};\n"
"  E.append=function(){for(var i=0;i<arguments.length;i++){var c=arguments[i];if(typeof c==='string'){__append(this.__p,__createText(c));}else{__append(this.__p,c.__p);}}__touch();};\n"
"  E.removeChild=function(c){__remove(c.__p);__touch();return c;};\n"
"  E.remove=function(){__remove(this.__p);__touch();};\n"
"  E.insertBefore=function(c,r){__insertBefore(this.__p,c.__p,r?r.__p:0);__touch();return c;};\n"
"  E.querySelector=function(s){return wrap(__query(this.__p,s,0));};\n"
"  E.querySelectorAll=function(s){return __query(this.__p,s,1).map(wrap);};\n"
"  E.getElementsByTagName=function(t){return __query(this.__p,t,1).map(wrap);};\n"
"  E.getElementsByClassName=function(c){return __query(this.__p,'.'+c,1).map(wrap);};\n"
"  E.addEventListener=function(t,fn){addL(this.__p,t,fn);};\n"
"  E.removeEventListener=function(t,fn){var m=L.get(this.__p);if(m&&m[t]){var i=m[t].indexOf(fn);if(i>=0)m[t].splice(i,1);}};\n"
"  E.click=function(){__dispatch(this.__p,'click');};\n"
"  E.focus=function(){}; E.blur=function(){};\n"
"  E.getBoundingClientRect=function(){return {x:0,y:0,width:0,height:0,top:0,left:0,right:0,bottom:0};};\n"
"  Object.defineProperty(E,'classList',{get:function(){var p=this.__p;return {\n"
"    add:function(){for(var i=0;i<arguments.length;i++){var c=__attr(p,'class')||'';if((' '+c+' ').indexOf(' '+arguments[i]+' ')<0){__setAttr(p,'class',(c?c+' ':'')+arguments[i]);}}__touch();},\n"
"    remove:function(){for(var i=0;i<arguments.length;i++){var c=__attr(p,'class')||'';__setAttr(p,'class',(' '+c+' ').replace(' '+arguments[i]+' ',' ').trim());}__touch();},\n"
"    contains:function(c){var s=__attr(p,'class')||'';return (' '+s+' ').indexOf(' '+c+' ')>=0;},\n"
"    toggle:function(c){if(this.contains(c))this.remove(c);else this.add(c);}\n"
"  };} });\n"
"  var L = G.__listeners = new Map();\n"
"  function addL(p,t,fn){var m=L.get(p);if(!m){m={};L.set(p,m);}(m[t]=m[t]||[]).push(fn);}\n"
"  G.__dispatch=function(p,type){var ev={type:type,target:wrap(p),defaultPrevented:false,_stop:false,preventDefault:function(){this.defaultPrevented=true;},stopPropagation:function(){this._stop=true;}};\n"
"    for(var q=p;q;q=__parent(q)){var m=L.get(q);if(m&&m[type]){var a=m[type].slice();for(var i=0;i<a.length;i++){try{a[i].call(wrap(q),ev);}catch(e){__log('handler: '+e);}}}if(ev._stop)break;}};\n"
"  var timers=[],tid=1;\n"
"  G.setTimeout=function(fn,ms){var id=tid++;timers.push({id:id,fn:fn,at:Date.now()+(ms||0)});return id;};\n"
"  G.clearTimeout=function(id){for(var i=0;i<timers.length;i++)if(timers[i].id===id){timers.splice(i,1);break;}};\n"
"  G.__pump=function(){var now=Date.now();for(var i=0;i<timers.length;i++){if(timers[i].at<=now){var t=timers.splice(i,1)[0];i--;try{t.fn();}catch(e){__log('timer: '+e);}}}};\n"
"  function resp(b){return {ok:b!==null,status:b!==null?200:0,text:function(){return b||'';},json:function(){return JSON.parse(b||'null');}};}\n"
"  G.fetch=function(u){return Promise.resolve(resp(__http(String(u))));};\n"
"  G.XMLHttpRequest=function(){var self=this;this.readyState=0;this.status=0;this.responseText='';this.onload=null;this.onreadystatechange=null;\n"
"    this.open=function(m,u){self._u=u;};this.setRequestHeader=function(){};\n"
"    this.send=function(){var b=__http(self._u);self.status=b!==null?200:0;self.responseText=b||'';self.readyState=4;if(self.onreadystatechange)self.onreadystatechange();if(self.onload)self.onload();};};\n"
"  G.document={\n"
"    get body(){return wrap(__body());},\n"
"    get head(){return wrap(__head());},\n"
"    get documentElement(){return wrap(__doc());},\n"
"    getElementById:function(id){return wrap(__byId(id));},\n"
"    querySelector:function(s){return wrap(__query(__doc(),s,0));},\n"
"    querySelectorAll:function(s){return __query(__doc(),s,1).map(wrap);},\n"
"    getElementsByTagName:function(t){return __query(__doc(),t,1).map(wrap);},\n"
"    getElementsByClassName:function(c){return __query(__doc(),'.'+c,1).map(wrap);},\n"
"    createElement:function(t){return wrap(__create(t));},\n"
"    createTextNode:function(s){return wrap(__createText(s));},\n"
"    get title(){return __title();},set title(v){__setTitle(v);},\n"
"    write:function(h){__write(String(h));__touch();},\n"
"    addEventListener:function(t,fn){addL(__doc(),t,fn);},\n"
"    get cookie(){return '';},set cookie(v){}\n"
"  };\n"
"  G.location={get href(){return __href();},set href(v){__nav(String(v));},get hostname(){return '';},get pathname(){return '';},get protocol(){return 'https:';},assign:function(u){__nav(String(u));},replace:function(u){__nav(String(u));},reload:function(){__nav(__href());}};\n"
"  G.window=G; G.self=G; G.top=G;\n"
"  G.alert=function(m){__alert(String(m));};\n"
"  G.console={log:function(){__log(Array.prototype.join.call(arguments,' '));},warn:function(){__log(Array.prototype.join.call(arguments,' '));},error:function(){__log(Array.prototype.join.call(arguments,' '));},info:function(){__log(Array.prototype.join.call(arguments,' '));}};\n"
"})();\n";

void js_init(void) {
    if (g_rt) return;
    g_rt = JS_NewRuntime();
    if (!g_rt) die("js runtime");
    JS_SetMemoryLimit(g_rt, 64u << 20);
    JS_SetMaxStackSize(g_rt, 1u << 20);
    g_ctx = JS_NewContext(g_rt);
    if (!g_ctx) die("js context");
    js_register(g_ctx, "__touch", js_touch, 0);
    js_register(g_ctx, "__log", js_log, 1);
    js_register(g_ctx, "__alert", js_alert, 1);
    js_register(g_ctx, "__nav", js_nav, 1);
    js_register(g_ctx, "__doc", js_doc, 0);
    js_register(g_ctx, "__body", js_body, 0);
    js_register(g_ctx, "__head", js_head, 0);
    js_register(g_ctx, "__title", js_title, 0);
    js_register(g_ctx, "__setTitle", js_set_title, 1);
    js_register(g_ctx, "__create", js_create, 1);
    js_register(g_ctx, "__createText", js_create_text, 1);
    js_register(g_ctx, "__append", js_append, 2);
    js_register(g_ctx, "__insertBefore", js_insert_before, 3);
    js_register(g_ctx, "__remove", js_remove, 1);
    js_register(g_ctx, "__parent", js_parent, 1);
    js_register(g_ctx, "__next", js_next, 1);
    js_register(g_ctx, "__tag", js_tag, 1);
    js_register(g_ctx, "__attr", js_attr, 2);
    js_register(g_ctx, "__setAttr", js_set_attr, 3);
    js_register(g_ctx, "__delAttr", js_del_attr, 2);
    js_register(g_ctx, "__children", js_children, 1);
    js_register(g_ctx, "__text", js_text, 1);
    js_register(g_ctx, "__setText", js_set_text, 2);
    js_register(g_ctx, "__html", js_html, 1);
    js_register(g_ctx, "__setHtml", js_set_html, 2);
    js_register(g_ctx, "__byId", js_by_id, 1);
    js_register(g_ctx, "__query", js_query, 3);
    js_register(g_ctx, "__style", js_style, 3);
    js_register(g_ctx, "__getStyle", js_get_style, 2);
    js_register(g_ctx, "__write", js_write, 1);
    js_register(g_ctx, "__href", js_href, 0);
    js_register(g_ctx, "__http", js_http, 1);
    JSValue r = JS_Eval(g_ctx, BOOTSTRAP, strlen(BOOTSTRAP), "<boot>", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) {
        JSValue e = JS_GetException(g_ctx);
        const char *s = JS_ToCString(g_ctx, e);
        logmsg("bootstrap error: %s", s ? s : "?");
        if (s) JS_FreeCString(g_ctx, s);
        JS_FreeValue(g_ctx, e);
    }
    JS_FreeValue(g_ctx, r);
    g_ready = 1;
}

static void pump_jobs(void) {
    for (int i = 0; i < 64; i++) {
        JSContext *jc = NULL;
        int r = JS_ExecutePendingJob(g_rt, &jc);
        if (r <= 0) break;
    }
}

static void eval_code(const char *code, size_t len, const char *name) {
    JSValue r = JS_Eval(g_ctx, code, len, name, JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(r)) {
        JSValue e = JS_GetException(g_ctx);
        const char *s = JS_ToCString(g_ctx, e);
        logmsg("js error: %s", s ? s : "?");
        if (s) JS_FreeCString(g_ctx, s);
        JS_FreeValue(g_ctx, e);
    }
    JS_FreeValue(g_ctx, r);
    pump_jobs();
}

static void run_scripts(Node *n) {
    for (Node *c = n->first; c; c = c->next) {
        if (c->type != N_ELEM) continue;
        if (!strcasecmp(c->tag, "script")) {
            const char *src = node_attr(c, "src");
            const char *type = node_attr(c, "type");
            if (type && strstr(type, "json")) continue;
            if (src) {
                char full[4096];
                url_join(g_url, src, full, sizeof full);
                HttpResp r;
                char err[256];
                if (http_get(full, &r, err, sizeof err) == 0) {
                    eval_code(r.body, r.len, full);
                    http_resp_free(&r);
                } else logmsg("script fetch failed: %s", full);
            } else if (c->first && c->first->type == N_TEXT && c->first->text) {
                eval_code(c->first->text, (size_t)c->first->textlen, "<script>");
            }
        }
        run_scripts(c);
    }
}

void js_run(Node *doc, const char *baseurl) {
    js_init();
    g_doc = doc;
    snprintf(g_url, sizeof g_url, "%s", baseurl ? baseurl : "");
    g_dirty = 0;
    run_scripts(doc);
    /* let short timers (0-250ms) settle before the first layout */
    for (int i = 0; i < 12; i++) {
        js_pump();
        usleep(25000);
    }
}

void js_fire(Node *n, const char *type) {
    if (!g_ready || !g_ctx || !n) return;
    JSValue g = JS_GetGlobalObject(g_ctx);
    JSValue fn = JS_GetPropertyStr(g_ctx, g, "__dispatch");
    if (JS_IsFunction(g_ctx, fn)) {
        JSValue args[2] = { JS_NewInt64(g_ctx, P(n)), JS_NewString(g_ctx, type) };
        JSValue r = JS_Call(g_ctx, fn, JS_UNDEFINED, 2, args);
        JS_FreeValue(g_ctx, args[0]);
        JS_FreeValue(g_ctx, args[1]);
        JS_FreeValue(g_ctx, r);
    }
    JS_FreeValue(g_ctx, fn);
    JS_FreeValue(g_ctx, g);
    pump_jobs();
}

void js_pump(void) {
    if (!g_ready || !g_ctx) return;
    JSValue g = JS_GetGlobalObject(g_ctx);
    JSValue pump = JS_GetPropertyStr(g_ctx, g, "__pump");
    if (JS_IsFunction(g_ctx, pump)) {
        JSValue r = JS_Call(g_ctx, pump, JS_UNDEFINED, 0, NULL);
        JS_FreeValue(g_ctx, r);
    }
    JS_FreeValue(g_ctx, pump);
    JS_FreeValue(g_ctx, g);
    pump_jobs();
}

int js_dirty(void) { return g_dirty; }
void js_clear_dirty(void) { g_dirty = 0; }
void js_set_nav(void (*cb)(const char *)) { g_nav = cb; }
void js_set_alert(void (*cb)(const char *)) { g_alert = cb; }

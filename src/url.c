#define _GNU_SOURCE
#include "rb.h"

int url_parse(const char *s, Url *u) {
    memset(u, 0, sizeof *u);
    if (!s || !*s) return -1;
    const char *p = s;
    const char *colon = strstr(p, "://");
    if (colon) {
        size_t n = (size_t)(colon - p);
        if (n >= sizeof u->scheme) return -1;
        memcpy(u->scheme, p, n);
        u->scheme[n] = 0;
        for (size_t i = 0; i < n; i++)
            if (u->scheme[i] >= 'A' && u->scheme[i] <= 'Z')
                u->scheme[i] = (char)(u->scheme[i] - 'A' + 'a');
        p = colon + 3;
    } else {
        strcpy(u->scheme, "http");
    }
    u->port = strcmp(u->scheme, "https") == 0 ? 443 : 80;
    const char *slash = strchr(p, '/');
    const char *hostend = slash ? slash : p + strlen(p);
    const char *at = memchr(p, '@', (size_t)(hostend - p));
    if (at) p = at + 1;
    const char *portp = NULL;
    for (const char *q = p; q < hostend; q++)
        if (*q == ':') portp = q;
    size_t hn = (size_t)((portp ? portp : hostend) - p);
    if (hn >= sizeof u->host) return -1;
    memcpy(u->host, p, hn);
    u->host[hn] = 0;
    if (portp) u->port = atoi(portp + 1);
    if (slash) {
        snprintf(u->path, sizeof u->path, "%s", slash);
    } else {
        strcpy(u->path, "/");
    }
    return 0;
}

void url_join(const char *base, const char *rel, char *out, size_t n) {
    if (!rel || !*rel) { snprintf(out, n, "%s", base); return; }
    if (strstr(rel, "://")) { snprintf(out, n, "%s", rel); return; }
    Url b;
    if (url_parse(base, &b) < 0) { snprintf(out, n, "%s", rel); return; }
    if (rel[0] == '/') {
        snprintf(out, n, "%s://%s%s%s", b.scheme, b.host,
                 (b.port == (strcmp(b.scheme, "https") == 0 ? 443 : 80)) ? "" : "",
                 rel);
        return;
    }
    if (rel[0] == '#') {
        char tmp[4096];
        snprintf(tmp, sizeof tmp, "%s", b.path);
        char *hash = strchr(tmp, '#');
        if (hash) *hash = 0;
        snprintf(out, n, "%s://%s%s%s", b.scheme, b.host, tmp, rel);
        return;
    }
    char dir[4096];
    snprintf(dir, sizeof dir, "%s", b.path);
    char *q = strrchr(dir, '?');
    if (q) *q = 0;
    char *last = strrchr(dir, '/');
    if (last) last[1] = 0; else strcpy(dir, "/");
    char joined[4096];
    snprintf(joined, sizeof joined, "%s%s", dir, rel);
    /* normalize ./ and ../ */
    char norm[4096];
    size_t o = 0;
    const char *p = joined;
    norm[o++] = '/';
    while (*p) {
        while (*p == '/') p++;
        if (!*p) break;
        const char *e = p;
        while (*e && *e != '/') e++;
        size_t len = (size_t)(e - p);
        if (len == 1 && p[0] == '.') { /* skip */ }
        else if (len == 2 && p[0] == '.' && p[1] == '.') {
            if (o > 1) {
                o--;
                while (o > 0 && norm[o - 1] != '/') o--;
            }
        } else {
            if (o > 1) norm[o++] = '/';
            if (o + len >= sizeof norm) break;
            memcpy(norm + o, p, len);
            o += len;
        }
        p = e;
    }
    norm[o] = 0;
    snprintf(out, n, "%s://%s%s", b.scheme, b.host, norm);
}

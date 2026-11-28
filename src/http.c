#define _GNU_SOURCE
#include "rb.h"
#include <unistd.h>
#include <ctype.h>
#include <errno.h>

typedef struct { int fd; Tls *tls; } Conn;

static int conn_read(Conn *c, void *p, size_t n) {
    if (c->tls) return tls_read(c->tls, p, n);
    for (;;) {
        ssize_t r = read(c->fd, p, n);
        if (r < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        return (int)r;
    }
}

static int conn_write(Conn *c, const void *p, size_t n) {
    if (c->tls) return tls_write(c->tls, p, n);
    return net_send_all(c->fd, p, n);
}

static void conn_close(Conn *c) {
    if (c->tls) tls_close(c->tls);
    if (c->fd >= 0) close(c->fd);
    c->tls = NULL;
    c->fd = -1;
}

static char *trim(char *s) {
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) e--;
    *e = 0;
    return s;
}

static char *lower(char *s) {
    for (char *p = s; *p; p++) *p = (char)tolower((unsigned char)*p);
    return s;
}

static int read_headers(Conn *c, char *hdr, size_t cap) {
    size_t n = 0;
    while (n + 1 < cap) {
        char ch;
        int r = conn_read(c, &ch, 1);
        if (r <= 0) return -1;
        hdr[n++] = ch;
        if (n >= 4 && memcmp(hdr + n - 4, "\r\n\r\n", 4) == 0) {
            hdr[n] = 0;
            return 0;
        }
        if (n >= 2 && hdr[n - 1] == '\n' && hdr[n - 2] == '\n') {
            hdr[n] = 0;
            return 0;
        }
    }
    return -1;
}

static int read_all(Conn *c, Buf *b, size_t max) {
    char tmp[16384];
    for (;;) {
        int r = conn_read(c, tmp, sizeof tmp);
        if (r < 0) return -1;
        if (r == 0) return 0;
        buf_add(b, tmp, (size_t)r);
        if (b->n > max) return -1;
    }
}

static int read_exact(Conn *c, void *p, size_t n) {
    size_t off = 0;
    while (off < n) {
        int r = conn_read(c, (char *)p + off, n - off);
        if (r <= 0) return -1;
        off += (size_t)r;
    }
    return 0;
}

static int read_chunked(Conn *c, Buf *b, size_t max) {
    for (;;) {
        char line[64];
        size_t n = 0;
        for (;;) {
            char ch;
            int r = conn_read(c, &ch, 1);
            if (r <= 0) return -1;
            if (ch == '\n') break;
            if (ch != '\r' && n + 1 < sizeof line) line[n++] = ch;
        }
        line[n] = 0;
        long sz = strtol(line, NULL, 16);
        if (getenv("RB_DEBUG")) logmsg("chunk line '%s' sz=%ld", line, sz);
        if (sz <= 0) return 0;
        if (b->n + (size_t)sz > max) return -1;
        while (sz > 0) {
            char tmp[8192];
            size_t want = (size_t)sz < sizeof tmp ? (size_t)sz : sizeof tmp;
            int r = conn_read(c, tmp, want);
            if (r <= 0) { if (getenv("RB_DEBUG")) logmsg("chunk data read %d (want %zu, left %ld)", r, want, sz); return -1; }
            buf_add(b, tmp, (size_t)r);
            sz -= r;
        }
        char crlf[2];
        if (read_exact(c, crlf, 2) < 0) return -1;
    }
}

static int do_request(const char *url, HttpResp *out, char *err, size_t errlen, int depth);

int http_get(const char *url, HttpResp *r, char *err, size_t errlen) {
    memset(r, 0, sizeof *r);
    return do_request(url, r, err, errlen, 0);
}

void http_resp_free(HttpResp *r) {
    free(r->body);
    free(r->ctype);
    free(r->url);
    memset(r, 0, sizeof *r);
}

static int do_request(const char *url, HttpResp *out, char *err, size_t errlen, int depth) {
    if (depth > 8) { snprintf(err, errlen, "too many redirects"); return -1; }
    Url u;
    if (url_parse(url, &u) < 0) { snprintf(err, errlen, "bad url"); return -1; }
    if (strcmp(u.scheme, "http") && strcmp(u.scheme, "https")) {
        snprintf(err, errlen, "unsupported scheme %s", u.scheme);
        return -1;
    }
    char ip[64];
    if (net_resolve(u.host, ip, sizeof ip) < 0) {
        snprintf(err, errlen, "dns fail: %s", u.host);
        return -1;
    }
    int fd = net_connect(ip, u.port);
    if (fd < 0) { snprintf(err, errlen, "connect fail: %s:%d", ip, u.port); return -1; }

    Conn c = { fd, NULL };
    if (strcmp(u.scheme, "https") == 0) {
        c.tls = tls_connect(u.host, fd, err, errlen);
        if (!c.tls) { close(fd); return -1; }
    }

    Buf req;
    buf_init(&req);
    buf_addf(&req, "GET %s HTTP/1.1\r\n", u.path);
    if ((strcmp(u.scheme, "https") == 0 && u.port != 443) ||
        (strcmp(u.scheme, "http") == 0 && u.port != 80))
        buf_addf(&req, "Host: %s:%d\r\n", u.host, u.port);
    else
        buf_addf(&req, "Host: %s\r\n", u.host);
    buf_adds(&req, "User-Agent: Mozilla/5.0 (Linux; Android) rbrowse/1.0\r\n");
    buf_adds(&req, "Accept: text/html,application/xhtml+xml,text/plain,*/*\r\n");
    buf_adds(&req, "Accept-Encoding: identity\r\n");
    buf_adds(&req, "Accept-Language: en\r\n");
    buf_adds(&req, "Connection: close\r\n\r\n");
    int wr = conn_write(&c, req.p, req.n);
    buf_free(&req);
    if (wr < 0) {
        conn_close(&c);
        snprintf(err, errlen, "send fail");
        return -1;
    }

    char hdr[65536];
    if (read_headers(&c, hdr, sizeof hdr) < 0) {
        conn_close(&c);
        snprintf(err, errlen, "no response");
        return -1;
    }

    int status = 0;
    char *sp = strchr(hdr, ' ');
    if (sp) status = atoi(sp + 1);
    out->status = status;

    char *ctype = NULL, *loc = NULL, *enc = NULL;
    long clen = -1;
    char *save = NULL;
    char *line = strtok_r(hdr, "\n", &save);
    while (line) {
        char *cr = strchr(line, '\r');
        if (cr) *cr = 0;
        char *colon = strchr(line, ':');
        if (colon) {
            *colon = 0;
            char *k = lower(trim(line));
            char *v = trim(colon + 1);
            if (!strcmp(k, "content-type")) ctype = v;
            else if (!strcmp(k, "location")) loc = v;
            else if (!strcmp(k, "content-length")) clen = atol(v);
            else if (!strcmp(k, "transfer-encoding")) enc = v;
        }
        line = strtok_r(NULL, "\n", &save);
    }

    if (status >= 300 && status < 400 && loc && *loc) {
        char next[4096];
        url_join(url, loc, next, sizeof next);
        conn_close(&c);
        return do_request(next, out, err, errlen, depth + 1);
    }

    Buf body;
    buf_init(&body);
    int ok;
    if (enc && strstr(enc, "chunked")) ok = (read_chunked(&c, &body, 16u << 20) == 0);
    else if (clen >= 0) {
        ok = 0;
        while ((long)body.n < clen) {
            char tmp[16384];
            size_t want = (size_t)(clen - (long)body.n);
            if (want > sizeof tmp) want = sizeof tmp;
            int rd = conn_read(&c, tmp, want);
            if (rd <= 0) { if (getenv("RB_DEBUG")) logmsg("read %d at %zu/%ld", rd, body.n, clen); break; }
            buf_add(&body, tmp, (size_t)rd);
        }
        ok = ((long)body.n >= clen);
    } else ok = (read_all(&c, &body, 16u << 20) == 0);

    conn_close(&c);
    if (getenv("RB_DEBUG")) logmsg("body: enc=%s clen=%ld got=%zu ok=%d", enc?enc:"-", clen, body.n, ok);
    if (!ok) {
        buf_free(&body);
        snprintf(err, errlen, "body read fail (status %d)", status);
        return -1;
    }
    out->body = buf_take(&body);
    out->len = strlen(out->body);
    out->ctype = ctype ? xstrdup(ctype) : NULL;
    out->url = xstrdup(url);
    return 0;
}

#define _GNU_SOURCE
#include "rb.h"
#include <stdarg.h>
#include <time.h>
#include <unistd.h>

void *xmalloc(size_t n) {
    void *p = malloc(n ? n : 1);
    if (!p) die("oom");
    return p;
}
void *xcalloc(size_t n, size_t sz) {
    void *p = calloc(n ? n : 1, sz ? sz : 1);
    if (!p) die("oom");
    return p;
}
void *xrealloc(void *p, size_t n) {
    void *q = realloc(p, n ? n : 1);
    if (!q) die("oom");
    return q;
}
char *xstrdup(const char *s) {
    size_t n = strlen(s);
    char *p = xmalloc(n + 1);
    memcpy(p, s, n + 1);
    return p;
}
char *xstrndup(const char *s, size_t n) {
    char *p = xmalloc(n + 1);
    memcpy(p, s, n);
    p[n] = 0;
    return p;
}
void die(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fputs("rbrowse: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(1);
}
static FILE *logfp = NULL;
void logmsg(const char *fmt, ...) {
    if (!logfp) {
        logfp = fopen("/tmp/rbrowse.log", "a");
        if (!logfp) logfp = fopen("/sdcard/rbrowse.log", "a");
        if (!logfp) logfp = fopen("/data/rbrowse.log", "a");
    }
    va_list ap;
    va_start(ap, fmt);
    fputs("rbrowse: ", stderr);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    fflush(stderr);
    if (logfp) {
        fputs("rbrowse: ", logfp);
        va_list ap2;
        va_copy(ap2, ap);
        vfprintf(logfp, fmt, ap2);
        va_end(ap2);
        fputc('\n', logfp);
        fflush(logfp);
    }
    va_end(ap);
}

void buf_init(Buf *b) { b->p = NULL; b->n = b->cap = 0; }
void buf_free(Buf *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }
static void buf_grow(Buf *b, size_t need) {
    if (b->n + need + 1 <= b->cap) return;
    size_t cap = b->cap ? b->cap : 256;
    while (cap < b->n + need + 1) cap *= 2;
    b->p = xrealloc(b->p, cap);
    b->cap = cap;
}
void buf_add(Buf *b, const void *p, size_t n) {
    if (!n) return;
    buf_grow(b, n);
    memcpy(b->p + b->n, p, n);
    b->n += n;
    b->p[b->n] = 0;
}
void buf_adds(Buf *b, const char *s) { buf_add(b, s, strlen(s)); }
void buf_addc(Buf *b, char c) { buf_add(b, &c, 1); }
void buf_addf(Buf *b, const char *fmt, ...) {
    char tmp[1024];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n < sizeof tmp) { buf_add(b, tmp, (size_t)n); return; }
    char *big = xmalloc((size_t)n + 1);
    va_start(ap, fmt);
    vsnprintf(big, (size_t)n + 1, fmt, ap);
    va_end(ap);
    buf_add(b, big, (size_t)n);
    free(big);
}
char *buf_take(Buf *b) {
    char *p = b->p ? b->p : xstrdup("");
    b->p = NULL; b->n = b->cap = 0;
    return p;
}

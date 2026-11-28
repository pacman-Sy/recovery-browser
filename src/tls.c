#define _GNU_SOURCE
#include "rb.h"
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>

#include "mbedtls/ssl.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/error.h"

struct Tls {
    int fd;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt cacert;
    mbedtls_ctr_drbg_context drbg;
    mbedtls_entropy_context entropy;
    int ready;
};

static char g_ca_path[512];
static int g_ca_loaded;

void tls_set_ca(const char *path) {
    if (path) snprintf(g_ca_path, sizeof g_ca_path, "%s", path);
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len) {
    int fd = *(int *)ctx;
    if (net_send_all(fd, buf, len) < 0) return MBEDTLS_ERR_NET_SEND_FAILED;
    return (int)len;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len) {
    int fd = *(int *)ctx;
    ssize_t r = recv(fd, buf, len, 0);
    if (r == 0) return MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY;
    if (r < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK) return MBEDTLS_ERR_SSL_WANT_READ;
        if (errno == EINTR) return MBEDTLS_ERR_SSL_WANT_READ;
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
    return (int)r;
}

Tls *tls_connect(const char *host, int fd, char *err, size_t errlen) {
    Tls *t = xcalloc(1, sizeof *t);
    t->fd = fd;
    mbedtls_ssl_init(&t->ssl);
    mbedtls_ssl_config_init(&t->conf);
    mbedtls_x509_crt_init(&t->cacert);
    mbedtls_ctr_drbg_init(&t->drbg);
    mbedtls_entropy_init(&t->entropy);

    int r;
    if ((r = mbedtls_ctr_drbg_seed(&t->drbg, mbedtls_entropy_func, &t->entropy,
                                   (const unsigned char *)"rbrowse", 7)) != 0) {
        snprintf(err, errlen, "drbg seed: -0x%04x", -r);
        goto fail;
    }
    if (g_ca_path[0] && !g_ca_loaded) {
        if (mbedtls_x509_crt_parse_file(&t->cacert, g_ca_path) == 0) g_ca_loaded = 1;
    }
    if ((r = mbedtls_ssl_config_defaults(&t->conf, MBEDTLS_SSL_IS_CLIENT,
                                         MBEDTLS_SSL_TRANSPORT_STREAM,
                                         MBEDTLS_SSL_PRESET_DEFAULT)) != 0) {
        snprintf(err, errlen, "ssl config: -0x%04x", -r);
        goto fail;
    }
    mbedtls_ssl_conf_rng(&t->conf, mbedtls_ctr_drbg_random, &t->drbg);
    if (g_ca_loaded) {
        mbedtls_ssl_conf_ca_chain(&t->conf, &t->cacert, NULL);
        mbedtls_ssl_conf_authmode(&t->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    } else {
        mbedtls_ssl_conf_authmode(&t->conf, MBEDTLS_SSL_VERIFY_NONE);
    }
    if ((r = mbedtls_ssl_setup(&t->ssl, &t->conf)) != 0) {
        snprintf(err, errlen, "ssl setup: -0x%04x", -r);
        goto fail;
    }
    mbedtls_ssl_set_hostname(&t->ssl, host);
    mbedtls_ssl_set_bio(&t->ssl, &t->fd, bio_send, bio_recv, NULL);

    for (int i = 0; i < 64; i++) {
        r = mbedtls_ssl_handshake(&t->ssl);
        if (r == 0) break;
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        char eb[128] = {0};
        mbedtls_strerror(r, eb, sizeof eb);
        snprintf(err, errlen, "tls handshake: %s (-0x%04x)", eb, -r);
        goto fail;
    }
    if (r != 0) {
        snprintf(err, errlen, "tls handshake timeout");
        goto fail;
    }
    t->ready = 1;
    return t;

fail:
    mbedtls_ssl_free(&t->ssl);
    mbedtls_ssl_config_free(&t->conf);
    mbedtls_x509_crt_free(&t->cacert);
    mbedtls_ctr_drbg_free(&t->drbg);
    mbedtls_entropy_free(&t->entropy);
    free(t);
    return NULL;
}

int tls_read(Tls *t, void *p, size_t n) {
    for (;;) {
        int r = mbedtls_ssl_read(&t->ssl, p, n);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
        if (r < 0) { if (getenv("RB_DEBUG")) { char b[128]={0}; mbedtls_strerror(r,b,sizeof b); logmsg("tls_read -0x%04x %s", -r, b);} return -1; }
        return r;
    }
}

int tls_write(Tls *t, const void *p, size_t n) {
    const unsigned char *c = p;
    size_t off = 0;
    while (off < n) {
        int r = mbedtls_ssl_write(&t->ssl, c + off, n - off);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (r < 0) return -1;
        off += (size_t)r;
    }
    return 0;
}

void tls_close(Tls *t) {
    if (!t) return;
    mbedtls_ssl_close_notify(&t->ssl);
    mbedtls_ssl_free(&t->ssl);
    mbedtls_ssl_config_free(&t->conf);
    mbedtls_x509_crt_free(&t->cacert);
    mbedtls_ctr_drbg_free(&t->drbg);
    mbedtls_entropy_free(&t->entropy);
    free(t);
}

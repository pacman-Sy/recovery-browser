#define _GNU_SOURCE
#include "rb.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/time.h>
#include <errno.h>
#include <poll.h>
#include <time.h>

static uint16_t rd16(const unsigned char *p) { return (uint16_t)((p[0] << 8) | p[1]); }

static int dns_query(const char *server, const char *host, char *ip, size_t iplen) {
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct timeval tv = { 3, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);

    unsigned char q[512];
    size_t n = 0;
    uint16_t id = (uint16_t)(time(NULL) & 0xffff);
    q[n++] = (unsigned char)(id >> 8); q[n++] = (unsigned char)id;
    q[n++] = 0x01; q[n++] = 0x00; /* RD */
    q[n++] = 0; q[n++] = 1; q[n++] = 0; q[n++] = 0;
    q[n++] = 0; q[n++] = 0; q[n++] = 0; q[n++] = 0;
    const char *p = host;
    while (*p) {
        const char *e = strchr(p, '.');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len == 0 || len > 63 || n + len + 2 >= sizeof q) { close(fd); return -1; }
        q[n++] = (unsigned char)len;
        memcpy(q + n, p, len);
        n += len;
        if (!e) break;
        p = e + 1;
    }
    q[n++] = 0;
    q[n++] = 0; q[n++] = 1; /* A */
    q[n++] = 0; q[n++] = 1; /* IN */

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons(53);
    if (inet_pton(AF_INET, server, &sa.sin_addr) != 1) { close(fd); return -1; }
    if (sendto(fd, q, n, 0, (struct sockaddr *)&sa, sizeof sa) < 0) { close(fd); return -1; }

    unsigned char r[1024];
    ssize_t rn = recv(fd, r, sizeof r, 0);
    close(fd);
    if (rn < 12) return -1;
    if (rd16(r) != id) return -1;
    int qd = rd16(r + 4), an = rd16(r + 6);
    size_t o = 12;
    for (int i = 0; i < qd; i++) {
        while (o < (size_t)rn && r[o]) {
            if ((r[o] & 0xc0) == 0xc0) { o += 2; goto qdone; }
            o += (size_t)r[o] + 1;
        }
        o++;
qdone:
        o += 4;
    }
    for (int i = 0; i < an && o + 10 < (size_t)rn; i++) {
        if ((r[o] & 0xc0) == 0xc0) o += 2;
        else { while (o < (size_t)rn && r[o]) o += (size_t)r[o] + 1; o++; }
        if (o + 10 > (size_t)rn) return -1;
        uint16_t type = rd16(r + o), cls = rd16(r + o + 2);
        uint16_t rdlen = rd16(r + o + 8);
        o += 10;
        if (type == 1 && cls == 1 && rdlen == 4 && o + 4 <= (size_t)rn) {
            struct in_addr a;
            memcpy(&a, r + o, 4);
            if (inet_ntop(AF_INET, &a, ip, (socklen_t)iplen)) return 0;
        }
        o += rdlen;
    }
    return -1;
}

int net_resolve(const char *host, char *ip, size_t iplen) {
    struct in_addr a4;
    if (inet_pton(AF_INET, host, &a4) == 1) {
        snprintf(ip, iplen, "%s", host);
        return 0;
    }
    char servers[4][64];
    int ns = 0;
    FILE *f = fopen("/etc/resolv.conf", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof line, f) && ns < 4) {
            char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (strncmp(p, "nameserver", 10) == 0) {
                p += 10;
                while (*p == ' ' || *p == '\t') p++;
                char *e = p;
                while (*e && *e != '\n' && *e != ' ' && *e != '\t') e++;
                *e = 0;
                if (*p) snprintf(servers[ns++], 64, "%s", p);
            }
        }
        fclose(f);
    }
    if (ns == 0) {
        snprintf(servers[ns++], 64, "1.1.1.1");
        snprintf(servers[ns++], 64, "8.8.8.8");
    }
    for (int i = 0; i < ns; i++)
        if (dns_query(servers[i], host, ip, iplen) == 0) return 0;
    return -1;
}

int net_connect(const char *ip, int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int fl = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof sa);
    sa.sin_family = AF_INET;
    sa.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, ip, &sa.sin_addr) != 1) { close(fd); return -1; }
    int r = connect(fd, (struct sockaddr *)&sa, sizeof sa);
    if (r < 0 && errno != EINPROGRESS) { close(fd); return -1; }
    if (r < 0) {
        struct pollfd p = { fd, POLLOUT, 0 };
        if (poll(&p, 1, 10000) <= 0) { close(fd); return -1; }
        int err = 0;
        socklen_t len = sizeof err;
        if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) < 0 || err) {
            close(fd);
            return -1;
        }
    }
    fcntl(fd, F_SETFL, fl);
    struct timeval tv = { 20, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
    return fd;
}

int net_send_all(int fd, const void *p, size_t n) {
    const char *c = p;
    size_t off = 0;
    while (off < n) {
        ssize_t w = send(fd, c + off, n - off, MSG_NOSIGNAL);
        if (w <= 0) {
            if (w < 0 && errno == EINTR) continue;
            return -1;
        }
        off += (size_t)w;
    }
    return 0;
}

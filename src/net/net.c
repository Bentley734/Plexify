// net.c - HTTP(S) on the console (libSceHttp + libSceSsl).
// From FruitBasket (apps/fruitbasket/net.c, same author, GPL-3.0). Changes for FruityFish: request headers,
// a streaming reader, init under a mutex (the cover thread and the player both fetch), timeouts, NUL-terminated
// bodies, a FruityFish user agent.
//
// A payload has no access to the system's root certificates: every server fails verification with "unknown CA"
// (verify error 0x20; measured in FruitBasket). The SSL callback accepts that one error and no other (a wrong name,
// an expired certificate still fail). So https:// to a media server is encrypted but the server isn't
// authenticated. Plain http:// works as well.
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "net.h"
#include "../config.h"

int sceNetInit(void);
int sceNetPoolCreate(const char *, int, int);
int sceSslInit(size_t);
int sceHttpInit(int, int, size_t);
int sceHttpCreateTemplate(int, const char *, int, int);
int sceHttpCreateConnectionWithURL(int, const char *, bool);
int sceHttpCreateRequestWithURL(int, int, const char *, uint64_t);
int sceHttpAddRequestHeader(int, const char *, const char *, uint32_t);
int sceHttpSetConnectTimeOut(int, uint32_t);
int sceHttpSetRecvTimeOut(int, uint32_t);
int sceHttpSendRequest(int, const void *, size_t);
int sceHttpGetStatusCode(int, int *);
int sceHttpGetResponseContentLength(int, int *, uint64_t *);
int sceHttpReadData(int, void *, size_t);
int sceHttpDeleteRequest(int);
int sceHttpDeleteConnection(int);
int sceHttpsGetSslError(int, int *, uint32_t *);
int sceHttpsSetSslCallback(int, int (*)(int, unsigned int, void *const *, int, void *), void *);

#define VERIFY_UNKNOWN_CA 0x20
#define HDR_OVERWRITE 0
_Thread_local char net_why[96];
static int g_tmpl = -1;
static pthread_mutex_t g_init = PTHREAD_MUTEX_INITIALIZER;

static int ssl_cb(int ssl, unsigned int err, void *const *certs, int n, void *arg) {
    (void)ssl; (void)certs; (void)n; (void)arg;
    if (err & ~VERIFY_UNKNOWN_CA) snprintf(net_why, sizeof net_why, "certificate refused (verify error %x)", err);
    return err & ~VERIFY_UNKNOWN_CA ? -1 : 0;
}
static int net_init(void) {
    pthread_mutex_lock(&g_init);
    if (g_tmpl < 0) {
        int r = sceNetInit();
        int pool = sceNetPoolCreate("fruityfish", 128 * 1024, 0);
        int ssl = pool < 0 ? -1 : sceSslInit(256 * 1024);
        int http = ssl < 0 ? -1 : sceHttpInit(pool, ssl, 256 * 1024);
        g_tmpl = http < 0 ? -1 : sceHttpCreateTemplate(http, APP_NAME "/" APP_VERSION, 2, 1);
        if (g_tmpl >= 0) sceHttpsSetSslCallback(g_tmpl, ssl_cb, NULL);
        else snprintf(net_why, sizeof net_why, "init: net %x pool %x ssl %x http %x tmpl %x", r, pool, ssl, http, g_tmpl);
    }
    int ok = g_tmpl >= 0;
    pthread_mutex_unlock(&g_init);
    return ok ? 0 : -1;
}

// "Name: value\r\n" lines -> request headers
static int add_headers(int req, const char *h) {
    while (h && *h) {
        const char *eol = strstr(h, "\r\n"), *end = eol ? eol : h + strlen(h), *colon = memchr(h, ':', (size_t)(end - h));
        if (colon) {
            char name[64], value[4096];
            size_t nl = (size_t)(colon - h), vl;
            const char *v = colon + 1; while (v < end && *v == ' ') v++;
            vl = (size_t)(end - v);
            if (nl < sizeof name && vl < sizeof value) {
                memcpy(name, h, nl); name[nl] = 0; memcpy(value, v, vl); value[vl] = 0;
                if (sceHttpAddRequestHeader(req, name, value, HDR_OVERWRITE) < 0) return -1;
            } else return -1;
        } else return -1;
        h = eol ? eol + 2 : end;
    }
    return 0;
}

struct net_stream { int conn, req; long long len; };

int net_open(const char *url, const char *headers, net_stream **out) {
    *out = NULL; net_why[0] = 0;
    if (net_init()) return NET_ESETUP;
    int c = sceHttpCreateConnectionWithURL(g_tmpl, url, true);
    if (c < 0) { snprintf(net_why, sizeof net_why, "connection %x", c); return NET_ESETUP; }
    int req = sceHttpCreateRequestWithURL(c, 0 /* GET */, url, 0);
    if (req < 0) { snprintf(net_why, sizeof net_why, "request %x", req); sceHttpDeleteConnection(c); return NET_ESETUP; }
    if (add_headers(req, headers)) {
        snprintf(net_why, sizeof net_why, "request headers could not be set");
        sceHttpDeleteRequest(req); sceHttpDeleteConnection(c);
        return NET_ESETUP;
    }
    sceHttpSetConnectTimeOut(req, 10 * 1000000);
    sceHttpSetRecvTimeOut(req, 30 * 1000000);
    int status = 0, r = NET_ECONNECT, e = sceHttpSendRequest(req, NULL, 0);
    if (e) { int en = 0; uint32_t det = 0; sceHttpsGetSslError(req, &en, &det); if (!net_why[0]) snprintf(net_why, sizeof net_why, "send %x (ssl %x %x)", e, en, det); }
    else if ((e = sceHttpGetStatusCode(req, &status))) snprintf(net_why, sizeof net_why, "status %x", e);
    else if (status != 200) r = status;
    else {
        net_stream *s = malloc(sizeof *s);
        if (s) {
            int res = 0; uint64_t len = 0;
            s->conn = c; s->req = req;
            s->len = sceHttpGetResponseContentLength(req, &res, &len) == 0 && res == 0 ? (long long)len : -1;
            *out = s; return 0;
        }
        r = NET_ESETUP;
    }
    sceHttpDeleteRequest(req); sceHttpDeleteConnection(c);
    return r;
}
long net_read(net_stream *s, void *buf, size_t n) {
    int k = sceHttpReadData(s->req, buf, n);
    if (k < 0) snprintf(net_why, sizeof net_why, "read %x", k);
    return k;
}
long long net_length(net_stream *s) { return s->len; }
void net_close(net_stream *s) {
    if (!s) return;
    sceHttpDeleteRequest(s->req); sceHttpDeleteConnection(s->conn);
    free(s);
}

int net_get(const char *url, const char *headers, uint8_t **out, size_t *n, size_t max, volatile uint32_t *got) {
    *out = NULL; *n = 0;
    net_stream *s;
    int r = net_open(url, headers, &s);
    if (r) return r;
    size_t cap = 64 * 1024, len = 0; uint8_t *b = malloc(cap + 1); r = b ? 0 : NET_ETOOBIG;
    for (long k; !r && (k = net_read(s, b + len, cap - len)) != 0; ) {
        if (k < 0) { r = NET_ECONNECT; break; }
        len += (size_t)k; if (got) *got = (uint32_t)len;
        if (len == cap) {
            if (cap >= max) { r = NET_ETOOBIG; break; }
            cap *= 2; uint8_t *nb = realloc(b, cap + 1); if (!nb) r = NET_ETOOBIG; else b = nb;
        }
    }
    net_close(s);
    if (r) { free(b); return r; }
    b[len] = 0; *out = b; *n = len;
    return 0;
}

// Album-art fetching and BC7 encoding. No game-memory or Plex configuration access.
// Encoder/resizer from hadobedo's GPL FruityFish cover.c, copyright (C) 2026 hadobedo.
// GPL-3.0-or-later (see LICENSE).
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "cover.h"
#include "../net/net.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_MAX_DIMENSIONS 2048
#include "../third_party/stb_image.h"

#define N 256
#define MAX_IMAGE (4u * 1024u * 1024u)
#define JOB_SECONDS 10.0
struct job {
    uint64_t seq;
    char primary[COVER_URL_CAP], fallback[COVER_URL_CAP], headers[COVER_HEADERS_CAP];
};
static pthread_mutex_t g_mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_cv = PTHREAD_COND_INITIALIZER;
static pthread_t g_th;
static int g_running, g_stopping, g_quit, g_pending, g_result;
static uint64_t g_seq;
static struct job g_job;
static uint8_t g_image[COVER_IMAGE_BYTES];

static double now_s(void) {
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + t.tv_nsec / 1e9;
}
static int current(uint64_t seq) {
    pthread_mutex_lock(&g_mx);
    int ok = g_running && !g_quit && seq == g_seq;
    pthread_mutex_unlock(&g_mx);
    return ok;
}
static int in_budget(uint64_t seq, double end) { return current(seq) && now_s() < end; }

// ---- BC7 mode 6 (one subset, RGBA 7+7 bit endpoints with a p-bit each, 4-bit indices) ----
static const int W4[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };

static void put(uint8_t *o, int *bit, uint32_t v, int n) {
    for (int i = 0; i < n; i++, (*bit)++) if ((v >> i) & 1) o[*bit >> 3] |= (uint8_t)(1 << (*bit & 7));
}
// endpoint v[4] (0..255) -> 7-bit c[4] + p, chosen for the smallest error; e = the decoded endpoint
static void quant(const float v[4], int c[4], int *p, int e[4]) {
    int best = 1 << 30;
    for (int pp = 0; pp < 2; pp++) {
        int cc[4], ee[4], err = 0;
        for (int k = 0; k < 4; k++) {
            int q = (int)((v[k] - pp) / 2.0f + 0.5f);
            if (q < 0) q = 0; if (q > 127) q = 127;
            cc[k] = q; ee[k] = (q << 1) | pp;
            int d = ee[k] - (int)(v[k] + 0.5f); err += d * d;
        }
        if (err < best) { best = err; *p = pp; memcpy(c, cc, sizeof cc); memcpy(e, ee, sizeof ee); }
    }
}
static void bc7_block(const uint8_t px[16][4], uint8_t out[16]) {
    float mean[4] = {0}, cov[4][4] = {{0}};
    for (int i = 0; i < 16; i++) for (int k = 0; k < 4; k++) mean[k] += px[i][k] / 16.0f;
    for (int i = 0; i < 16; i++) for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++)
        cov[a][b] += (px[i][a] - mean[a]) * (px[i][b] - mean[b]);
    float ax[4] = { 1, 1, 1, 0.25f };                       // principal axis by power iteration
    for (int it = 0; it < 8; it++) {
        float nx[4] = {0}, m = 0;
        for (int a = 0; a < 4; a++) for (int b = 0; b < 4; b++) nx[a] += cov[a][b] * ax[b];
        for (int a = 0; a < 4; a++) if (nx[a] * nx[a] > m) m = nx[a] * nx[a];
        if (m < 1e-6f) break;
        float s = 1.0f / __builtin_sqrtf(m);
        for (int a = 0; a < 4; a++) ax[a] = nx[a] * s;
    }
    float tmin = 1e9f, tmax = -1e9f, l2 = 0;
    for (int a = 0; a < 4; a++) l2 += ax[a] * ax[a];
    for (int i = 0; i < 16; i++) {
        float t = 0;
        for (int a = 0; a < 4; a++) t += (px[i][a] - mean[a]) * ax[a];
        t /= l2 > 1e-6f ? l2 : 1;
        if (t < tmin) tmin = t; if (t > tmax) tmax = t;
    }
    if (l2 <= 1e-6f) tmin = tmax = 0;
    float v0[4], v1[4];
    for (int a = 0; a < 4; a++) {
        v0[a] = mean[a] + tmin * ax[a]; v1[a] = mean[a] + tmax * ax[a];
        if (v0[a] < 0) v0[a] = 0; if (v0[a] > 255) v0[a] = 255;
        if (v1[a] < 0) v1[a] = 0; if (v1[a] > 255) v1[a] = 255;
    }
    int c0[4], c1[4], p0, p1, e0[4], e1[4];
    quant(v0, c0, &p0, e0); quant(v1, c1, &p1, e1);
    int pal[16][4], idx[16];
    for (int j = 0; j < 16; j++) for (int a = 0; a < 4; a++) pal[j][a] = ((64 - W4[j]) * e0[a] + W4[j] * e1[a] + 32) >> 6;
    for (int i = 0; i < 16; i++) {
        int best = 1 << 30, bj = 0;
        for (int j = 0; j < 16; j++) {
            int d = 0;
            for (int a = 0; a < 4; a++) { int x = pal[j][a] - px[i][a]; d += x * x; }
            if (d < best) { best = d; bj = j; }
        }
        idx[i] = bj;
    }
    if (idx[0] & 8) {                                       // anchor index has 3 bits: its top bit must be 0
        int t[4]; memcpy(t, c0, sizeof t); memcpy(c0, c1, sizeof t); memcpy(c1, t, sizeof t);
        int tp = p0; p0 = p1; p1 = tp;
        for (int i = 0; i < 16; i++) idx[i] = 15 - idx[i];
    }
    memset(out, 0, 16);
    int bit = 0;
    put(out, &bit, 1u << 6, 7);
    for (int a = 0; a < 4; a++) { put(out, &bit, (uint32_t)c0[a], 7); put(out, &bit, (uint32_t)c1[a], 7); }
    put(out, &bit, (uint32_t)p0, 1); put(out, &bit, (uint32_t)p1, 1);
    put(out, &bit, (uint32_t)idx[0], 3);
    for (int i = 1; i < 16; i++) put(out, &bit, (uint32_t)idx[i], 4);
}
// The Vault's icon texture is GPU-swizzled: block (x, y) of the 64x64 blocks sits at block address bits
// y0 y1 x0 x1 y2 x2 y3 x3 x4 x5 y4 y5 (bit 0 first). Found from the game's own icon (decodes cleanly only this way).
static uint32_t swz(uint32_t x, uint32_t y) {
    return ((y & 1) << 0) | ((y >> 1 & 1) << 1) | ((x & 1) << 2) | ((x >> 1 & 1) << 3) | ((y >> 2 & 1) << 4) |
           ((x >> 2 & 1) << 5) | ((y >> 3 & 1) << 6) | ((x >> 3 & 1) << 7) | ((x >> 4 & 1) << 8) | ((x >> 5 & 1) << 9) |
           ((y >> 4 & 1) << 10) | ((y >> 5 & 1) << 11);
}
static int bc7_encode(const uint8_t *rgba, uint8_t *out, uint64_t seq) {   // N x N RGBA -> (N/4)^2 blocks in the texture's order
    uint8_t px[16][4];
    for (int by = 0; by < N / 4; by++) {
        if (!current(seq)) return -1;
        for (int bx = 0; bx < N / 4; bx++) {
            for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++)
                memcpy(px[y * 4 + x], rgba + ((by * 4 + y) * N + bx * 4 + x) * 4, 4);
            bc7_block(px, out + swz((uint32_t)bx, (uint32_t)by) * 16);
        }
    }
    return 0;
}

// Bounded body and total budget, with cancellation between transport reads.
// The transport itself applies its connect/receive timeouts to an in-flight call.
static uint8_t *get_image(const char *url, const struct job *j, double end, size_t *len) {
    *len = 0;
    if (!url[0] || !in_budget(j->seq, end)) return NULL;
    net_stream *s = NULL;
    if (net_open(url, j->headers, &s)) return NULL;
    long long advertised = net_length(s);
    if (advertised > MAX_IMAGE || !in_budget(j->seq, end)) { net_close(s); return NULL; }
    size_t cap = 65536, used = 0;
    uint8_t *data = malloc(cap), *result = NULL;
    if (!data) { net_close(s); return NULL; }
    while (in_budget(j->seq, end)) {
        if (used == cap && cap < MAX_IMAGE) {
            size_t next = cap * 2; if (next > MAX_IMAGE) next = MAX_IMAGE;
            uint8_t *p = realloc(data, next);
            if (!p) break;
            data = p; cap = next;
        }
        uint8_t extra;
        size_t room = cap - used, amount = room > 16384 ? 16384 : room;
        // At the cap, one extra byte distinguishes exact-size EOF from overflow.
        long n = net_read(s, amount ? data + used : &extra, amount ? amount : 1);
        if (n < 0 || !in_budget(j->seq, end)) break;
        if (!n) { if (used) { result = data; *len = used; } break; }
        if (!amount || (size_t)n > amount) break;
        used += (size_t)n;
    }
    net_close(s);
    if (!result) free(data);
    return result;
}

static int fetch_one(const char *url, const struct job *j, double end, uint8_t *rgba) {
    size_t len = 0;
    uint8_t *image = get_image(url, j, end, &len);
    if (!image) return -1;
    int w = 0, h = 0, channels = 0;
    uint8_t *px = stbi_load_from_memory(image, (int)len, &w, &h, &channels, 4);
    free(image);
    if (!px || w < 1 || h < 1 || w > 2048 || h > 2048 || !in_budget(j->seq, end)) {
        stbi_image_free(px); return -1;
    }
    int side = w < h ? w : h, ox = (w - side) / 2, oy = (h - side) / 2;
    for (int y = 0; y < N; y++) {
        if (!in_budget(j->seq, end)) { stbi_image_free(px); return -1; }
        for (int x = 0; x < N; x++) {
            float fx = (x + 0.5f) * side / N - 0.5f + ox, fy = (y + 0.5f) * side / N - 0.5f + oy;
            if (fx < 0) fx = 0;
            if (fy < 0) fy = 0;
            int x0 = (int)fx, y0 = (int)fy;
            int x1 = x0 + 1 < w ? x0 + 1 : x0, y1 = y0 + 1 < h ? y0 + 1 : y0;
            float ax = fx - x0, ay = fy - y0;
            for (int c = 0; c < 3; c++) {
                float v = (1 - ay) * ((1 - ax) * px[(y0 * w + x0) * 4 + c] + ax * px[(y0 * w + x1) * 4 + c]) +
                          ay * ((1 - ax) * px[(y1 * w + x0) * 4 + c] + ax * px[(y1 * w + x1) * 4 + c]);
                rgba[(y * N + x) * 4 + c] = (uint8_t)(v + 0.5f);
            }
            rgba[(y * N + x) * 4 + 3] = 255;
        }
    }
    stbi_image_free(px);
    return 0;
}

static void *worker(void *unused) {
    (void)unused;
    static uint8_t rgba[N * N * 4], bc7[COVER_IMAGE_BYTES];
    for (;;) {
        struct job j;
        pthread_mutex_lock(&g_mx);
        while (!g_quit && !g_pending) pthread_cond_wait(&g_cv, &g_mx);
        if (g_quit) { pthread_mutex_unlock(&g_mx); break; }
        j = g_job; g_pending = 0;
        pthread_mutex_unlock(&g_mx);
        double end = now_s() + JOB_SECONDS;
        int found = !fetch_one(j.primary, &j, end, rgba);
        if (!found && j.fallback[0] && strcmp(j.primary, j.fallback) && in_budget(j.seq, end))
            found = !fetch_one(j.fallback, &j, end, rgba);
        if (found && bc7_encode(rgba, bc7, j.seq)) found = 0;
        pthread_mutex_lock(&g_mx);
        if (!g_quit && j.seq == g_seq) {
            if (found) memcpy(g_image, bc7, sizeof g_image);
            g_result = found ? 1 : -1;
        }
        pthread_mutex_unlock(&g_mx);
        memset(&j, 0, sizeof j);
    }
    return NULL;
}

int cover_start(void) {
    pthread_mutex_lock(&g_mx);
    if (g_stopping) { pthread_mutex_unlock(&g_mx); return -1; }
    if (g_running) { pthread_mutex_unlock(&g_mx); return 0; }
    g_quit = g_pending = g_result = 0;
    memset(&g_job, 0, sizeof g_job);
    ++g_seq;
    int r = pthread_create(&g_th, NULL, worker, NULL);
    if (!r) g_running = 1;
    pthread_mutex_unlock(&g_mx);
    return r ? -1 : 0;
}

static size_t bounded_len(const char *s, size_t cap) {
    size_t n = 0;
    while (n < cap && s[n]) n++;
    return n;
}

int cover_request(const char *primary_url, const char *fallback_url, const char *headers) {
    if (!primary_url) primary_url = "";
    if (!fallback_url) fallback_url = "";
    if (!headers) headers = "";
    size_t a = bounded_len(primary_url, COVER_URL_CAP), b = bounded_len(fallback_url, COVER_URL_CAP);
    size_t h = bounded_len(headers, COVER_HEADERS_CAP);
    pthread_mutex_lock(&g_mx);
    if (!g_running || g_stopping) { pthread_mutex_unlock(&g_mx); return -1; }
    ++g_seq; g_pending = g_result = 0;
    memset(&g_job, 0, sizeof g_job); // also invalidate an older track after a rejected new job
    if ((!a && !b) || a == COVER_URL_CAP || b == COVER_URL_CAP || h == COVER_HEADERS_CAP) {
        g_result = -1; pthread_mutex_unlock(&g_mx); return -1;
    }
    g_job.seq = g_seq;
    memcpy(g_job.primary, primary_url, a + 1); memcpy(g_job.fallback, fallback_url, b + 1);
    memcpy(g_job.headers, headers, h + 1);
    g_pending = 1;
    pthread_cond_signal(&g_cv);
    pthread_mutex_unlock(&g_mx);
    return 0;
}

int cover_take(uint8_t out[COVER_IMAGE_BYTES]) {
    if (!out) return 0;
    pthread_mutex_lock(&g_mx);
    int result = g_running && !g_stopping ? g_result : 0;
    if (result > 0) memcpy(out, g_image, sizeof g_image);
    g_result = 0;
    pthread_mutex_unlock(&g_mx);
    return result;
}

void cover_stop(void) {
    pthread_mutex_lock(&g_mx);
    if (g_stopping) {
        while (g_stopping) pthread_cond_wait(&g_cv, &g_mx);
        pthread_mutex_unlock(&g_mx);
        return; // this call joined the stop already in progress, never a later restart
    }
    if (!g_running) { pthread_mutex_unlock(&g_mx); return; }
    g_stopping = g_quit = 1; g_pending = g_result = 0; ++g_seq;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mx);
    pthread_join(g_th, NULL);
    pthread_mutex_lock(&g_mx);
    g_running = g_stopping = 0;
    memset(&g_job, 0, sizeof g_job); memset(g_image, 0, sizeof g_image);
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mx);
}

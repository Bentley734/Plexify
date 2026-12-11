// Exercise production artwork jobs with mock HTTP.
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../src/radio/cover.h"
#include "../src/net/net.h"

// A one-pixel opaque RGB(32,128,192) PNG, enlarged by the production resizer.
static const uint8_t png[] = {
    0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0,0,0,0x0d,0x49,0x48,0x44,0x52,
    0,0,0,1,0,0,0,1,8,6,0,0,0,0x1f,0x15,0xc4,0x89,0,0,0,0x0d,0x49,0x44,0x41,0x54,
    0x78,0x9c,0x63,0x50,0x68,0x38,0xf0,0x1f,0,4,0x84,2,0x60,0x8a,0x40,0x9e,0xcd,
    0,0,0,0,0x49,0x45,0x4e,0x44,0xae,0x42,0x60,0x82
};
struct net_stream { size_t pos; int bad, huge; };
static pthread_mutex_t mx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;
static int blocked, release_io, live_streams, opened;
static char last_url[128], last_header[128];

int net_open(const char *url, const char *headers, net_stream **out) {
    *out = NULL;
    pthread_mutex_lock(&mx);
    ++opened;
    snprintf(last_url, sizeof last_url, "%s", url);
    snprintf(last_header, sizeof last_header, "%s", headers);
    if (!strcmp(url, "slow")) {
        blocked = 1; pthread_cond_broadcast(&cv);
        while (!release_io) pthread_cond_wait(&cv, &mx);
    }
    pthread_mutex_unlock(&mx);
    if (!strcmp(url, "missing")) return 404;
    net_stream *s = calloc(1, sizeof *s); assert(s);
    s->bad = !strcmp(url, "bad"); s->huge = !strcmp(url, "huge");
    pthread_mutex_lock(&mx); ++live_streams; pthread_mutex_unlock(&mx);
    *out = s;
    return 0;
}
long long net_length(net_stream *s) { return s->huge ? 4 * 1024 * 1024 + 1 : (long long)sizeof png; }
long net_read(net_stream *s, void *out, size_t n) {
    if (s->pos == sizeof png) return 0;
    size_t k = sizeof png - s->pos;
    if (k > n) k = n;
    if (k > 3) k = 3;
    if (s->bad) memset(out, 0, k); else memcpy(out, png + s->pos, k);
    s->pos += k;
    return (long)k;
}
void net_close(net_stream *s) {
    free(s);
    pthread_mutex_lock(&mx); --live_streams; pthread_mutex_unlock(&mx);
}

static unsigned bits(const uint8_t *block, unsigned start, unsigned count) {
    unsigned result = 0;
    for (unsigned i = 0; i < count; ++i)
        result |= ((block[(start + i) / 8] >> ((start + i) % 8)) & 1u) << i;
    return result;
}

static void assert_full_cover(const uint8_t *out) {
    const int expected[] = {32, 128, 192, 255};
    // Every block should retain both endpoints of the flat-color fixture,
    // including the lower rows that used to receive a background and text.
    for (int offset = 0; offset < COVER_IMAGE_BYTES; offset += 16) {
        const uint8_t *block = out + offset;
        assert(bits(block, 0, 7) == 0x40);
        for (unsigned channel = 0; channel < 4; ++channel)
            for (unsigned endpoint = 0; endpoint < 2; ++endpoint) {
                unsigned base = bits(block, 7 + 14 * channel + 7 * endpoint, 7);
                int decoded = (int)(base * 2 + bits(block, 63 + endpoint, 1));
                assert(abs(decoded - expected[channel]) <= 1);
            }
    }
}

static int result(uint8_t *out) {
    for (int k = 0; k < 400; ++k) { int r = cover_take(out); if (r) return r; usleep(5000); }
    assert(!"worker result timeout"); return 0;
}
static void await_flag(int *flag) {
    pthread_mutex_lock(&mx);
    while (!*flag) pthread_cond_wait(&cv, &mx);
    pthread_mutex_unlock(&mx);
}
static void unblock(int *flag) {
    pthread_mutex_lock(&mx); *flag = 1; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&mx);
}
static void *stopper(void *arg) { (void)arg; cover_stop(); return NULL; }

int main(void) {
    uint8_t out[COVER_IMAGE_BYTES], plain[COVER_IMAGE_BYTES];
    assert(cover_request("valid", NULL, NULL) == -1);
    assert(!cover_start() && !cover_start());
    assert(!cover_request("valid", NULL, NULL) && result(plain) == 1);
    assert_full_cover(plain);
    assert(!cover_request("slow", NULL, "X: old\r\n"));
    await_flag(&blocked);
    char url[32] = "fresh", header[32] = "X: copied\r\n";
    assert(!cover_request(url, NULL, header));
    strcpy(url, "mutated"); strcpy(header, "changed");
    unblock(&release_io);
    assert(result(out) == 1);
    assert(!strcmp(last_url, "fresh") && !strcmp(last_header, "X: copied\r\n"));
    assert(!memcmp(out, plain, sizeof out));
    assert(!cover_take(out));
    assert(!cover_request("missing", "valid", NULL) && result(out) == 1);
    assert(!strcmp(last_url, "valid") && !memcmp(out, plain, sizeof out));
    assert(!cover_request("bad", "valid", NULL) && result(out) == 1);
    assert(!cover_request(NULL, "valid", NULL) && result(out) == 1);
    int before = opened;
    assert(!cover_request("missing", "missing", NULL) && result(out) == -1 && opened == before + 1);
    assert(!cover_request("huge", NULL, NULL) && result(out) == -1);
    char oversized[COVER_HEADERS_CAP + 1]; memset(oversized, 'x', sizeof oversized); oversized[COVER_HEADERS_CAP] = 0;
    assert(cover_request("valid", NULL, oversized) == -1 && result(out) == -1);
    char too_long[COVER_URL_CAP + 1]; memset(too_long, 'x', sizeof too_long); too_long[COVER_URL_CAP] = 0;
    assert(cover_request("valid", too_long, NULL) == -1 && result(out) == -1);
    assert(cover_request(NULL, NULL, NULL) == -1 && result(out) == -1);
    // A track without artwork invalidates a previous in-flight request.
    pthread_mutex_lock(&mx); blocked = release_io = 0; pthread_mutex_unlock(&mx);
    assert(!cover_request("slow", NULL, NULL)); await_flag(&blocked);
    assert(cover_request(NULL, NULL, NULL) == -1 && result(out) == -1);
    unblock(&release_io);
    assert(!cover_request("valid", NULL, NULL) && result(out) == 1);
    pthread_mutex_lock(&mx); blocked = release_io = 0; pthread_mutex_unlock(&mx);
    assert(!cover_request("slow", NULL, NULL)); await_flag(&blocked);
    pthread_t th; assert(!pthread_create(&th, NULL, stopper, NULL)); usleep(20000); unblock(&release_io);
    assert(!pthread_join(th, NULL) && !cover_take(out) && !live_streams);
    cover_stop(); assert(!cover_start());
    assert(!cover_request("valid", NULL, NULL) && result(out) == 1 && !memcmp(out, plain, sizeof out));
    cover_stop(); assert(!live_streams);
    puts("Cover worker tests passed for full artwork, fallback, bounds, cancellation, and restart.");
    return 0;
}

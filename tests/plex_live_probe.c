// Optional host diagnostic: production request builder and MP3 decoder.
// request mode emits private headers: capture them internally, never log stdout.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif
#include "../src/plex/plex.h"
#include "../src/plex/plex_pcm.h"
#include "../src/net/net.h"

struct net_stream { int unused; };
_Thread_local char net_why[96];
static struct net_stream input;
int net_get(const char *u, const char *h, uint8_t **b, size_t *n, size_t max, volatile uint32_t *got) {
    (void)u; (void)h; (void)b; (void)n; (void)max; (void)got; return -1;
}
int net_open(const char *u, const char *h, net_stream **out) {
    (void)u; (void)h; *out = &input; return 0;
}
long net_read(net_stream *s, void *buf, size_t n) {
    (void)s;
    size_t k = fread(buf, 1, n, stdin);
    return k ? (long)k : ferror(stdin) ? -1 : 0;
}
long long net_length(net_stream *s) { (void)s; return -1; }
void net_close(net_stream *s) { (void)s; }
static void quiet(const char *fmt, ...) { (void)fmt; }
int main(int argc, char **argv) {
    if (argc != 4 || plex_config_load(argv[2], quiet) != 1) return 2;
    if (!strcmp(argv[1], "request")) {
        char url[2048]; plex_audio_url(argv[3], 48000, url, sizeof url);
        if (!url[0]) return 3;
        printf("%s\n%s", url, plex_headers());
        return 0;
    }
    int all = !strcmp(argv[1], "decodeall");
    if (!all && strcmp(argv[1], "decode")) return 4;
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    char why[160];
    plex_pcm *p = plex_pcm_open(argv[3], 48000, why, sizeof why);
    if (!p) { fprintf(stderr, "%s\n", why); return 5; }
    int rate, channels, peak = 0; long long frames = 0;
    plex_pcm_format(p, &rate, &channels);
    int16_t pcm[2048 * 2];
    while (all || frames < 48000) {
        long n = plex_pcm_read(p, pcm, 2048);
        if (n < 0) { plex_pcm_close(p); return 6; }
        if (!n) break;
        frames += n;
        for (long i = 0; i < n * 2; ++i) {
            int v = pcm[i] < 0 ? -(int)pcm[i] : (int)pcm[i];
            if (v > peak) peak = v;
        }
    }
    plex_pcm_close(p);
    printf("{\"source_rate\":%d,\"source_channels\":%d,\"decoded_frames\":%lld,\"peak\":%d}\n",
           rate, channels, frames, peak);
    return frames && peak ? 0 : 7;
}

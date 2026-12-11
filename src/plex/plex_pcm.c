// Plex supplies MP3 over HTTP; decode on PS5 and resample into the existing
// signed 16-bit, stereo radio path. No companion server or whole-file download.
// GPL-3.0-or-later; dr_mp3 is MIT/public domain (see its header).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plex_pcm.h"
#include "plex.h"
#include "../net/net.h"

#define DR_MP3_NO_STDIO
#define DR_MP3_IMPLEMENTATION
#include "../third_party/dr_mp3.h"

#define SRC_FRAMES 2048

struct plex_pcm {
    net_stream *stream;
    drmp3 decoder;
    int initialized;
    int net_error;
    int eof;
    int rate, channels;
    int16_t decoded[SRC_FRAMES * 2];
    int16_t src[(SRC_FRAMES + 1) * 2];
    int ns;
    double pos, step;
};

// dr_mp3's metadata header reads require a full read unless the stream ended.
// libSceHttp may return arbitrarily short reads; accumulate them here.
static size_t stream_read(void *opaque, void *out, size_t requested) {
    plex_pcm *p = opaque;
    size_t n = 0;
    while (n < requested && !p->net_error) {
        long got = net_read(p->stream, (uint8_t *)out + n, requested - n);
        if (got < 0) { p->net_error = 1; break; }
        if (!got) break;
        n += (size_t)got;
    }
    return n;
}

plex_pcm *plex_pcm_open(const char *id, int rate, char *why, int wn) {
    if (rate < 8000 || rate > 192000) {
        if (why && wn > 0) snprintf(why, (size_t)wn, "invalid output sample rate");
        return NULL;
    }
    plex_pcm *p = calloc(1, sizeof *p);
    if (!p) {
        if (why && wn > 0) snprintf(why, (size_t)wn, "out of memory");
        return NULL;
    }
    char url[2048];
    plex_audio_url(id, rate, url, sizeof url);
    int rc = net_open(url, plex_headers(), &p->stream);
    if (rc) {
        if (why && wn > 0) snprintf(why, (size_t)wn, "Plex HTTP %d %s", rc, net_why);
        free(p);
        return NULL;
    }
    // NULL seek/tell prevents end-of-file probes, seeking and complete scans.
    // dr_mp3 reads only enough compressed data to initialize the first frame.
    if (!drmp3_init(&p->decoder, stream_read, NULL, NULL, NULL, p, NULL)) {
        if (why && wn > 0) snprintf(why, (size_t)wn, "%s", p->net_error ?
            "Plex stream failed while reading MP3 header" : "Plex did not return a valid MP3 stream");
        net_close(p->stream);
        free(p);
        return NULL;
    }
    p->initialized = 1;
    p->rate = (int)p->decoder.sampleRate;
    p->channels = (int)p->decoder.channels;
    if (p->rate < 8000 || p->rate > 192000 || (p->channels != 1 && p->channels != 2)) {
        if (why && wn > 0) snprintf(why, (size_t)wn, "unsupported Plex MP3 (%d Hz, %d ch)", p->rate, p->channels);
        plex_pcm_close(p);
        return NULL;
    }
    p->step = (double)p->rate / rate;
    return p;
}

void plex_pcm_format(plex_pcm *p, int *rate, int *channels) {
    if (rate) *rate = p->rate;
    if (channels) *channels = p->channels;
}

// Keep one source frame so interpolation crosses decoder block boundaries.
static void refill(plex_pcm *p) {
    int keep = p->ns > 0;
    if (keep) {
        p->src[0] = p->src[2 * (p->ns - 1)];
        p->src[1] = p->src[2 * (p->ns - 1) + 1];
        p->pos -= p->ns - 1;
    }
    int n = (int)drmp3_read_pcm_frames_s16(&p->decoder, SRC_FRAMES, p->decoded);
    for (int i = 0; i < n; ++i) {
        int16_t left = p->decoded[i * p->channels];
        p->src[2 * (i + keep)] = left;
        p->src[2 * (i + keep) + 1] = p->channels == 2 ? p->decoded[2 * i + 1] : left;
    }
    p->ns = n + keep;
    if (!n) p->eof = 1;
}

long plex_pcm_read(plex_pcm *p, int16_t *out, long frames) {
    if (!p || !out || frames < 0) return -1;
    long n = 0;
    while (n < frames) {
        int i = (int)p->pos;
        if (i + 1 >= p->ns && !p->eof) {
            refill(p);
            continue;
        }
        if (i >= p->ns) break;
        // At EOF, hold the final sample for its remaining fractional interval.
        // This also emits the final source frame instead of discarding it.
        int j = i + 1 < p->ns ? i + 1 : i;
        double f = p->pos - i;
        out[2 * n] = (int16_t)((1 - f) * p->src[2 * i] + f * p->src[2 * j]);
        out[2 * n + 1] = (int16_t)((1 - f) * p->src[2 * i + 1] + f * p->src[2 * j + 1]);
        p->pos += p->step;
        ++n;
    }
    return n ? n : (p->net_error ? -1 : 0);
}

void plex_pcm_close(plex_pcm *p) {
    if (!p) return;
    if (p->initialized) drmp3_uninit(&p->decoder);
    net_close(p->stream);
    free(p);
}

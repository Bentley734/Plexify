// Exercise actual Plex pagination/cache with a generated large PMS catalog.
#include <assert.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/plex/plex.h"
#include "../src/net/net.h"

#define TRACKS 19137
#define ALBUMS 5003
#define BASE "http://192.168.1.4:32400"
_Thread_local char net_why[96] = "mock";
static const char *config_path = "tests/build/plex-scale-config.txt";
static int seen[ALBUMS], delivered, pages, requests, mode, allow_missing;
static char logs[1024];
#ifdef PLEX_TEST_CACHE_ALLOC
static int fail_growth;
void *plex_test_calloc(size_t n, size_t size) {
    assert(n && (size == sizeof(int) ? n <= 131072 : n <= 256));
    assert(size <= SIZE_MAX / n);
    // Retain the first 4096 cached albums when growing the hash fails.
    if (fail_growth && size == sizeof(int) && n > 8192) return NULL;
    void *p = malloc(n * size); if (p) memset(p, 0, n * size); return p;
}
#endif
static void logger(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); vsnprintf(logs, sizeof logs, fmt, ap); va_end(ap);
    assert(!strstr(logs, "SECRET"));
}
static int configured(const char *options) {
    FILE *f = fopen(config_path, "w"); assert(f);
    fprintf(f, "url=" BASE "\ntoken=SECRET\nsection_id=2\n%s", options); fclose(f);
    return plex_config_load(config_path, logger);
}
static void reset(void) {
    memset(seen, 0, sizeof seen); delivered = pages = requests = mode = allow_missing = 0;
    logs[0] = 0;
#ifdef PLEX_TEST_CACHE_ALLOC
    fail_growth = 0;
#endif
}
int net_get(const char *url, const char *headers, uint8_t **out, size_t *n, size_t max, volatile uint32_t *got) {
    (void)got; ++requests;
    assert(!strstr(url, "SECRET") && strstr(headers, "X-Plex-Token: SECRET\r\n"));
    char body[65536]; size_t used = 0;
    const char *prefix = BASE "/library/metadata/";
    if (!strcmp(url, BASE "/library/sections")) {
        snprintf(body, sizeof body, "{\"MediaContainer\":{\"Directory\":[{\"key\":\"2\",\"type\":\"artist\"}]}}");
    } else if (!strncmp(url, prefix, strlen(prefix))) {
        used = (size_t)snprintf(body, sizeof body, "{\"MediaContainer\":{\"Metadata\":[");
        const char *p = url + strlen(prefix); int count = 0;
        do {
            char *end; long id = strtol(p, &end, 10); assert(end != p && id >= 100000 && id < 100000 + ALBUMS);
            int a = (int)(id - 100000); assert(!seen[a]); seen[a]++;
            used += (size_t)snprintf(body + used, sizeof body - used,
                "%s{\"type\":\"album\",\"ratingKey\":%ld,\"title\":\"Album %d\",\"year\":2001,\"Genre\":[{\"tag\":\"Genre %d\"}]}",
                count ? "," : "", id, a, a);
            ++count; p = end;
            if (*p != ',') break;
            ++p;
        } while (1);
        assert(count <= 24 && !strcmp(p, "?X-Plex-Container-Start=0&X-Plex-Container-Size=24"));
        snprintf(body + used, sizeof body - used, "]}}");
    } else {
        const char *start = strstr(url, "&X-Plex-Container-Start=");
        assert(start && strstr(url, "/library/sections/2/all?type=10&sort=titleSort") && strstr(url, "&X-Plex-Container-Size=128"));
        int offset = atoi(start + strlen("&X-Plex-Container-Start="));
        assert(offset == pages * 128 && offset < TRACKS); ++pages;
        if (mode == 1 && offset) snprintf(body, sizeof body, "{\"MediaContainer\":{\"offset\":0,\"totalSize\":%d,\"Metadata\":[]}}", TRACKS);
        else if (mode == 2) snprintf(body, sizeof body, "{\"MediaContainer\":{\"offset\":0,\"totalSize\":\"bad\",\"Metadata\":[{\"type\":\"track\",\"ratingKey\":1}]}}");
        else if (mode == 3) snprintf(body, sizeof body, "{\"MediaContainer\":{\"offset\":0,\"totalSize\":1,\"Metadata\":{}}}");
        else if (mode == 4) snprintf(body, sizeof body, "{\"MediaContainer\":{\"offset\":0,\"totalSize\":0,\"Metadata\":[{\"type\":\"track\",\"ratingKey\":1}]}}");
        else {
            used = (size_t)snprintf(body, sizeof body, "{\"MediaContainer\":{\"offset\":%d,\"totalSize\":%d,\"Metadata\":[", offset, TRACKS);
            for (int i = offset; i < offset + 128 && i < TRACKS; ++i)
                used += (size_t)snprintf(body + used, sizeof body - used,
                    "%s{\"type\":\"track\",\"ratingKey\":%d,\"parentRatingKey\":%d,\"index\":%d}",
                    i == offset ? "" : ",", i + 1, 100000 + i % ALBUMS, i + 1);
            snprintf(body + used, sizeof body - used, "]}}");
        }
    }
    *n = strlen(body); assert(*n < sizeof body && *n < max);
    *out = malloc(*n + 1); assert(*out); memcpy(*out, body, *n + 1); return 0;
}
static int collect(const plex_item *it, void *ud) {
    (void)ud; int a = delivered % ALBUMS;
    char id[40], label[80]; snprintf(id, sizeof id, "%d", delivered + 1);
    assert(!strcmp(it->id, id) && it->track_number == delivered + 1);
    if (allow_missing && a >= 4096) assert(!it->genre_count && !it->album_name[0] && !it->album_year);
    else {
        snprintf(label, sizeof label, "Genre %d", a);
        assert(it->genre_count == 1 && !strcmp(it->genres[0], label) && it->album_year == 2001);
        snprintf(label, sizeof label, "Album %d", a); assert(!strcmp(it->album_name, label));
    }
    ++delivered; return 0;
}
int main(void) {
    reset(); assert(configured("limit=0\n") == 1 && !plex_connect());
    assert(plex_list_audio(collect, NULL, INT_MAX) == TRACKS && delivered == TRACKS && pages == (TRACKS + 127) / 128);
    for (int i = 0; i < ALBUMS; ++i) assert(seen[i] == 1); // no repeated album reads across pages or growth
    reset(); assert(configured("limit=19001\n") == 1 && !plex_connect());
    assert(plex_list_audio(collect, NULL, INT_MAX) == 19001 && delivered == 19001);
    for (int bad = 1; bad <= 4; ++bad) {
        reset(); assert(configured(bad == 1 ? "" : "limit=1\n") == 1 && !plex_connect()); mode = bad;
        assert(plex_list_audio(collect, NULL, INT_MAX) == -1 && delivered == (bad == 1 ? 128 : 0));
    }
#ifdef PLEX_TEST_CACHE_ALLOC
    reset(); assert(configured("") == 1 && !plex_connect()); fail_growth = allow_missing = 1;
    assert(plex_list_audio(collect, NULL, INT_MAX) == TRACKS && delivered == TRACKS);
    for (int i = 0; i < ALBUMS; ++i) assert(seen[i] == (i < 4096));
#endif
    remove(config_path);
    puts("Plex scale tests passed: 19137 tracks, 5003 cached albums, repeats, explicit limit, malformed pages and graceful cache growth failure.");
    return 0;
}

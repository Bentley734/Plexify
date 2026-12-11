// Host tests of actual Plex client code with deterministic PMS responses (no credentials / server needed).
#include <assert.h>
#include <stdarg.h>
#include <stdint.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/plex/plex.h"
#include "../src/net/net.h"

_Thread_local char net_why[96] = "mock";
static const char *config_path = "tests/build/plex-test-config.txt";
static const char *paths[64], *bodies[64];
static int statuses[64], requests, expected;
static char album_paths[64][1600];
static char logs[8192];
static plex_item items[320];
static int item_count, stop_at;
#ifdef PLEX_TEST_CACHE_ALLOC
static int fail_cache_alloc;
// Compile with -Dcalloc=plex_test_calloc to verify allocation bounds and the
// optional-cache failure path without adding test hooks to production code.
void *plex_test_calloc(size_t n, size_t size) {
    assert(n && (size == sizeof(int) ? n <= 131072 : n <= 256));
    assert(size <= SIZE_MAX / n);
    if (fail_cache_alloc) { --fail_cache_alloc; return NULL; }
    void *p = malloc(n * size); if (p) memset(p, 0, n * size); return p;
}
#endif
static void logger(const char *fmt, ...) {
    size_t at = strlen(logs); va_list ap; va_start(ap, fmt);
    vsnprintf(logs + at, sizeof logs - at, fmt, ap); va_end(ap);
}
int net_get(const char *url, const char *headers, uint8_t **out, size_t *n, size_t max, volatile uint32_t *got) {
    (void)got;
    assert(requests < expected);
    assert(!strstr(url, "SECRET"));
    assert(strstr(headers, "X-Plex-Token: SECRET\r\n"));
    assert(strstr(headers, "Accept: application/json\r\n"));
    assert(!strcmp(url, paths[requests]));
    int i = requests++; *out = NULL; *n = 0;
    if (statuses[i]) return statuses[i];
    assert(bodies[i]); *n = strlen(bodies[i]); assert(*n < max);
    *out = malloc(*n + 1); assert(*out); memcpy(*out, bodies[i], *n + 1); return 0;
}
static void reset(void) { memset(paths, 0, sizeof paths); memset(bodies, 0, sizeof bodies); memset(statuses, 0, sizeof statuses); requests = expected = item_count = stop_at = 0; logs[0] = 0; }
static void expect(const char *path, const char *body, int status) { assert(expected < 64); paths[expected] = path; bodies[expected] = body; statuses[expected++] = status; }
static int configured(const char *options) {
    FILE *f = fopen(config_path, "w"); assert(f);
    fprintf(f, "url=http://192.168.1.4:32400/\ntoken=SECRET\n%s", options); fclose(f);
    return plex_config_load(config_path, logger);
}
static int collect(const plex_item *item, void *ud) { (void)ud; assert(item_count < 320); items[item_count++] = *item; return stop_at && item_count == stop_at; }
static const char *sections = "{\"MediaContainer\":{\"Directory\":[{\"key\":\"1\",\"type\":\"movie\"},{\"key\":\"2\",\"type\":\"artist\"},{\"key\":\"3\",\"type\":\"artist\"}]}}";
static const char *page_a = "{\"MediaContainer\":{\"offset\":0,\"totalSize\":3,\"Metadata\":["
    "{\"type\":\"track\",\"ratingKey\":\"100\",\"parentRatingKey\":\"50\",\"title\":\"A \\uD83C\\uDFB5\",\"originalTitle\":\"Track Artist\",\"grandparentTitle\":\"Album Artist\",\"parentTitle\":\"Album \\u00e9\",\"Genre\":[{\"tag\":\"Rock\"},{\"tag\":\"Electronic\"}],\"duration\":234567,\"Media\":[{\"title\":\"Wrong nested title\"}]},"
    "{\"type\":\"track\",\"ratingKey\":101,\"parentRatingKey\":51,\"title\":\"B\",\"parentTitle\":\"Album B\",\"grandparentTitle\":\"Fallback Artist\",\"Genre\":[{\"tag\":\"Jazz\"}],\"duration\":9000}]}}";
static const char *page_b = "{\"MediaContainer\":{\"offset\":2,\"totalSize\":3,\"Metadata\":[{\"type\":\"track\",\"ratingKey\":\"102\",\"title\":\"C\",\"duration\":1000}]}}";
#define BASE "http://192.168.1.4:32400"
#define SECTIONS BASE "/library/sections"
#define PAGE2 BASE "/library/sections/2/all?type=10&sort=titleSort&X-Plex-Container-Start=0&X-Plex-Container-Size=128"
static void expect_album(const char *ids, const char *body, int status) {
    int i = expected;
    snprintf(album_paths[i], sizeof album_paths[i], BASE "/library/metadata/%s?X-Plex-Container-Start=0&X-Plex-Container-Size=24", ids);
    expect(album_paths[i], body, status);
}
static const char *missing_a = "{\"MediaContainer\":{\"offset\":0,\"totalSize\":3,\"Metadata\":["
    "{\"type\":\"track\",\"ratingKey\":100,\"parentRatingKey\":50,\"title\":\"One\",\"parentTitle\":\"Track album\",\"parentYear\":2021,\"originalTitle\":\"Soloist\",\"grandparentTitle\":\"Various Artists\"},"
    "{\"type\":\"track\",\"ratingKey\":101,\"parentRatingKey\":50,\"title\":\"Two\"}]}}";
static const char *missing_b = "{\"MediaContainer\":{\"offset\":2,\"totalSize\":3,\"Metadata\":["
    "{\"type\":\"track\",\"ratingKey\":102,\"parentRatingKey\":50,\"title\":\"Three\"}]}}";
static const char *album_50 = "{\"MediaContainer\":{\"Metadata\":["
    "{\"type\":\"artist\",\"ratingKey\":50,\"Genre\":[{\"tag\":\"Wrong artist tag\"}]},"
    "{\"type\":\"album\",\"ratingKey\":999,\"Genre\":[{\"tag\":\"Unrequested\"}]},"
    "{\"type\":\"album\",\"ratingKey\":50,\"title\":\"Fallback album\",\"year\":1999,\"Genre\":[{\"tag\":\" Rock \"},{\"tag\":\"Electronic\"},{\"tag\":\"Rock\"},{\"tag\":\"\"}]}"
    "]}}";
static void genre_tests(void) {
    reset(); assert(configured("section_id=2\n") == 1); expect(SECTIONS, sections, 0); assert(!plex_connect());
    expect(PAGE2, missing_a, 0); expect_album("50", album_50, 0);
    expect(BASE "/library/sections/2/all?type=10&sort=titleSort&X-Plex-Container-Start=2&X-Plex-Container-Size=128", missing_b, 0);
    assert(plex_list_audio(collect, NULL, 4096) == 3 && requests == expected);
    for (int i = 0; i < 3; ++i) assert(items[i].genre_count == 2 && !strcmp(items[i].genres[0], "Rock") && !strcmp(items[i].genres[1], "Electronic"));
    assert(!strcmp(items[0].artist, "Soloist") && !strcmp(items[0].album_artist, "Various Artists"));
    assert(!strcmp(items[0].album_name, "Track album") && !strcmp(items[2].album_name, "Fallback album"));
    assert(items[0].album_year == 2021 && items[1].album_year == 1999 && items[2].album_year == 1999);

    // Optional album errors do not lose tracks, and failed albums are not retried on the next page.
    const char *optional_bodies[] = {NULL, "{bad", "{\"MediaContainer\":{\"Metadata\":{}}}",
        "{\"MediaContainer\":{\"Metadata\":[{\"type\":\"artist\",\"ratingKey\":50,\"Genre\":[{\"tag\":\"Not album genres\"}]}]}}"};
    for (int i = 0; i < 4; ++i) {
        reset(); assert(configured("section_id=2\n") == 1); expect(SECTIONS, sections, 0); assert(!plex_connect());
        expect(PAGE2, missing_a, 0); expect_album("50", optional_bodies[i], i ? 0 : 404);
        expect(BASE "/library/sections/2/all?type=10&sort=titleSort&X-Plex-Container-Start=2&X-Plex-Container-Size=128", missing_b, 0);
        assert(plex_list_audio(collect, NULL, 4096) == 3 && requests == expected);
        for (int k = 0; k < 3; ++k) assert(!items[k].genre_count);
        assert(items[0].album_year == 2021 && !items[1].album_year && !items[2].album_year);
        assert(!strstr(logs, "SECRET"));
    }

    const char *scoped = "{\"MediaContainer\":{\"totalSize\":2,\"Metadata\":["
        "{\"type\":\"track\",\"ratingKey\":100,\"parentRatingKey\":50},"
        "{\"type\":\"track\",\"ratingKey\":101,\"parentRatingKey\":51}]}}";
    reset(); assert(configured("section_id=2\nlimit=1\n") == 1); expect(SECTIONS, sections, 0); assert(!plex_connect());
    expect(PAGE2, scoped, 0); expect_album("50", album_50, 0);
    assert(plex_list_audio(collect, NULL, 4096) == 1 && requests == expected); // no album 51 request
    reset(); assert(configured("section_id=2\n") == 1); expect(SECTIONS, sections, 0); assert(!plex_connect());
    expect(PAGE2, scoped, 0);
    expect_album("50,51", "{\"MediaContainer\":{\"Metadata\":["
        "{\"type\":\"album\",\"ratingKey\":51,\"title\":\"Jazz album\",\"Genre\":[{\"tag\":\"Jazz\"}]},"
        "{\"type\":\"album\",\"ratingKey\":50,\"title\":\"Rock album\",\"Genre\":[{\"tag\":\"Rock\"}]}]}}", 0);
    assert(plex_list_audio(collect, NULL, 4096) == 2 && requests == expected);
    assert(!strcmp(items[0].genres[0], "Rock") && !strcmp(items[1].genres[0], "Jazz"));
    assert(!strcmp(items[1].album_name, "Jazz album"));

    // Track tags take precedence and retain a server tag containing a comma as one label.
    const char *direct = "{\"MediaContainer\":{\"totalSize\":2,\"Metadata\":["
        "{\"type\":\"track\",\"ratingKey\":100,\"parentRatingKey\":50,\"Genre\":[{\"tag\":\"Fusion\"},{\"tag\":\"Fusion\"},{\"tag\":\"Rock, Metal\"},{\"tag\":\"\\u00c9lectronique\"},null,{\"tag\":7}]},"
        "{\"type\":\"track\",\"ratingKey\":100,\"parentRatingKey\":50}]}}";
    reset(); assert(configured("playlist_id=20\n") == 1); expect(SECTIONS, sections, 0); assert(!plex_connect());
    expect(BASE "/playlists/20/items?X-Plex-Container-Start=0&X-Plex-Container-Size=128", direct, 0); expect_album("50", album_50, 0);
    assert(plex_list_audio(collect, NULL, 4096) == 2 && requests == expected);
    assert(!strcmp(items[0].id, items[1].id) && items[0].genre_count == 3 && items[1].genre_count == 2);
    assert(!strcmp(items[0].genres[1], "Rock, Metal") && !strcmp(items[0].genres[2], "\xc3\x89lectronique"));
    assert(!strcmp(items[0].album_name, "Fallback album")); // title fallback even with explicit track genres

    // Explicit ID batches avoid a per-track request storm, even for 128 distinct albums.
    static char page[32768], ids[1024]; size_t used = (size_t)snprintf(page, sizeof page, "{\"MediaContainer\":{\"offset\":0,\"totalSize\":128,\"Metadata\":[");
    for (int i = 0; i < 128; ++i) used += (size_t)snprintf(page + used, sizeof page - used,
        "%s{\"type\":\"track\",\"ratingKey\":%d,\"parentRatingKey\":%d}", i ? "," : "", 1000 + i, 2000 + i);
    snprintf(page + used, sizeof page - used, "]}}");
    reset(); assert(configured("section_id=2\n") == 1); expect(SECTIONS, sections, 0); assert(!plex_connect()); expect(PAGE2, page, 0);
    for (int i = 0; i < 128; i += 24) {
        used = 0;
        for (int k = i; k < i + 24 && k < 128; ++k) used += (size_t)snprintf(ids + used, sizeof ids - used, "%s%d", k == i ? "" : ",", 2000 + k);
        expect_album(ids, "{\"MediaContainer\":{\"Metadata\":[]}}", 0);
    }
    assert(plex_list_audio(collect, NULL, 4096) == 128 && requests == expected && requests == 8);
    reset(); assert(configured("section_id=2\n") == 1); expect(SECTIONS, sections, 0); assert(!plex_connect()); expect(PAGE2, page, 0);
    for (int i = 0; i < 48; i += 24) {
        used = 0;
        for (int k = i; k < i + 24; ++k) used += (size_t)snprintf(ids + used, sizeof ids - used, "%s%d", k == i ? "" : ",", 2000 + k);
        expect_album(ids, NULL, 503);
    }
    assert(plex_list_audio(collect, NULL, 4096) == 128 && requests == expected && requests == 4); // failed endpoint stops after two batches

    // Bounded multi-tag output, without conflating long labels with a truncated prefix.
    char long_tag[100]; memset(long_tag, 'x', sizeof long_tag - 1); long_tag[sizeof long_tag - 1] = 0;
    used = (size_t)snprintf(page, sizeof page, "{\"MediaContainer\":{\"totalSize\":1,\"Metadata\":[{\"type\":\"track\",\"ratingKey\":1,\"Genre\":[{\"tag\":\"%s\"}", long_tag);
    for (int i = 0; i < 20; ++i) used += (size_t)snprintf(page + used, sizeof page - used, ",{\"tag\":\"G%d\"}", i);
    snprintf(page + used, sizeof page - used, "]}]}}");
    reset(); assert(configured("section_id=2\n") == 1); expect(SECTIONS, sections, 0); assert(!plex_connect()); expect(PAGE2, page, 0);
    assert(plex_list_audio(collect, NULL, 4096) == 1 && items[0].genre_count == PLEX_MAX_GENRES && requests == expected);
    assert(!strcmp(items[0].genres[0], "G0") && !strcmp(items[0].genres[15], "G15"));

    // A callback can stop before a later invalid track, just as before metadata enrichment.
    reset(); assert(configured("section_id=2\n") == 1); expect(SECTIONS, sections, 0); assert(!plex_connect());
    expect(PAGE2, "{\"MediaContainer\":{\"Metadata\":[{\"type\":\"track\",\"ratingKey\":1},{\"type\":\"track\",\"ratingKey\":\"bad\"}]}}", 0);
    stop_at = 1; assert(plex_list_audio(collect, NULL, 4096) == 1 && requests == expected);
#ifdef PLEX_TEST_CACHE_ALLOC
    reset(); assert(configured("section_id=2\n") == 1); expect(SECTIONS, sections, 0); assert(!plex_connect());
    expect(PAGE2, missing_a, 0);
    expect(BASE "/library/sections/2/all?type=10&sort=titleSort&X-Plex-Container-Start=2&X-Plex-Container-Size=128", missing_b, 0);
    fail_cache_alloc = 1;
    assert(plex_list_audio(collect, NULL, 4096) == 3 && requests == expected);
    assert(!items[0].genre_count && !strstr(logs, "SECRET"));
    reset(); assert(configured("section_id=2\n") == 1); expect(SECTIONS, sections, 0); assert(!plex_connect());
    expect(PAGE2, "{\"MediaContainer\":{\"totalSize\":1,\"Metadata\":[{\"type\":\"track\",\"ratingKey\":1}]}}", 0);
    assert(plex_list_audio(collect, NULL, INT_MAX) == 1 && requests == expected); // caller cannot grow cache without bound
#endif
}

static void order_tests(void) {
    const char *fields[] = {
        "\"index\":7,\"parentIndex\":2,\"parentYear\":2024,",
        "",
        "\"index\":2147483648,\"parentIndex\":9223372036854775807,\"parentYear\":10000,",
        "\"index\":-1,\"parentIndex\":1.5,\"parentYear\":\"2020\",",
        "\"index\":9223372036854775808,\"parentIndex\":true,\"parentYear\":9999,",
        "\"index\":0,\"parentIndex\":0,\"parentYear\":0,"
    };
    char page[4096]; size_t used = (size_t)snprintf(page, sizeof page, "{\"MediaContainer\":{\"totalSize\":6,\"Metadata\":[");
    for (int i = 0; i < 6; ++i) used += (size_t)snprintf(page + used, sizeof page - used,
        "%s{%s\"type\":\"track\",\"ratingKey\":%d,\"parentRatingKey\":50,\"parentTitle\":\"Album\",\"Genre\":[{\"tag\":\"Rock\"}]}",
        i ? "," : "", fields[i], 100 + i);
    assert(used < sizeof page); snprintf(page + used, sizeof page - used, "]}}");
    reset(); assert(configured("section_id=2\n") == 1); expect(SECTIONS, sections, 0); assert(!plex_connect());
    expect(PAGE2, page, 0);
    // A missing year alone must never add an optional album lookup.
    assert(plex_list_audio(collect, NULL, 4096) == 6 && requests == expected);
    assert(items[0].track_number == 7 && items[0].disc_number == 2 && items[0].album_year == 2024);
    assert(items[2].track_number == INT_MAX && items[2].disc_number == INT_MAX && !items[2].album_year);
    assert(!items[4].track_number && !items[4].disc_number && items[4].album_year == 9999);
    for (int i = 1; i < 6; ++i) if (i != 2 && i != 4)
        assert(!items[i].track_number && !items[i].disc_number && !items[i].album_year);
}

int main(void) {
    reset(); assert(configured("section_id=2\n") == 1);
    expect(SECTIONS, sections, 0); assert(plex_connect() == 0);
    expect(PAGE2, page_a, 0);
    expect(BASE "/library/sections/2/all?type=10&sort=titleSort&X-Plex-Container-Start=2&X-Plex-Container-Size=128", page_b, 0);
    assert(plex_list_audio(collect, NULL, 4096) == 3); assert(item_count == 3); assert(requests == expected);
    assert(!strcmp(items[0].id, "100") && !strcmp(items[0].album_id, "50"));
    assert(!strcmp(items[0].name, "A \xf0\x9f\x8e\xb5"));
    assert(!strcmp(items[0].artist, "Track Artist") && items[0].secs == 234);
    assert(!strcmp(items[0].album_name, "Album \xc3\xa9") && !strcmp(items[0].album_artist, "Album Artist"));
    assert(items[0].genre_count == 2 && !strcmp(items[0].genres[0], "Rock"));
    assert(!strcmp(items[1].artist, "Fallback Artist") && items[1].secs == 9);
    assert(!items[2].album_id[0] && !items[2].artist[0]);
    plex_config_accept();
    char url[1536]; plex_audio_url("100", 48000, url, sizeof url);
    assert(strstr(url, "/music/:/transcode/universal/start.mp3?path=%2Flibrary%2Fmetadata%2F100"));
    assert(strstr(url, "musicBitrate=320") && !strstr(url, "SECRET"));
    assert(strstr(plex_headers(), "X-Plex-Client-Profile-Extra: add-transcode-target(type=musicProfile&context=streaming&protocol=http&container=mp3&audioCodec=mp3&replace=true)\r\n"));
    assert(!strstr(plex_headers(), "add-transcode-target%28"));
    plex_image_url("50", 256, url, sizeof url); assert(strstr(url, "format=jpg")); assert(!strstr(url, "SECRET"));
    plex_audio_url("../100", 48000, url, sizeof url); assert(!url[0]);
    plex_audio_url("100", 48000, url, 10); assert(!url[0]);
    assert(!strstr(logs, "SECRET"));

    reset(); assert(configured("playlist=Road Music\n") == 1);
    expect(SECTIONS, sections, 0); assert(plex_connect() == 0);
    expect(BASE "/playlists?playlistType=audio&X-Plex-Container-Start=0&X-Plex-Container-Size=128",
        "{\"MediaContainer\":{\"totalSize\":2,\"Metadata\":[{\"ratingKey\":\"19\",\"playlistType\":\"audio\",\"title\":\"Road Music extra\"},{\"ratingKey\":\"20\",\"playlistType\":\"audio\",\"title\":\"Road Music\"}]}}", 0);
    expect(BASE "/playlists/20/items?X-Plex-Container-Start=0&X-Plex-Container-Size=128",
        "{\"MediaContainer\":{\"totalSize\":2,\"Metadata\":[{\"type\":\"track\",\"ratingKey\":\"100\",\"title\":\"Repeated\"},{\"type\":\"track\",\"ratingKey\":\"100\",\"title\":\"Repeated\"}]}}", 0);
    assert(plex_list_audio(collect, NULL, 4096) == 2); assert(item_count == 2);
    assert(!strcmp(items[0].id, items[1].id)); assert(requests == expected);

    reset(); assert(configured("limit=1\nsection_id=2\n") == 1);
    expect(SECTIONS, sections, 0); assert(plex_connect() == 0);
    expect(PAGE2, page_a, 0); assert(plex_list_audio(collect, NULL, 4096) == 1); assert(item_count == 1);
    assert(requests == expected);

    reset(); assert(configured("section_id=2\n") == 1);
    expect(SECTIONS, sections, 0); assert(plex_connect() == 0);
    expect(PAGE2, page_a, 0); stop_at = 1; assert(plex_list_audio(collect, NULL, 4096) == 1); assert(requests == expected);

    reset(); assert(configured("section_id=2\n") == 1);
    expect(SECTIONS, sections, 0); assert(plex_connect() == 0);
    expect(PAGE2, "{\"MediaContainer\":{\"Metadata\":[{", 0);
    assert(plex_list_audio(collect, NULL, 4096) == -1); assert(item_count == 0);

    reset(); assert(configured("section_id=2\n") == 1);
    expect(SECTIONS, sections, 0); assert(plex_connect() == 0);
    expect(PAGE2, page_a, 0);
    expect(BASE "/library/sections/2/all?type=10&sort=titleSort&X-Plex-Container-Start=2&X-Plex-Container-Size=128", page_a, 0);
    assert(plex_list_audio(collect, NULL, 4096) == -1); assert(item_count == 2); assert(requests == expected);

    reset(); assert(configured("section_id=2\n") == 1);
    expect(SECTIONS, NULL, 401); assert(plex_connect() == -1); assert(!strstr(logs, "SECRET"));

    reset(); assert(configured("section_id=999\n") == 1);
    expect(SECTIONS, sections, 0); assert(plex_connect() == -1);
    assert(configured("section_id=2/../3\n") == -1);
    assert(configured("playlist_id=20\nplaylist=Name\n") == -1);
    assert(configured("unknown=value\n") == -1);
    assert(configured("limit=-1\n") == -1);
    assert(configured("token=INJECT\rHeader: value\n") == -1);
    assert(configured("url=http://user:password@server:32400\n") == -1);
    assert(configured("url=http://server:32400?token=SECRET\n") == -1);
    assert(configured("token=\n") == 0);
    assert(!strstr(logs, "SECRET"));
    // A failed settings refresh must leave old library IDs bound to the old server/token.
    plex_config_restore();
    assert(!strcmp(plex_base(), BASE));
    assert(strstr(plex_headers(), "X-Plex-Token: SECRET\r\n"));
    reset(); expect(PAGE2, page_a, 0);
    expect(BASE "/library/sections/2/all?type=10&sort=titleSort&X-Plex-Container-Start=2&X-Plex-Container-Size=128", page_b, 0);
    assert(plex_list_audio(collect, NULL, 4096) == 3); assert(requests == expected);
    genre_tests();
    order_tests();
    // Long Plex JWT-style tokens must not be truncated into a different credential.
    char token_options[1850]; memcpy(token_options, "token=", 6);
    memset(token_options + 6, 'J', 1800); token_options[1806] = '\n'; token_options[1807] = 0;
    assert(configured(token_options) == 1);
    const char *token_header = strstr(plex_headers(), "X-Plex-Token: "); assert(token_header);
    token_header += strlen("X-Plex-Token: ");
    assert(strstr(token_header, "\r\n") - token_header == 1800);
    assert(!strstr(logs, "JJJJJJ"));
    remove(config_path);
    puts("Plex backend tests passed: artist/album/genres, track/disc/year, batched fallback/cache, optional failures, pagination, playlists, limits, config and credentials.");
    return 0;
}

// Plex music client for FruityFish. Uses PMS's documented JSON API and HTTP MP3 transcoding.
// No account password, cloud discovery, external bridge or game code is involved.
// GPL-3.0-or-later; see LICENSE. API: https://developer.plex.tv/pms/
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plex.h"
#include "../net/net.h"
#include "../config.h"

#define PAGE_SIZE 128
#define MAX_SECTIONS 64
#define MAX_BODY (8u << 20)
#define MAX_ALBUM_CACHE 65536       // optional metadata only; never limits audio tracks
#define ALBUM_BLOCK 256            // allocate only for albums actually encountered
#define ALBUM_BATCH 24

static plex_log_fn g_log;
static char g_base[384], g_token[2048], g_headers[4096];
static char g_section[40], g_playlist_id[40], g_playlist[160];
static char g_sections[MAX_SECTIONS][40];
static int g_nsections, g_limit, g_configured;
static struct {
    char base[sizeof g_base], token[sizeof g_token], headers[sizeof g_headers];
    char section[sizeof g_section], playlist_id[sizeof g_playlist_id], playlist[sizeof g_playlist];
    char sections[sizeof g_sections];
    int nsections, limit, configured;
} g_accepted;

void plex_config_accept(void) {
    memcpy(g_accepted.base, g_base, sizeof g_base);
    memcpy(g_accepted.token, g_token, sizeof g_token);
    memcpy(g_accepted.headers, g_headers, sizeof g_headers);
    memcpy(g_accepted.section, g_section, sizeof g_section);
    memcpy(g_accepted.playlist_id, g_playlist_id, sizeof g_playlist_id);
    memcpy(g_accepted.playlist, g_playlist, sizeof g_playlist);
    memcpy(g_accepted.sections, g_sections, sizeof g_sections);
    g_accepted.nsections = g_nsections; g_accepted.limit = g_limit; g_accepted.configured = g_configured;
}
void plex_config_restore(void) {
    memcpy(g_base, g_accepted.base, sizeof g_base);
    memcpy(g_token, g_accepted.token, sizeof g_token);
    memcpy(g_headers, g_accepted.headers, sizeof g_headers);
    memcpy(g_section, g_accepted.section, sizeof g_section);
    memcpy(g_playlist_id, g_accepted.playlist_id, sizeof g_playlist_id);
    memcpy(g_playlist, g_accepted.playlist, sizeof g_playlist);
    memcpy(g_sections, g_accepted.sections, sizeof g_sections);
    g_nsections = g_accepted.nsections; g_limit = g_accepted.limit; g_configured = g_accepted.configured;
}

const char *plex_base(void) { return g_base; }
const char *plex_headers(void) { return g_headers; }
static void note(const char *s) { if (g_log) g_log("plex: %s", s); }
static int numeric_id(const char *s) {
    size_t n = strlen(s);
    if (!n || n >= 40) return 0;
    for (size_t i = 0; i < n; ++i) if (s[i] < '0' || s[i] > '9') return 0;
    return 1;
}
static int copy(char *out, size_t n, const char *s) {
    size_t len = strlen(s);
    if (len >= n) return -1;
    memcpy(out, s, len + 1); return 0;
}
static int parse_limit(const char *s, int *v) {
    if (!*s) return -1;
    for (const char *p = s; *p; ++p) if (*p < '0' || *p > '9') return -1;
    errno = 0; char *e; long k = strtol(s, &e, 10);
    if (errno || *e || k < 0 || k > INT_MAX) return -1;
    *v = (int)k; return 0;
}
static int valid_base(const char *s) {
    const char *host;
    if (!strncmp(s, "http://", 7)) host = s + 7;
    else if (!strncmp(s, "https://", 8)) host = s + 8;
    else return 0;
    if (!*host || *host == '/' || *host == ':') return 0;
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p)
        if (*p <= 32 || *p >= 127 || *p == '@' || *p == '?' || *p == '#' || *p == '\\') return 0;
    return 1;
}

int plex_config_load(const char *path, plex_log_fn log) {
    g_log = log; g_configured = 0; g_nsections = 0; g_limit = 0;
    g_base[0] = g_token[0] = g_headers[0] = g_section[0] = g_playlist_id[0] = g_playlist[0] = 0;
    FILE *f = fopen(path, "r");
    if (!f) {
        if (errno != ENOENT) { note("cannot read config"); return -1; }
        f = fopen(path, "w");
        if (f) {
            fputs("# FruityFish Plex: use your Plex Media Server's LAN address, not app.plex.tv.\n"
                  "url=http://192.168.1.10:32400\n"
                  "token=\n"
                  "# Optional music library section ID; blank selects all accessible music sections.\n"
                  "section_id=\n"
                  "# Optional audio playlist: exact name OR numeric playlist_id (not both).\n"
                  "playlist=\nplaylist_id=\n"
                  "# Maximum tracks (0 = all tracks supported by the player).\nlimit=0\n", f);
            fclose(f); note("config template written; fill in url and token");
        } else note("config missing and template could not be written");
        return 0;
    }
    char line[4096]; int bad = 0;
    while (fgets(line, sizeof line, f)) {
        size_t len = strlen(line);
        if (len && line[len - 1] != '\n' && !feof(f)) { bad = 1; break; }
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r' || line[len - 1] == ' ' || line[len - 1] == '\t')) line[--len] = 0;
        char *p = line; while (*p == ' ' || *p == '\t') ++p;
        if (!*p || *p == '#') continue;
        char *eq = strchr(p, '=');
        if (!eq) { bad = 1; break; }
        *eq++ = 0;
        if (!strcmp(p, "url")) bad = copy(g_base, sizeof g_base, eq);
        else if (!strcmp(p, "token") || !strcmp(p, "api_key")) bad = copy(g_token, sizeof g_token, eq);
        else if (!strcmp(p, "section_id")) bad = copy(g_section, sizeof g_section, eq);
        else if (!strcmp(p, "playlist_id")) bad = copy(g_playlist_id, sizeof g_playlist_id, eq);
        else if (!strcmp(p, "playlist")) bad = copy(g_playlist, sizeof g_playlist, eq);
        else if (!strcmp(p, "limit")) bad = parse_limit(eq, &g_limit);
        else bad = 1;
        if (bad) break;
    }
    if (ferror(f)) bad = 1;
    fclose(f);
    if (bad) { note("invalid config field or overlong line (values not logged)"); return -1; }
    if (!g_base[0] || !g_token[0]) { note("not configured: url or token is empty"); return 0; }
    size_t n = strlen(g_base); while (n && g_base[n - 1] == '/') g_base[--n] = 0;
    if (!valid_base(g_base)) { note("url must be an HTTP(S) server URL without credentials, query or fragment"); return -1; }
    for (const unsigned char *p = (const unsigned char *)g_token; *p; ++p)
        if (*p < 33 || *p > 126) { note("token must contain printable characters without whitespace"); return -1; }
    if ((g_section[0] && !numeric_id(g_section)) || (g_playlist_id[0] && !numeric_id(g_playlist_id))) {
        note("section_id and playlist_id must be decimal IDs"); return -1;
    }
    if (g_playlist[0] && g_playlist_id[0]) { note("choose playlist or playlist_id, not both"); return -1; }
    int h = snprintf(g_headers, sizeof g_headers,
        "Accept: application/json\r\nX-Plex-Token: %s\r\n"
        "X-Plex-Client-Identifier: fruityfish-plex-ps5\r\n"
        "X-Plex-Product: FruityFish Plex\r\nX-Plex-Version: %s\r\n"
        "X-Plex-Platform: PS5\r\nX-Plex-Device: PS5\r\n"
        "X-Plex-Client-Profile-Name: Generic\r\n"
        // PMS expects the raw directive in an HTTP header; URL-encode it only as a query argument.
        "X-Plex-Client-Profile-Extra: add-transcode-target(type=musicProfile&context=streaming&protocol=http&container=mp3&audioCodec=mp3&replace=true)\r\n",
        g_token, APP_VERSION);
    if (h < 0 || (size_t)h >= sizeof g_headers) { g_headers[0] = 0; return -1; }
    g_configured = 1; return 1;
}

// Bounded, strict JSON traversal. Values are slices of the response, never copied wholesale.
typedef struct { const char *p, *end; } value;
typedef struct { char *body; value container; } document;
static const char *ws(const char *p, const char *end) { while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p; return p; }
static int hex(unsigned char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; }
static const char *string_end(const char *p, const char *end) {
    if (p == end || *p++ != '"') return NULL;
    while (p < end) {
        unsigned char c = (unsigned char)*p++;
        if (c == '"') return p;
        if (c < 32) return NULL;
        if (c == '\\') {
            if (p == end) return NULL;
            char e = *p++;
            if (e == 'u') { for (int i = 0; i < 4; ++i) if (p == end || hex((unsigned char)*p++) < 0) return NULL; }
            else if (!strchr("\"\\/bfnrt", e)) return NULL;
        }
    }
    return NULL;
}
static const char *skip_value(const char *p, const char *end, int depth) {
    p = ws(p, end); if (p == end || depth > 32) return NULL;
    if (*p == '"') return string_end(p, end);
    if (*p == '{' || *p == '[') {
        char close = *p == '{' ? '}' : ']'; int object = *p++ == '{';
        p = ws(p, end); if (p < end && *p == close) return p + 1;
        for (;;) {
            if (object) { p = string_end(p, end); if (!p) return NULL; p = ws(p, end); if (p == end || *p++ != ':') return NULL; }
            p = skip_value(p, end, depth + 1); if (!p) return NULL;
            p = ws(p, end); if (p == end) return NULL;
            if (*p == close) return p + 1;
            if (*p++ != ',') return NULL;
            p = ws(p, end);
        }
    }
    const char *q = p;
    while (q < end && *q != ',' && *q != ']' && *q != '}' && *q != ' ' && *q != '\n' && *q != '\r' && *q != '\t') ++q;
    size_t n = (size_t)(q - p);
    if ((n == 4 && (!memcmp(p, "true", 4) || !memcmp(p, "null", 4))) || (n == 5 && !memcmp(p, "false", 5))) return q;
    const char *r = p;
    if (r < q && *r == '-') ++r;
    if (r == q || *r < '0' || *r > '9') return NULL;
    if (*r == '0') ++r; else while (r < q && *r >= '0' && *r <= '9') ++r;
    if (r < q && *r == '.') { ++r; if (r == q || *r < '0' || *r > '9') return NULL; while (r < q && *r >= '0' && *r <= '9') ++r; }
    if (r < q && (*r == 'e' || *r == 'E')) { ++r; if (r < q && (*r == '+' || *r == '-')) ++r; if (r == q || *r < '0' || *r > '9') return NULL; while (r < q && *r >= '0' && *r <= '9') ++r; }
    return r == q ? q : NULL;
}
static unsigned u4(const char *p) { unsigned u = 0; for (int i = 0; i < 4; ++i) u = u * 16 + (unsigned)hex((unsigned char)p[i]); return u; }
static int text(value v, char *out, size_t cap) {
    if (!cap) return -1; out[0] = 0;
    if (!v.p || v.p == v.end || *v.p != '"') return -1;
    size_t n = 0; int truncated = 0; const char *p = v.p + 1;
    while (p < v.end - 1) {
        unsigned c = (unsigned char)*p++; char utf[4]; size_t k = 1;
        if (c == '\\') {
            char e = *p++;
            if (e == 'u') {
                c = u4(p); p += 4;
                if (c >= 0xD800 && c <= 0xDBFF && p + 6 <= v.end - 1 && p[0] == '\\' && p[1] == 'u') {
                    unsigned lo = u4(p + 2);
                    if (lo >= 0xDC00 && lo <= 0xDFFF) { c = 0x10000 + ((c - 0xD800) << 10) + lo - 0xDC00; p += 6; }
                    else c = '?';
                } else if (c >= 0xD800 && c <= 0xDFFF) c = '?';
            } else c = (e == 'b' || e == 'f' || e == 'n' || e == 'r' || e == 't') ? ' ' : (unsigned char)e;
        } else if (c >= 0xC2 && c <= 0xF4) {
            // Keep complete UTF-8 sequences when shortening a display name.
            k = c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; utf[0] = (char)c;
            if ((size_t)(v.end - 1 - p) < k - 1) return -1;
            for (size_t i = 1; i < k; ++i) { unsigned char t = (unsigned char)*p++; if ((t & 0xC0) != 0x80) return -1; utf[i] = (char)t; }
            if (n + k < cap && !truncated) { memcpy(out + n, utf, k); n += k; } else truncated = 1;
            continue;
        }
        if (c < 0x80) { utf[0] = c >= 32 ? (char)c : ' '; k = 1; }
        else if (c < 0x800) { utf[0] = (char)(0xC0 | c >> 6); utf[1] = (char)(0x80 | (c & 63)); k = 2; }
        else if (c < 0x10000) { utf[0] = (char)(0xE0 | c >> 12); utf[1] = (char)(0x80 | ((c >> 6) & 63)); utf[2] = (char)(0x80 | (c & 63)); k = 3; }
        else { utf[0] = (char)(0xF0 | c >> 18); utf[1] = (char)(0x80 | ((c >> 12) & 63)); utf[2] = (char)(0x80 | ((c >> 6) & 63)); utf[3] = (char)(0x80 | (c & 63)); k = 4; }
        if (n + k < cap && !truncated) { memcpy(out + n, utf, k); n += k; } else truncated = 1;
    }
    out[n] = 0; return truncated ? 1 : 0;
}
static value field(value object, const char *name) {
    value none = {0};
    if (!object.p || *object.p != '{') return none;
    const char *p = ws(object.p + 1, object.end);
    while (p < object.end && *p != '}') {
        const char *e = string_end(p, object.end); if (!e) return none;
        char key[64]; value k = {p, e}; int match = text(k, key, sizeof key) == 0 && !strcmp(key, name);
        p = ws(e, object.end); if (p == object.end || *p++ != ':') return none;
        p = ws(p, object.end); e = skip_value(p, object.end, 0); if (!e) return none;
        if (match) { value r = {p, e}; return r; }
        p = ws(e, object.end); if (p < object.end && *p == ',') p = ws(p + 1, object.end);
    }
    return none;
}
static int number(value v, long long *n) {
    if (!v.p || v.end <= v.p || v.end - v.p >= 32) return -1;
    char b[32]; memcpy(b, v.p, (size_t)(v.end - v.p)); b[v.end - v.p] = 0;
    for (char *p = b; *p; ++p) if (*p < '0' || *p > '9') return -1;
    errno = 0; char *e; long long k = strtoll(b, &e, 10);
    if (errno || *e) return -1; *n = k; return 0;
}
static int id_field(value obj, const char *key, char out[40]) {
    value v = field(obj, key); out[0] = 0;
    if (!v.p) return -1;
    if (*v.p == '"') { if (text(v, out, 40) != 0) return -1; }
    else { size_t n = (size_t)(v.end - v.p); if (n >= 40) return -1; memcpy(out, v.p, n); out[n] = 0; }
    return numeric_id(out) ? 0 : -1;
}
static int string_field(value obj, const char *key, char *out, size_t n) { return text(field(obj, key), out, n); }
// On first call cursor must be NULL. 1 item, 0 end, -1 wrong shape.
static int next(value array, const char **cursor, value *out) {
    if (!array.p || *array.p != '[') return -1;
    const char *p = *cursor ? *cursor : array.p + 1;
    p = ws(p, array.end); if (p < array.end && *p == ',') p = ws(p + 1, array.end);
    if (p == array.end || *p == ']') return 0;
    const char *e = skip_value(p, array.end, 0); if (!e) return -1;
    out->p = p; out->end = e; *cursor = e; return 1;
}
static int get_document(const char *path, document *d) {
    memset(d, 0, sizeof *d); char url[1536];
    int u = snprintf(url, sizeof url, "%s%s", g_base, path);
    if (u < 0 || (size_t)u >= sizeof url) { note("request URL too long"); return -1; }
    uint8_t *body = NULL; size_t n = 0;
    int r = net_get(url, g_headers, &body, &n, MAX_BODY, NULL);
    if (r) { if (g_log) g_log("plex: request failed (HTTP/network %d); check server access and token", r); free(body); return -1; }
    if (!body || !n) { free(body); note("empty JSON response"); return -1; }
    const char *p = ws((char *)body, (char *)body + n), *e = skip_value(p, (char *)body + n, 0);
    if (!e || ws(e, (char *)body + n) != (char *)body + n) { free(body); note("invalid or incomplete JSON response"); return -1; }
    value root = {p, e}, container = field(root, "MediaContainer");
    if (!container.p || *container.p != '{') { free(body); note("response has no MediaContainer"); return -1; }
    d->body = (char *)body; d->container = container; return 0;
}

int plex_connect(void) {
    if (!g_configured) return -1;
    g_nsections = 0; document d;
    if (get_document("/library/sections", &d)) return -1;
    value dirs = field(d.container, "Directory"), obj; const char *cursor = NULL; int step;
    if (!dirs.p) { free(d.body); note("no accessible libraries"); return (g_playlist[0] || g_playlist_id[0]) ? 0 : -1; }
    while ((step = next(dirs, &cursor, &obj)) > 0) {
        char type[32], id[40];
        if (string_field(obj, "type", type, sizeof type) != 0 || strcmp(type, "artist") || id_field(obj, "key", id)) continue;
        if (g_section[0] && strcmp(g_section, id)) continue;
        if (g_nsections == MAX_SECTIONS) { free(d.body); note("too many music libraries; select section_id"); return -1; }
        memcpy(g_sections[g_nsections++], id, sizeof id);
    }
    free(d.body);
    if (step < 0) { note("invalid library list"); return -1; }
    if (g_section[0] && !g_nsections) { note("section_id is not an accessible music library"); return -1; }
    if (!g_nsections && !g_playlist[0] && !g_playlist_id[0]) { note("no accessible music libraries"); return -1; }
    if (g_log) g_log("plex: connected; %d music section(s)", g_nsections);
    return 0;
}

// Validates server pagination before accepting a second page (never silently repeat page zero).
static int page_done(value container, int start, int count, int *done) {
    long long offset, total; value off = field(container, "offset"), size = field(container, "totalSize");
    if (off.p && (number(off, &offset) || offset != start)) { note("server returned an unexpected page offset"); return -1; }
    if (start && count && !off.p) { note("server omitted pagination offset; refusing a possibly repeated page"); return -1; }
    if (size.p) {
        if (number(size, &total) || total > INT_MAX) { note("invalid totalSize"); return -1; }
        if (start > total || count > total - start) { note("page exceeds totalSize"); return -1; }
        if (!count && start < total) { note("server returned an empty page before totalSize"); return -1; }
        *done = (long long)start + count >= total;
    } else *done = count < PAGE_SIZE;
    return 0;
}
static int resolve_playlist(char id[40]) {
    if (g_playlist_id[0]) return copy(id, 40, g_playlist_id);
    id[0] = 0; int start = 0;
    for (int pages = 0; pages < 4096; ++pages) {
        char path[256]; snprintf(path, sizeof path, "/playlists?playlistType=audio&X-Plex-Container-Start=%d&X-Plex-Container-Size=%d", start, PAGE_SIZE);
        document d; if (get_document(path, &d)) return -1;
        value arr = field(d.container, "Metadata"), obj; const char *cursor = NULL; int count = 0, step = 0;
        if (arr.p) while ((step = next(arr, &cursor, &obj)) > 0) {
            ++count; char title[160], type[32], found[40];
            if (string_field(obj, "title", title, sizeof title) != 0 || strcmp(title, g_playlist) ||
                string_field(obj, "playlistType", type, sizeof type) != 0 || strcmp(type, "audio") || id_field(obj, "ratingKey", found)) continue;
            if (id[0]) { free(d.body); note("multiple audio playlists have this name; use playlist_id"); return -1; }
            memcpy(id, found, 40);
        }
        int done = 0, failed = step < 0 || page_done(d.container, start, count, &done);
        free(d.body); if (failed) return -1;
        if (done) { if (!id[0]) note("audio playlist name was not found (exact match required)"); return id[0] ? 0 : -1; }
        if (count <= 0 || start > INT_MAX - count) return -1;
        start += count;
    }
    note("playlist search exceeded its page limit"); return -1;
}
struct genre_data { int count; char name[PLEX_MAX_GENRES][PLEX_GENRE_NAME]; };
static void genres(value obj, struct genre_data *out) {
    memset(out, 0, sizeof *out);
    value arr = field(obj, "Genre"), tag; const char *cursor = NULL;
    while (next(arr, &cursor, &tag) > 0) {
        char label[PLEX_GENRE_NAME];
        // Never turn a truncated label into a different genre identity.
        if (string_field(tag, "tag", label, sizeof label)) continue;
        size_t begin = 0, end = strlen(label);
        while (begin < end && isspace((unsigned char)label[begin])) begin++;
        while (end > begin && isspace((unsigned char)label[end - 1])) end--;
        if (begin == end) continue;
        memmove(label, label + begin, end - begin); label[end - begin] = 0;
        int duplicate = 0;
        for (int i = 0; i < out->count; ++i) if (!strcmp(label, out->name[i])) duplicate = 1;
        if (!duplicate && out->count < PLEX_MAX_GENRES)
            memcpy(out->name[out->count++], label, strlen(label) + 1);
    }
}
static int metadata_index(value v) {
    long long n;
    if (number(v, &n)) return 0;
    return n > INT_MAX ? INT_MAX : (int)n;
}
static int metadata_year(value v) {
    long long n;
    return !number(v, &n) && n > 0 && n <= 9999 ? (int)n : 0;
}
static int track(value obj, plex_item *it) {
    char type[32]; memset(it, 0, sizeof *it);
    if (string_field(obj, "type", type, sizeof type) != 0 || strcmp(type, "track")) return 0;
    if (id_field(obj, "ratingKey", it->id)) { note("track has an invalid ratingKey"); return -1; }
    if (id_field(obj, "parentRatingKey", it->album_id)) it->album_id[0] = 0;
    if (string_field(obj, "title", it->name, sizeof it->name) < 0) copy(it->name, sizeof it->name, "Untitled");
    (void)string_field(obj, "parentTitle", it->album_name, sizeof it->album_name);
    (void)string_field(obj, "grandparentTitle", it->album_artist, sizeof it->album_artist);
    if (string_field(obj, "originalTitle", it->artist, sizeof it->artist) < 0 || !it->artist[0])
        memcpy(it->artist, it->album_artist, sizeof it->artist);
    it->track_number = metadata_index(field(obj, "index"));
    it->disc_number = metadata_index(field(obj, "parentIndex"));
    it->album_year = metadata_year(field(obj, "parentYear"));
    struct genre_data tags; genres(obj, &tags); it->genre_count = tags.count;
    memcpy(it->genres, tags.name, sizeof it->genres);
    long long duration;
    if (!number(field(obj, "duration"), &duration)) it->secs = duration / 1000 > INT_MAX ? INT_MAX : (int)(duration / 1000);
    return 1;
}

// One cache per list transaction: no server/token state survives a refresh or rollback.
// Failed and missing albums are cached too. Batch requests cover only selected
// tracks within the active limit, never every album in an unrelated library.
struct album_entry { char id[40], title[160]; int state, year; struct genre_data tags; };
struct album_cache {
    struct album_entry *block[MAX_ALBUM_CACHE / ALBUM_BLOCK];
    int *slot;
    int limit, n, slots, growth_stopped, warned, failures, disabled;
};
static void album_warning(struct album_cache *c) {
    if (!c->warned++) note("some album metadata is unavailable; audio listing remains available");
}
static struct album_entry *album_at(struct album_cache *c, int i) {
    return &c->block[i / ALBUM_BLOCK][i % ALBUM_BLOCK];
}
static uint32_t album_hash(const char *id) {
    uint32_t hash = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)id; *p; ++p) hash = (hash ^ *p) * 16777619u;
    return hash;
}
static void album_cache_init(struct album_cache *c, int limit) {
    memset(c, 0, sizeof *c);
    c->limit = limit < MAX_ALBUM_CACHE ? limit : MAX_ALBUM_CACHE;
}
static int album_rehash(struct album_cache *c, int slots) {
    int *table = calloc((size_t)slots, sizeof *table);
    if (!table) return -1;
    for (int i = 0; i < c->n; ++i) {
        uint32_t at = album_hash(album_at(c, i)->id) & (uint32_t)(slots - 1);
        while (table[at]) at = (at + 1) & (uint32_t)(slots - 1);
        table[at] = i + 1;
    }
    free(c->slot); c->slot = table; c->slots = slots;
    return 0;
}
static void album_cache_free(struct album_cache *c) {
    for (int i = 0; i < MAX_ALBUM_CACHE / ALBUM_BLOCK; ++i) free(c->block[i]);
    free(c->slot);
}
static struct album_entry *album_find(struct album_cache *c, const char *id, int create, int *index) {
    if (!id[0]) return NULL;
    uint32_t hash = album_hash(id);
    for (int probe = 0; probe < c->slots; ++probe) {
        int *slot = &c->slot[(hash + (uint32_t)probe) & (uint32_t)(c->slots - 1)];
        if (!*slot) break;
        struct album_entry *a = album_at(c, *slot - 1);
        if (!strcmp(a->id, id)) {
            if (index) *index = *slot - 1;
            return a;
        }
    }
    if (!create || c->growth_stopped) return NULL;
    if (c->n >= c->limit) { c->growth_stopped = 1; album_warning(c); return NULL; }
    if (c->n >= c->slots / 2 && album_rehash(c, c->slots ? c->slots * 2 : 2)) {
        c->growth_stopped = 1; album_warning(c); return NULL;
    }
    if (!(c->n % ALBUM_BLOCK)) {
        int count = c->limit - c->n < ALBUM_BLOCK ? c->limit - c->n : ALBUM_BLOCK;
        c->block[c->n / ALBUM_BLOCK] = calloc((size_t)count, sizeof(struct album_entry));
        if (!c->block[c->n / ALBUM_BLOCK]) { c->growth_stopped = 1; album_warning(c); return NULL; }
    }
    uint32_t at = hash & (uint32_t)(c->slots - 1);
    while (c->slot[at]) at = (at + 1) & (uint32_t)(c->slots - 1);
    struct album_entry *a = album_at(c, c->n); memcpy(a->id, id, strlen(id) + 1);
    if (index) *index = c->n;
    c->slot[at] = ++c->n;
    return a;
}
static void album_failed(struct album_cache *c) {
    album_warning(c);
    if (++c->failures >= 2) c->disabled = 1;
}
static void album_fetch(struct album_cache *c, const int *indices, int n) {
    char path[1100]; size_t used = (size_t)snprintf(path, sizeof path, "/library/metadata/");
    for (int i = 0; i < n; ++i) {
        struct album_entry *a = album_at(c, indices[i]);
        a->state = 2; // negative-cache even failed/incomplete optional responses
        int k = snprintf(path + used, sizeof path - used, "%s%s", i ? "," : "", a->id);
        if (k < 0 || (size_t)k >= sizeof path - used) { album_warning(c); return; }
        used += (size_t)k;
    }
    int k = snprintf(path + used, sizeof path - used, "?X-Plex-Container-Start=0&X-Plex-Container-Size=%d", ALBUM_BATCH);
    if (k < 0 || (size_t)k >= sizeof path - used) { album_warning(c); return; }
    document d;
    if (get_document(path, &d)) { album_failed(c); return; }
    value arr = field(d.container, "Metadata"), obj; const char *cursor = NULL; int step;
    while ((step = next(arr, &cursor, &obj)) > 0) {
        char id[40], type[32];
        if (id_field(obj, "ratingKey", id) || string_field(obj, "type", type, sizeof type) || strcmp(type, "album")) continue;
        for (int i = 0; i < n; ++i) {
            struct album_entry *a = album_at(c, indices[i]);
            if (strcmp(a->id, id)) continue;
            genres(obj, &a->tags);
            (void)string_field(obj, "title", a->title, sizeof a->title);
            a->year = metadata_year(field(obj, "year"));
            break;
        }
    }
    if (step < 0) album_failed(c); else c->failures = 0;
    free(d.body);
}
static void album_warm(value arr, struct album_cache *cache, int remaining) {
    if (cache->disabled) return;
    value obj; const char *cursor = NULL; int step, selected = 0, batch[ALBUM_BATCH], n = 0;
    while (selected < remaining && (step = next(arr, &cursor, &obj)) > 0) {
        plex_item it; int kind = track(obj, &it);
        if (kind < 0) break; // the delivery pass owns errors and callback early-stop semantics
        if (!kind) continue;
        selected++;
        if ((it.genre_count && it.album_name[0]) || !it.album_id[0]) continue;
        int index;
        struct album_entry *a = album_find(cache, it.album_id, 1, &index);
        if (!a || a->state) continue;
        a->state = 1; batch[n++] = index;
        if (n == ALBUM_BATCH) { album_fetch(cache, batch, n); n = 0; if (cache->disabled) break; }
    }
    if (n) album_fetch(cache, batch, n);
}
static void album_apply(plex_item *it, struct album_cache *cache) {
    struct album_entry *a = album_find(cache, it->album_id, 0, NULL);
    if (!a) return;
    if (!it->genre_count) { it->genre_count = a->tags.count; memcpy(it->genres, a->tags.name, sizeof it->genres); }
    if (!it->album_name[0]) memcpy(it->album_name, a->title, sizeof it->album_name);
    if (!it->album_year) it->album_year = a->year;
}
static int list_path(const char *base, int (*cb)(const plex_item *, void *), void *ud, int limit, int *count, int *stopped,
                     struct album_cache *cache) {
    int start = 0;
    for (int pages = 0; pages < 32768; ++pages) {
        char path[512]; snprintf(path, sizeof path, "%s%cX-Plex-Container-Start=%d&X-Plex-Container-Size=%d", base, strchr(base, '?') ? '&' : '?', start, PAGE_SIZE);
        document d; if (get_document(path, &d)) return -1;
        value arr = field(d.container, "Metadata"), obj; const char *cursor = NULL; int fetched = 0, step = 0;
        // Validate array shape and pagination before optional requests or callbacks,
        // including when the caller's limit would stop midway through this page.
        const char *check = NULL;
        if (arr.p) while ((step = next(arr, &check, &obj)) > 0) ++fetched;
        int done = 0;
        if (step < 0 || page_done(d.container, start, fetched, &done)) { free(d.body); return -1; }
        if (cb) album_warm(arr, cache, limit - *count);
        if (arr.p) while ((step = next(arr, &cursor, &obj)) > 0) {
            plex_item it; int k = track(obj, &it);
            if (k < 0) { free(d.body); return -1; }
            if (!k) continue;
            album_apply(&it, cache);
            ++*count;
            int stop = cb ? cb(&it, ud) : 0;
            if (stop || *count >= limit) { free(d.body); *stopped = 1; return 0; }
        }
        free(d.body); if (step < 0) return -1;
        if (done) return 0;
        if (fetched <= 0 || start > INT_MAX - fetched) return -1;
        start += fetched;
    }
    note("music library exceeded its page limit"); return -1;
}
int plex_list_audio(int (*cb)(const plex_item *, void *), void *ud, int max) {
    if (!g_configured || max < 0) return -1;
    if (!max) return 0;
    int limit = g_limit > 0 && g_limit < max ? g_limit : max, count = 0, stopped = 0;
    struct album_cache cache; album_cache_init(&cache, limit);
    int failed = 0;
    if (g_playlist[0] || g_playlist_id[0]) {
        char id[40], path[128];
        if (resolve_playlist(id)) failed = 1;
        else {
            snprintf(path, sizeof path, "/playlists/%s/items", id);
            failed = list_path(path, cb, ud, limit, &count, &stopped, &cache) != 0;
        }
    } else for (int i = 0; i < g_nsections && !stopped; ++i) {
        char path[256];
        snprintf(path, sizeof path, "/library/sections/%s/all?type=10&sort=titleSort", g_sections[i]);
        if (list_path(path, cb, ud, limit, &count, &stopped, &cache)) { failed = 1; break; }
    }
    album_cache_free(&cache);
    return failed ? -1 : count;
}
static void finish_url(int wrote, char *out, size_t n) { if (n && (wrote < 0 || (size_t)wrote >= n)) out[0] = 0; }
void plex_audio_url(const char *id, int rate, char *out, size_t n) {
    (void)rate; // MP3's actual sample rate is decoded and resampled on-console.
    if (!n) return; out[0] = 0;
    if (!g_configured || !numeric_id(id)) return;
    int k = snprintf(out, n, "%s/music/:/transcode/universal/start.mp3?path=%%2Flibrary%%2Fmetadata%%2F%s"
        "&protocol=http&directPlay=0&directStream=0&directStreamAudio=0&musicBitrate=320&audioChannelCount=2"
        "&mediaIndex=0&partIndex=0&offset=0", g_base, id);
    finish_url(k, out, n);
}
void plex_image_url(const char *id, int size, char *out, size_t n) {
    if (!n) return; out[0] = 0;
    if (!g_configured || !numeric_id(id) || size < 1 || size > 2048) return;
    int k = snprintf(out, n, "%s/photo/:/transcode?url=%%2Flibrary%%2Fmetadata%%2F%s%%2Fthumb"
        "&width=%d&height=%d&minSize=1&upscale=1&format=jpg&quality=92", g_base, id, size, size);
    finish_url(k, out, n);
}

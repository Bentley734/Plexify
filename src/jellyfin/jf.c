// jf.c - a small client for a Jellyfin server (see jf.h).
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// Config (one key=value per line, # comments on their own lines):
//   url=http://192.168.1.10:8096   the server (http or https; https is encrypted but not verified, see net.c)
//   api_key=<key>                  Dashboard -> API Keys
//   user=<name>                    optional: whose library and playlists (default: the first user)
//   playlist=<name>                optional: one playlist (name search) instead of the whole library
//   parent_id=<id>                 optional: any item id (playlist, album, artist, library folder)
//   genre=<name>                   optional: only this genre
//   limit=0                        max tracks (0 = all, up to the player's maximum)
// Older keys (bitrate=, exclusive=) are accepted and ignored.
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "jf.h"
#include "json.h"
#include "../net/net.h"
#include "../config.h"

static jf_log_fn g_log;
static char g_base[256], g_key[128], g_hdr[512], g_uid[64];
static char g_user[128], g_playlist[128], g_parent[64], g_genre[128];
static int g_limit;

const char *jf_base(void) { return g_base; }
const char *jf_headers(void) { return g_hdr; }

static void trim(char *s) {
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
}
static int key(const char *l, const char *k, char *out, size_t n) {
    size_t kl = strlen(k);
    if (strncmp(l, k, kl) || l[kl] != '=') return 0;
    snprintf(out, n, "%s", l + kl + 1);
    return 1;
}

int jf_config_load(const char *path, jf_log_fn log) {
    g_log = log;
    FILE *f = fopen(path, "r");
    if (!f) {
        if ((f = fopen(path, "w"))) {
            fputs("# " APP_NAME ": a client for your Jellyfin server. Fill in url and api_key.\n"
                  "# url: the server, e.g. http://192.168.1.10:8096\n"
                  "# api_key: Jellyfin Dashboard -> API Keys -> +\n"
                  "url=\n"
                  "api_key=\n"
                  "# optional: user name (default: the first user), a playlist name, or any item id\n"
                  "user=\n"
                  "playlist=\n"
                  "parent_id=\n"
                  "genre=\n"
                  "# limit: max tracks, 0 = all\n"
                  "limit=0\n", f);
            fclose(f);
        }
        log("jellyfin: no config, template written to %s", path);
        return 0;
    }
    char l[512], lim[16] = "0";
    g_base[0] = g_key[0] = g_user[0] = g_playlist[0] = g_parent[0] = g_genre[0] = 0;
    while (fgets(l, sizeof l, f)) {
        trim(l);
        if (l[0] == '#' || !l[0]) continue;
        (void)(key(l, "url", g_base, sizeof g_base) || key(l, "api_key", g_key, sizeof g_key) ||
        key(l, "user", g_user, sizeof g_user) || key(l, "playlist", g_playlist, sizeof g_playlist) ||
        key(l, "parent_id", g_parent, sizeof g_parent) || key(l, "genre", g_genre, sizeof g_genre) ||
        key(l, "limit", lim, sizeof lim));
    }
    fclose(f);
    g_limit = atoi(lim);
    size_t bl = strlen(g_base);
    while (bl && g_base[bl - 1] == '/') g_base[--bl] = 0;
    if (!g_base[0] || !g_key[0]) { log("jellyfin: not configured (url / api_key empty in %s)", path); return 0; }
    if (strncmp(g_base, "http://", 7) && strncmp(g_base, "https://", 8)) { log("jellyfin: url must start with http:// or https://"); return -1; }
    snprintf(g_hdr, sizeof g_hdr,
             "Authorization: MediaBrowser Client=\"%s\", Device=\"PS5\", DeviceId=\"%s-ps5\", Version=\"%s\", Token=\"%s\"\r\n",
             APP_NAME, APP_NAME, APP_VERSION, g_key);
    return 1;
}

char *jf_get(const char *path, size_t max, size_t *len) {
    char url[1400];
    snprintf(url, sizeof url, "%s%s", g_base, path);
    uint8_t *b = NULL; size_t n = 0;
    int r = net_get(url, g_hdr, &b, &n, max, NULL);
    if (r) { if (g_log) g_log("jellyfin: GET %s -> %d %s", path, r, net_why); return NULL; }
    if (len) *len = n;
    return (char *)b;
}

static void urlenc(const char *in, char *out, size_t n) {
    static const char hx[] = "0123456789ABCDEF";
    size_t o = 0;
    for (; *in && o + 4 < n; in++) {
        unsigned char c = (unsigned char)*in;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
            out[o++] = (char)c;
        else { out[o++] = '%'; out[o++] = hx[c >> 4]; out[o++] = hx[c & 15]; }
    }
    out[o] = 0;
}

struct user_find { const char *want; char id[64]; };
static int user_cb(const jf_item *it, void *ud) {
    struct user_find *u = ud;
    if (!u->id[0] || (u->want[0] && !strcasecmp(it->name, u->want))) snprintf(u->id, sizeof u->id, "%s", it->id);
    return u->want[0] && !strcasecmp(it->name, u->want);
}
static int first_cb(const jf_item *it, void *ud) { snprintf(ud, 64, "%s", it->id); return 1; }

int jf_connect(void) {
    g_uid[0] = 0;
    char *body = jf_get("/Users", 1 << 20, NULL);   // a bare array
    if (body) {
        struct user_find u = { g_user, "" };
        json_items(body, 1, user_cb, &u);
        snprintf(g_uid, sizeof g_uid, "%s", u.id);
        free(body);
    }
    if (!g_uid[0]) { g_log("jellyfin: no users from %s (url or api_key wrong?)", g_base); return -1; }
    g_log("jellyfin: server %s, user %s", g_base, g_uid);
    return 0;
}

int jf_list_audio(int (*cb)(const jf_item *, void *), void *ud, int max) {
    char parent[64], q[256], path[1024], filt[512] = "";
    snprintf(parent, sizeof parent, "%s", g_parent);
    if (!parent[0] && g_playlist[0]) {
        urlenc(g_playlist, q, sizeof q);
        snprintf(path, sizeof path, "/Items?userId=%s&IncludeItemTypes=Playlist&Recursive=true&SearchTerm=%s&Limit=5", g_uid, q);
        char *b = jf_get(path, 1 << 20, NULL);
        if (b) { json_items(b, 0, first_cb, parent); free(b); }
        if (!parent[0]) { g_log("jellyfin: playlist \"%s\" not found", g_playlist); return -1; }
        g_log("jellyfin: playlist \"%s\" = %s", g_playlist, parent);
    }
    if (parent[0]) snprintf(filt, sizeof filt, "&ParentId=%s", parent);
    if (g_genre[0]) {
        urlenc(g_genre, q, sizeof q);
        size_t fl = strlen(filt);
        snprintf(filt + fl, sizeof filt - fl, "&Genres=%s", q);
    }
    int limit = g_limit <= 0 || g_limit > max ? max : g_limit;
    // playlists keep their own order; the library goes artist / album / track
    const char *sort = parent[0] ? "" : "&SortBy=AlbumArtist,Album,ParentIndexNumber,IndexNumber,SortName";
    const char *common = "&IncludeItemTypes=Audio&Recursive=true&EnableImages=false&EnableUserData=false&Fields=AlbumArtist";
    snprintf(path, sizeof path, "/Items?userId=%s%s%s%s&Limit=%d", g_uid, common, filt, sort, limit);
    char *b = jf_get(path, 16 << 20, NULL);
    if (!b) {   // servers before 10.9
        snprintf(path, sizeof path, "/Users/%s/Items?x=1%s%s%s&Limit=%d", g_uid, common, filt, sort, limit);
        b = jf_get(path, 16 << 20, NULL);
    }
    if (!b) return -1;
    int n = json_items(b, 0, cb, ud);
    free(b);
    return n;
}

void jf_audio_wav_url(const char *id, int rate, char *out, size_t n) {
    // static=false: always transcode, so the format is the same whatever the source file is
    snprintf(out, n, "%s/Audio/%s/stream.wav?static=false&container=wav&audioCodec=pcm_s16le"
                     "&audioSampleRate=%d&audioChannels=2&maxAudioChannels=2&deviceId=%s-ps5",
             g_base, id, rate, APP_NAME);
}
void jf_image_url(const char *id, int size, char *out, size_t n) {
    snprintf(out, n, "%s/Items/%s/Images/Primary?fillWidth=%d&fillHeight=%d&format=Jpg&quality=92", g_base, id, size, size);
}

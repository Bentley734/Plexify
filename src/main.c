// main.c - FruityFish: plays your Plex music on GTA VI's car radio (PS5 payload).
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// The player: the track list from the Plex server, the play order and queue, the control protocol (UDP 9112 and
// cmd.txt, see PROTOCOL.md) and the feed into the game's radio (radio/passthru.c). Plex transcodes to MP3; the console decodes
// and resamples it to 48 kHz stereo PCM without a companion service.
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>

#include "config.h"
#include "library.h"
#include "plex/plex.h"
#include "plex/plex_pcm.h"
#include "playback_state.h"
#include "radio/cover.h"
#include "radio/game.h"
#include "radio/passthru.h"

#define MAXQ  64                    // play queue
#define MAX_CATALOG_TRACKS ((INT_MAX - MAXQ) / 2)  // Up Next can include an album and the full play order
#define PKT   512                   // frames per push
#define HIGH  (RATE * 8 / 10)       // keep ~0.8 s queued for the radio

enum { C_NONE, C_NEXT, C_PREV, C_STOP, C_JUMP, C_GONE };   // C_JUMP: play g_override next; C_GONE: the game exited

// ---------------- log, notifications ----------------
static FILE *g_logf;
static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (double)t.tv_sec + t.tv_nsec / 1e9; }
static void L(const char *fmt, ...) {
    if (!g_logf) return;
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    fprintf(g_logf, "[%ld.%03ld] ", (long)t.tv_sec, t.tv_nsec / 1000000);
    va_list a;
    va_start(a, fmt);
    vfprintf(g_logf, fmt, a);
    va_end(a);
    fputc('\n', g_logf);
    fflush(g_logf);
}
struct notify_req { char pad[45]; char message[3075]; };   // the SDK hello_world sample's layout
int sceKernelSendNotificationRequest(int, struct notify_req *, size_t, int);
static void notify(const char *fmt, ...) {
    struct notify_req r;
    memset(&r, 0, sizeof r);
    va_list a;
    va_start(a, fmt);
    vsnprintf(r.message, sizeof r.message, fmt, a);
    va_end(a);
    sceKernelSendNotificationRequest(0, &r, sizeof r, 0);
    L("NOTE %s", r.message);
}

// ---------------- settings (radio.txt) ----------------
static int g_shuffle = 1, g_volume = 35, g_mode_car = 1, g_track_notify, g_station_mode = 1, g_attach_after = 60;
static void load_settings(void) {
    FILE *f = fopen(CFG_RADIO, "r");
    if (!f) {
        if ((f = fopen(CFG_RADIO, "w"))) {
            fputs("# " APP_NAME " settings. The server is set in plex.txt.\n"
                  "shuffle=1\n"
                  "# track_notify=1: a notification for every song\n"
                  "track_notify=0\n"
                  "# The Vault is the reserved Plex station; station=tuned is not supported in this build\n"
                  "station=vault\n", f);
            fclose(f);
        }
        return;
    }
    char l[128];
    while (fgets(l, sizeof l, f)) {   // also read: the old player's volume= / mode= (kept for "status"; no effect)
        if (!strncmp(l, "shuffle=", 8)) g_shuffle = atoi(l + 8) != 0;
        else if (!strncmp(l, "volume=", 7)) g_volume = atoi(l + 7);
        else if (!strncmp(l, "mode=", 5)) g_mode_car = strncmp(l + 5, "always", 6) != 0;
        else if (!strncmp(l, "track_notify=", 13)) g_track_notify = atoi(l + 13) != 0;
        else if (!strncmp(l, "attach_after=", 13)) g_attach_after = atoi(l + 13);
        else if (!strncmp(l, "station=", 8)) {
            const char *v = l + 8;
            while (*v == ' ' || *v == '\t') ++v;
            size_t n = strcspn(v, " \t\r\n#");
            g_station_mode = n == 5 && !memcmp(v, "vault", 5);
        }
    }
    fclose(f);
}
static void save_shuffle(void) {   // rewrites the shuffle= line, keeps the rest
    FILE *f = fopen(CFG_RADIO, "r");
    if (!f) return;
    static char buf[8192];
    size_t n = 0; char l[256]; int found = 0;
    while (fgets(l, sizeof l, f) && n + strlen(l) + 16 < sizeof buf) {
        if (!strncmp(l, "shuffle=", 8)) { n += (size_t)snprintf(buf + n, sizeof buf - n, "shuffle=%d\n", g_shuffle); found = 1; }
        else { memcpy(buf + n, l, strlen(l)); n += strlen(l); }
    }
    fclose(f);
    if (!found) n += (size_t)snprintf(buf + n, sizeof buf - n, "shuffle=%d\n", g_shuffle);
    if ((f = fopen(CFG_RADIO, "w"))) { fwrite(buf, 1, n, f); fclose(f); }
}

// ---------------- the library ----------------
static struct track *g_t;
static int g_nt;
static int g_server_ok;                 // the server answered
static struct library g_library;

struct load_ctx {
    struct track *t;
    int n, capacity, failed;
    int *order;                     // normal and album order, each n entries
};

static void free_tracks(struct track *tracks, int n) {
    for (int i = 0; i < n; i++) track_clear(&tracks[i]);
    free(tracks);
}

static int grow_tracks(struct load_ctx *c) {
    if (c->capacity >= MAX_CATALOG_TRACKS) return -1;
    size_t capacity = c->capacity ? (size_t)c->capacity + (size_t)c->capacity / 2 : 256;
    if (capacity > MAX_CATALOG_TRACKS) capacity = MAX_CATALOG_TRACKS;
    if (capacity > SIZE_MAX / sizeof *c->t) return -1;
    struct track *t = realloc(c->t, capacity * sizeof *t);
    if (!t) return -1;
    c->t = t;
    c->capacity = (int)capacity;
    return 0;
}

static int add_cb(const plex_item *it, void *ud) {
    struct load_ctx *c = ud;
    if ((c->n == c->capacity && grow_tracks(c)) || track_init(&c->t[c->n], it)) {
        c->failed = 1;
        return 1;
    }
    c->n++;
    return 0;
}
// Build the track list and its two orders before changing the active catalog.
static int load_library(struct load_ctx *c) {
    int r = plex_config_load(CFG_PLEX, L);
    if (r > 0 && !plex_connect() && plex_list_audio(add_cb, c, MAX_CATALOG_TRACKS) >= 0 &&
        !c->failed && c->n && (size_t)c->n <= SIZE_MAX / (2 * sizeof *c->order)) {
        c->order = malloc((size_t)c->n * 2 * sizeof *c->order);
        if (c->order) {
            struct track *exact = realloc(c->t, (size_t)c->n * sizeof *c->t);
            if (exact) { c->t = exact; c->capacity = c->n; }
            plex_config_accept();
            L("plex: %d tracks", c->n);
            return 0;
        }
        c->failed = 1;
    }
    if (c->failed) L("plex: insufficient memory for the selected catalog");
    free_tracks(c->t, c->n);
    *c = (struct load_ctx){0};
    plex_config_restore();
    return -1;
}

// ---------------- play order and queue ----------------
static int *g_ord, *g_album, g_pos; // g_ord owns the two play orders
static int g_q[MAXQ], g_nq, g_override = -1, g_cur;
static int g_album_count, g_album_pos; // ordered album, separate from the manual queue
static void end_album(void) { g_album_count = g_album_pos = 0; }
static int album_remaining(void) { return g_album_count ? g_album_count - g_album_pos - 1 : 0; }
static int take_track(void) {
    int i = g_override >= 0 ? g_override : g_album_count ? g_album[g_album_pos] : g_ord[g_pos];
    g_override = -1;
    return i;
}
static void advance_order(int command) {
    if (g_album_count) {
        if (command == C_PREV) {
            if (g_album_pos > 0) --g_album_pos;
            g_override = g_album[g_album_pos];
            return;
        }
        if (g_album_pos + 1 < g_album_count) { g_override = g_album[++g_album_pos]; return; }
        end_album();
    }
    if (command == C_PREV) { if (g_cur == g_ord[g_pos]) g_pos = (g_pos + g_nt - 1) % g_nt; }
    else if (g_nq) { g_override = g_q[0]; memmove(g_q, g_q + 1, (size_t)(g_nq - 1) * sizeof g_q[0]); --g_nq; }
    else if (g_nt) g_pos = (g_pos + 1) % g_nt;
}
static void set_order(int shuffle, int keep) {   // keep = track to stay at g_pos, -1 = none
    for (int k = 0; k < g_nt; k++) g_ord[k] = k;
    if (shuffle) {
        for (int k = g_nt - 1; k > 0; k--) { int j = rand() % (k + 1), x = g_ord[k]; g_ord[k] = g_ord[j]; g_ord[j] = x; }
        if (keep >= 0) for (int k = 0; k < g_nt; k++) if (g_ord[k] == keep) { g_ord[k] = g_ord[g_pos]; g_ord[g_pos] = keep; break; }
    } else if (keep >= 0) g_pos = keep;
}
static void toggle_shuffle(void) {
    g_shuffle = !g_shuffle;
    if (g_nt) set_order(g_shuffle, g_ord[g_pos]);
    save_shuffle();
    L("shuffle %s", g_shuffle ? "on (reshuffled)" : "off (library order)");
    if (g_track_notify) notify(g_shuffle ? "Shuffle on" : "Shuffle off");
}
// "reload": keep the playing track and queue matched by item ID. Replies and
// playback run on this thread. The open stream already copied the track ID.
static int reload_library(void) {
    struct load_ctx load = {0};
    if (load_library(&load)) { notify("%s: refresh failed (see radio.log)", APP_NAME); return -1; }
    struct track *nt = load.t;
    int n = load.n;
    int was_album = g_album_count != 0;
    int map_resume = g_nt && g_pos >= 0 && g_pos < g_nt ? g_ord[g_pos] : -1;
    int map_cur = -1;
    #define REMAP(i) do { int o_ = (i), r_ = -1; if (o_ >= 0 && o_ < g_nt) for (int k_ = 0; k_ < n; k_++) \
        if (!strcmp(nt[k_].item.id, g_t[o_].item.id)) { r_ = k_; break; } (i) = r_; } while (0)
    map_cur = g_cur; REMAP(map_cur);
    REMAP(map_resume);
    int q = 0;
    for (int k = 0; k < g_nq; k++) { int i = g_q[k]; REMAP(i); if (i >= 0) g_q[q++] = i; }
    g_nq = q;
    if (g_override >= 0) REMAP(g_override);
    #undef REMAP
    struct track *old = g_t;
    int was = g_nt;
    g_t = nt; g_nt = n; g_server_ok = 1;
    free(g_ord);
    g_ord = load.order;
    g_album = g_ord + g_nt;
    if (library_rebuild(&g_library, g_t, g_nt)) L("plex: some library groups could not be indexed");
    free_tracks(old, was);
    if (map_cur >= 0) g_cur = map_cur; else if (g_cur >= g_nt) g_cur = 0;
    if (g_pos >= g_nt) g_pos = 0;
    // The current stream keeps playing. A refreshed catalog ends the album
    // context, preserving its normal continuation anchor and manual queue by ID.
    end_album();
    set_order(g_shuffle, was_album ? map_resume : map_cur);
    L("reload: %d -> %d tracks, playing track %d", was, n, map_cur);
    notify("%s: %d tracks", APP_NAME, n);
    return 0;
}

// ---------------- player state ----------------
static long long g_outf;            // frames handed to the radio for this track
static long g_lastq;                // frames still queued at the last check
static int g_user_pause, g_paused, g_active, g_game_ok;
static char g_title[330];
static uint64_t g_station;
static double g_start;
static int g_played, g_errors;
static int g_cover_enabled, g_cover_pending;
static uint8_t g_cover_pixels[COVER_IMAGE_BYTES];

static void queue_cover(const struct track *track) {
    char primary[COVER_URL_CAP], fallback[COVER_URL_CAP];
    if (!g_cover_enabled) return;
    plex_image_url(track->item.id, 256, primary, sizeof primary);
    plex_image_url(track->item.album_id, 256, fallback, sizeof fallback);
    g_cover_pending = cover_request(primary, fallback, plex_headers()) ? -1 : 0;
}

static void update_cover(void) {
    if (!g_cover_enabled) return;
    int result = cover_take(g_cover_pixels);
    if (result) g_cover_pending = result;
    if (!g_active || !g_cover_pending) return;
    int applied = game_cover_set(g_cover_pending > 0 ? g_cover_pixels : NULL);
    if (applied < 0) {
        g_cover_enabled = 0;
        g_cover_pending = 0;
        L("cover: texture check failed; wheel art disabled for this session");
    } else if (applied || g_cover_pending < 0) {
        if (applied && g_cover_pending > 0) L("cover: track artwork applied to The Vault");
        g_cover_pending = 0;
    }
}

static void write_nowplaying(const char *s) {
    FILE *f = fopen(NOWPLAYING, "w");
    if (f) { fprintf(f, "%.30s", s); fclose(f); }
}
static void apply_pause(void) {
    int eff = g_user_pause;
    if (eff == g_paused) return;
    g_paused = eff;
    pt_pause(eff);                  // paused: the station's own audio plays
    L("%s", eff ? "paused" : "playing");
    if (!eff && g_title[0]) write_nowplaying(g_title);
}

// ---------------- control protocol (PROTOCOL.md) ----------------
static int g_ctl = -1;
static double g_cmd_t;

static int select_track(int i) {
    if (i < 0 || i >= g_nt) return C_NONE;
    for (int k = 0; k < g_album_count; ++k) if (g_album[k] == i) {
        g_album_pos = k; g_override = i;
        L("play album track %d (%d/%d)", i, k + 1, g_album_count);
        return C_JUMP;
    }
    end_album();
    for (int k = 0; k < g_nt; k++) if (g_ord[k] == i) { g_pos = k; break; }
    g_override = i;
    L("play track %d", i);
    return C_JUMP;
}
static int play_album(const char *args) {
    int n = library_album_tracks(&g_library, args, g_album, g_nt);
    if (n <= 0) return C_NONE;
    g_album_count = n; g_album_pos = 0; g_override = g_album[0];
    g_user_pause = 0;
    apply_pause();
    L("play album: %d ordered tracks; manual queue preserved (%d)", n, g_nq);
    return C_JUMP;
}
static void enqueue_track(int i) {
    if (i < 0 || i >= g_nt || g_nq == MAXQ) return;
    g_q[g_nq++] = i;
    notify("Queued: %.80s", g_t[i].label);
}
static int do_cmd(const char *c) {
    if (!strncmp(c, "mode", 4)) {   // accepted for compatibility: the radio plays only where the game's radio does
        const char *m = c + 4; while (*m == ' ') m++;
        g_mode_car = strncmp(m, "always", 6) != 0;
        L("mode %s (no effect)", g_mode_car ? "car" : "always");
        return C_NONE;
    }
    if (!strncmp(c, "shuffle", 7)) { toggle_shuffle(); return C_NONE; }
    if (!strncmp(c, "playq ", 6)) {
        int j = atoi(c + 6);
        if (j < 0 || j >= g_nq) return C_NONE;
        end_album();
        g_override = g_q[j];
        memmove(g_q, g_q + j + 1, (size_t)(g_nq - j - 1) * sizeof g_q[0]);
        g_nq -= j + 1;
        L("play queue entry %d: track %d", j, g_override);
        return C_JUMP;
    }
    if (!strncmp(c, "play ", 5)) return select_track(atoi(c + 5));
    if (!strncmp(c, "bplayalbum ", 11)) return play_album(c + 11);
    if (!strncmp(c, "bplay ", 6)) return select_track(library_pick(&g_library, c + 6));
    if (!strncmp(c, "enqueue ", 8)) { enqueue_track(atoi(c + 8)); return C_NONE; }
    if (!strncmp(c, "bqueue ", 7)) { enqueue_track(library_pick(&g_library, c + 7)); return C_NONE; }
    if (!strncmp(c, "reload", 6)) { reload_library(); return C_NONE; }
    if (!strncmp(c, "next", 4)) return C_NEXT;
    if (!strncmp(c, "prev", 4)) return C_PREV;
    if (!strncmp(c, "stop", 4)) return C_STOP;
    if (!strncmp(c, "pause", 5)) { g_user_pause = 1; apply_pause(); notify("%s paused", APP_NAME); }
    else if (!strncmp(c, "resume", 6)) { g_user_pause = 0; apply_pause(); notify("%s playing", APP_NAME); }
    else if (!strncmp(c, "vol", 3)) { g_volume = atoi(c + 3); L("volume %d (stored; the game's radio volume applies)", g_volume); }
    return C_NONE;
}

static const char *label_of(int i) { return i >= 0 && i < g_nt ? g_t[i].label : ""; }

static int list_reply(const char *c, char *a, size_t an) {
    if (c[0] == 'n') {              // np
        int el = (int)((g_outf - g_lastq) / RATE), tot = g_nt ? g_t[g_cur].item.secs : 0;
        if (el < 0) el = 0;
        if (tot > 0 && el > tot) el = tot;
        return snprintf(a, an, "%d %d %s %d/%d vol %d sh %d q %d %s", tot > 0 ? el : -1, tot > 0 ? tot : -1,
                        ff_playback_state(g_paused, g_active), g_nt ? g_cur + 1 : 0, g_nt, g_volume, g_shuffle, g_nq, g_title);
    }
    int up = c[0] == 'u', off = 0, n = 8;
    sscanf(c + (up ? 6 : 3), "%d %d", &off, &n);
    if (n > 12) n = 12;
    int album_left = up ? album_remaining() : 0;
    int total = up ? album_left + g_nq + (g_nt > 1 ? g_nt - 1 : 0) : g_nt;
    int m = snprintf(a, an, "%d", total);
    for (int k = off; k >= 0 && k < total && k - off < n; k++) {
        int rest = k - album_left, isq = up && rest >= 0 && rest < g_nq;
        int idx = up && k < album_left ? g_album[g_album_pos + 1 + k] :
                  isq ? g_q[rest] : up ? g_ord[(g_pos + 1 + rest - g_nq) % g_nt] : k;
        char t[64];
        snprintf(t, sizeof t, "%s", label_of(idx));
        m += snprintf(a + m, an - (size_t)m, "\n%c%d\t%s", isq ? 'q' : 'o', isq ? rest : idx, t);
        if ((size_t)m >= an - 1) { m = (int)an - 1; break; }
    }
    return m;
}

static int diag(char *d, size_t n) {
    return snprintf(d, n,
        "=== %s diag ===\n"
        "version: %s\n"
        "uptime: %.0fs\n"
        "state: %s\n"
        "track: %d/%d  \"%s\"\n"
        "library: %d tracks (server %s), shuffle=%d, queued %d\n"
        "game: pid %d, %s, station %s\n"
        "radio feed: %s, buffered %.2f s\n"
        "tracks played: %d\n"
        "errors: %d\n",
        APP_NAME, APP_VERSION, now_s() - g_start, ff_playback_state(g_paused, g_active),
        g_nt ? g_cur + 1 : 0, g_nt, g_title,
        g_nt, g_server_ok ? "ok" : "not reached", g_shuffle, g_nq,
        (int)game_pid(), g_game_ok ? "attached" : "waiting", g_station ? "The Vault" : "unbound",
        g_active ? "active" : "idle", pt_buffered() / (double)RATE,
        g_played, g_errors);
}

static int poll_cmd(void) {
    int r = C_NONE;
    if (!access(FB_STOP, F_OK)) { unlink(FB_STOP); L("stop: uninstalled from FruitBasket"); return C_STOP; }
    char c[128];
    struct sockaddr_in from;
    socklen_t fl = sizeof from;
    ssize_t n;
    while (r == C_NONE && g_ctl >= 0 &&
           (n = recvfrom(g_ctl, c, sizeof c - 1, MSG_DONTWAIT, (struct sockaddr *)&from, &fl)) > 0) {
        c[n] = 0;
        while (n && (c[n - 1] == '\n' || c[n - 1] == '\r')) c[--n] = 0;
        if (strncmp(c, "np", 2) && strncmp(c, "status", 6) && strncmp(c, "search ", 7))
            L("ctl: %s", c);   // omit frequent polls and private search text
        char a[1400];
        int m = -1;
        if (!strncmp(c, "status", 6))
            m = snprintf(a, sizeof a, "%s %d/%d vol %d mode %s %s", ff_playback_state(g_paused, g_active),
                         g_nt ? g_cur + 1 : 0, g_nt, g_volume, g_mode_car ? "car" : "always", g_title);
        else if (!strncmp(c, "np", 2) || !strncmp(c, "upnext", 6) || !strncmp(c, "lib", 3)) m = list_reply(c, a, sizeof a);
        else if (!strncmp(c, "browse ", 7)) m = library_reply(&g_library, c + 7, a, sizeof a);
        else if (!strncmp(c, "jump ", 5)) m = library_jump_reply(&g_library, c + 5, a, sizeof a);
        else if (!strncmp(c, "search ", 7)) m = library_search_reply(&g_library, c + 7, a, sizeof a);
        else if (!strncmp(c, "diag", 4)) m = diag(a, sizeof a);
        if (m >= 0) {
            if (m > (int)sizeof a - 1) m = (int)sizeof a - 1;
            sendto(g_ctl, a, (size_t)m, 0, (struct sockaddr *)&from, fl);
            fl = sizeof from;
            continue;
        }
        r = do_cmd(c);
        fl = sizeof from;
    }
    if (r != C_NONE || now_s() - g_cmd_t < 0.5) return r;
    g_cmd_t = now_s();
    FILE *f = fopen(CMD_FILE, "r");
    if (!f) return C_NONE;
    if (!fgets(c, sizeof c, f)) c[0] = 0;
    fclose(f);
    unlink(CMD_FILE);
    c[strcspn(c, "\r\n")] = 0;
    L("cmd.txt: %s", c);
    return do_cmd(c);
}

// ---------------- the game ----------------
static double g_feed_t, g_alive_t, g_wheel_t;
static int poll_game(void) {
    double t = now_s();
    if (g_game_ok && t - g_alive_t >= 5.0) {
        g_alive_t = t;
        if (!game_alive()) { L("game: the process is gone"); return C_GONE; }
    }
    if (t - g_feed_t >= 0.25) {
        g_feed_t = t;
        int a = pt_active();
        if (a != g_active) {
            g_active = a;
            L("radio feed %s", a ? "on (station playing)" : "off (station not streaming)");
            if (a && g_track_notify && g_title[0]) notify("\xe2\x99\xaa %s", g_title);
        }
        update_cover();
    }
    if (g_nt && t - g_wheel_t >= 0.035) {
        g_wheel_t = t;
        int skip = game_wheel_pad();
        if (skip == 1 || skip == -1) {
            L("wheel: %s", skip == 1 ? "R2 next" : "L2 previous");
            return skip == 1 ? C_NEXT : C_PREV;
        }
    }
    return C_NONE;
}

// commands and game while the queue is full or paused; returns a command, or C_NONE when there is room
static int wait_room(void) {
    for (;;) {
        int c = poll_cmd();
        if (!c) c = poll_game();
        if (c) return c;
        if (g_paused) { usleep(20000); continue; }
        g_lastq = pt_buffered();
        if (g_lastq < HIGH) return C_NONE;
        usleep(20000);
    }
}

static int play(int i) {
    struct track *t = &g_t[i];
    char why[160];
    snprintf(g_title, sizeof g_title, "%s", t->label);
    g_outf = 0; g_lastq = 0;
    plex_pcm *p = plex_pcm_open(t->item.id, RATE, why, sizeof why);
    if (!p) {
        g_errors++;
        L("track %d (%s): cannot open: %s", i, t->item.id, why);
        for (int k = 0; k < 10; k++) { int c = poll_cmd(); if (!c) c = poll_game(); if (c) return c; usleep(50000); }
        return C_NEXT;
    }
    int rate, ch;
    plex_pcm_format(p, &rate, &ch);
    g_played++;
    L("playing track %d %s (%d Hz, %d ch from the server, %d s)", i, t->item.id, rate, ch, t->item.secs);
    queue_cover(t);
    if (!g_paused) write_nowplaying(g_title);
    if (g_track_notify && pt_active()) notify("\xe2\x99\xaa %s", g_title);
    static int16_t buf[PKT * 2];
    int cmd = C_NONE;
    for (;;) {
        if ((cmd = wait_room())) break;
        long k = plex_pcm_read(p, buf, PKT);
        if (k < 0) { g_errors++; L("track %d: stream error", i); break; }
        if (k == 0) break;
        pt_push(buf, (int)k);
        g_outf += k;
    }
    plex_pcm_close(p);
    return cmd;
}

// nothing to play (no config, server down): commands only, "reload" tries again
static int idle(void) {
    for (;;) {
        int c = poll_cmd();
        if (!c) c = poll_game();
        if (c == C_STOP || c == C_GONE) return c;
        if (g_nt) return C_NONE;
        usleep(50000);
    }
}

void kwrap_enable(void);

int main(void) {
    kwrap_enable();
    { struct stat st; if (stat(DATA_DIR, &st) && !stat(OLD_DATA_DIR, &st)) rename(OLD_DATA_DIR, DATA_DIR); }   // (settings from before 0.1)
    mkdir(DATA_DIR, 0777);
    g_start = now_s();
    g_library.revision = (int)((uint64_t)(g_start * 1000.0) & 0x3fffffffu);

    // single instance: whoever holds 127.0.0.1:9118 is the radio
    int lock = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in la;
    memset(&la, 0, sizeof la);
    la.sin_family = AF_INET;
    la.sin_port = htons(LOCK_PORT);
    la.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (lock < 0 || bind(lock, (struct sockaddr *)&la, sizeof la)) { notify("%s: the radio is already running", APP_NAME); return 1; }

    g_logf = fopen(LOG_FILE, "w");
    L("%s %s", APP_NAME, APP_VERSION);
    L("%s on reserved The Vault; phone and native wheel track controls", APP_NAME);
    L("wheel artwork: guarded Vault texture only; native names and events");

    g_ctl = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in ca;
    memset(&ca, 0, sizeof ca);
    ca.sin_family = AF_INET;
    ca.sin_port = htons(CTL_PORT);
    ca.sin_addr.s_addr = htonl(INADDR_ANY);
    if (g_ctl < 0 || bind(g_ctl, (struct sockaddr *)&ca, sizeof ca)) {
        L("control port %d unavailable: refusing startup before game access", CTL_PORT);
        notify("%s: control port %d unavailable; radio was not started", APP_NAME, CTL_PORT);
        if (g_ctl >= 0) close(g_ctl);
        return 1;
    }

    load_settings();
    if (!g_station_mode) {
        L("unsupported station setting: set station=vault in radio.txt; refusing game access");
        notify("%s: set station=vault in /data/fruityfish/radio.txt; radio was not started", APP_NAME);
        return 1;
    }
    srand((unsigned)time(NULL));
    struct load_ctx load = {0};
    if (!load_library(&load)) {
        g_t = load.t; g_nt = load.n; g_server_ok = 1;
        g_ord = load.order;
        g_album = g_ord + g_nt;
        if (library_rebuild(&g_library, g_t, g_nt)) L("plex: some library groups could not be indexed");
    }
    else notify("%s: no tracks - set url and token in %s", APP_NAME, CFG_PLEX);
    set_order(g_shuffle, -1);

    // the game: wait for it, still taking commands (a "stop" lets a new copy take over)
    L("waiting for the game");
    for (;;) {
        int attached = game_attach(L);
        if (!attached) break;
        if (attached < -1) { notify("%s: unsupported or unreadable GTA content version; requires 01.002.001", APP_NAME); return 1; }
        for (int w = 0; w < 50; w++) { if (poll_cmd() == C_STOP) { L("stopped"); return 0; } usleep(100000); }
    }
    g_game_ok = 1;
    while (!game_radio_ready()) {
        for (int w = 0; w < 20; w++) { if (poll_cmd() == C_STOP) { L("stopped"); return 0; } usleep(100000); }
        if (!game_alive()) { L("game: gone before the radio was ready"); return 0; }
    }
    // nothing written to the game while it loads (2026-12-09: a console crash 4 s after attaching on the loading
    // screen): wait until it has run attach_after seconds (radio.txt; it loads into the world well before). A game
    // already running that long (FruityFish started mid-game) is attached at once.
    double age = game_age();
    if (age >= 0 && age < g_attach_after) {
        L("game: started %.0f s ago, attaching at %d s (attach_after)", age, g_attach_after);
        while ((age = game_age()) >= 0 && age < g_attach_after) {
            for (int w = 0; w < 10; w++) { if (poll_cmd() == C_STOP) { L("stopped"); return 0; } usleep(100000); }
            if (!game_alive()) { L("game: gone before attaching"); return 0; }
        }
    }
    g_station = game_station_setup();
    if (!g_station) {
        L("The Vault could not be uniquely identified: refusing PCM output; no other station will be used");
        notify("%s: The Vault is missing, ambiguous or unreadable; radio was not started", APP_NAME);
        return 1;
    }
    pt_only(g_station);
    notify("%s: Plex on The Vault \xc2\xb7 %d tracks; use phone controls", APP_NAME, g_nt);
    if (pt_start(game_pid(), L)) { notify("%s: the radio feed could not start", APP_NAME); return 1; }
    g_cover_enabled = cover_start() == 0;
    if (!g_cover_enabled) L("cover: worker unavailable; using stock wheel art");
    L("output: the game's radio, pid %d", (int)game_pid());

    int c = C_NONE;
    for (;;) {
        if (!g_nt && (c = idle())) break;
        int i = take_track();
        g_cur = i;
        c = play(i);
        if (c == C_STOP || c == C_GONE) break;
        if (c == C_NEXT || c == C_PREV || c == C_JUMP) pt_flush();
        if (c == C_JUMP) continue;
        advance_order(c);
    }
    pt_stop();
    pt_flush();
    if (c != C_GONE && g_cover_enabled) game_cover_set(NULL);
    cover_stop();
    if (c == C_GONE) { L("game exited: stopping"); return 0; }   // nothing to restore in a dead process
    pt_pause(1);
    notify("%s stopped", APP_NAME);
    L("stopped");
    return 0;
}

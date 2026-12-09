// main.c - FruityFish: plays your Jellyfin music on GTA VI's car radio (PS5 payload).
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
//
// The player: the track list from the Jellyfin server, the play order and queue, the control protocol (UDP 9112 and
// cmd.txt, see PROTOCOL.md) and the feed into the game's radio (radio/passthru.c). The server transcodes every
// track to 48 kHz stereo PCM, so nothing is decoded here.
#include <errno.h>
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
#include "jellyfin/jf.h"
#include "jellyfin/jf_pcm.h"
#include "radio/cover.h"
#include "radio/game.h"
#include "radio/passthru.h"

#define MAXT  4096                  // tracks
#define MAXQ  64                    // play queue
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
            fputs("# " APP_NAME " settings. The server is set in jellyfin.txt.\n"
                  "shuffle=1\n"
                  "# track_notify=1: a notification for every song\n"
                  "track_notify=0\n"
                  "# station=vault: " APP_NAME " is its own station on the wheel (The Vault's slot); tuned: plays over any station\n"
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
        else if (!strncmp(l, "station=", 8)) g_station_mode = strncmp(l + 8, "tuned", 5) != 0;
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
struct track { char id[40], album[40]; char *label; int secs; };   // label: "Artist - Title"
static struct track *g_t;
static int g_nt;
static int g_jf_ok;                 // the server answered

struct load_ctx { struct track *t; int n, max; };
static int add_cb(const jf_item *it, void *ud) {
    struct load_ctx *c = ud;
    if (c->n >= c->max) return 1;
    char label[330];
    if (it->artist[0]) snprintf(label, sizeof label, "%s - %s", it->artist, it->name);
    else snprintf(label, sizeof label, "%s", it->name[0] ? it->name : it->id);
    for (char *q = label; *q; q++) if (*q == '\n' || *q == '\r' || *q == '\t') *q = ' ';
    struct track *t = &c->t[c->n];
    snprintf(t->id, sizeof t->id, "%s", it->id);
    snprintf(t->album, sizeof t->album, "%s", it->album_id);
    t->label = strdup(label);
    t->secs = it->secs;
    if (t->label) c->n++;
    return 0;
}
// the track list from the server into out; returns the count, or -1 (not configured / failed)
static int load_library(struct track *out) {
    int r = jf_config_load(CFG_JELLYFIN, L);
    if (r <= 0) return -1;
    if (jf_connect()) return -1;
    struct load_ctx c = { out, 0, MAXT };
    if (jf_list_audio(add_cb, &c, MAXT) < 0) return -1;
    L("jellyfin: %d tracks", c.n);
    return c.n;
}

// ---------------- play order and queue ----------------
static int g_ord[MAXT], g_pos;      // g_ord[g_pos] = the track in order; shuffle off = library order
static int g_q[MAXQ], g_nq, g_override = -1, g_cur;
static void set_order(int shuffle, int keep) {   // keep = track to stay at g_pos, -1 = none
    for (int k = 0; k < g_nt; k++) g_ord[k] = k;
    if (shuffle) {
        for (int k = g_nt - 1; k > 0; k--) { int j = rand() % (k + 1), x = g_ord[k]; g_ord[k] = g_ord[j]; g_ord[j] = x; }
        if (keep >= 0) for (int k = 0; k < g_nt; k++) if (g_ord[k] == keep) { g_ord[k] = g_ord[g_pos]; g_ord[g_pos] = keep; break; }
    } else if (keep >= 0) g_pos = keep;
}
static void update_label(void);
static void toggle_shuffle(void) {
    g_shuffle = !g_shuffle;
    if (g_nt) set_order(g_shuffle, g_ord[g_pos]);
    save_shuffle();
    update_label();
    L("shuffle %s", g_shuffle ? "on (reshuffled)" : "off (library order)");
    if (g_track_notify) notify(g_shuffle ? "Shuffle on" : "Shuffle off");
}
// "reload": the library again; the playing track and the queue are kept (matched by item id). Old labels are
// leaked on purpose: a reply may be using one. Returns 0 ok.
static int reload_library(void) {
    struct track *nt = calloc(MAXT, sizeof *nt);
    if (!nt) return -1;
    int n = load_library(nt);
    if (n <= 0) { free(nt); notify("%s: refresh failed (see radio.log)", APP_NAME); return -1; }
    int map_cur = -1;
    #define REMAP(i) do { int o_ = (i), r_ = -1; if (o_ >= 0 && o_ < g_nt) for (int k_ = 0; k_ < n; k_++) \
        if (!strcmp(nt[k_].id, g_t[o_].id)) { r_ = k_; break; } (i) = r_; } while (0)
    map_cur = g_cur; REMAP(map_cur);
    int q = 0;
    for (int k = 0; k < g_nq; k++) { int i = g_q[k]; REMAP(i); if (i >= 0) g_q[q++] = i; }
    g_nq = q;
    if (g_override >= 0) REMAP(g_override);
    #undef REMAP
    struct track *old = g_t;
    int was = g_nt;
    g_t = nt; g_nt = n; g_jf_ok = 1;
    free(old);
    if (map_cur >= 0) g_cur = map_cur; else if (g_cur >= g_nt) g_cur = 0;
    if (g_pos >= g_nt) g_pos = 0;
    set_order(g_shuffle, map_cur);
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
static int g_cover;
static double g_start;
static int g_played, g_errors;

// The station's wheel label: APP_NAME / title / artist, an empty line, the controls with the game's button glyphs.
static void cut_utf8(char *d, size_t cap, const char *s, size_t n) {   // first n bytes of s (UTF-8 safe), '~' -> '-'
    if (n > cap - 1) n = cap - 1;
    if (n < strlen(s)) while (n && ((unsigned char)s[n] & 0xC0) == 0x80) n--;
    else n = strlen(s);
    for (size_t i = 0; i < n; i++) d[i] = s[i] == '~' ? '-' : s[i];
    d[n] = 0;
}
static void update_label(void) {
    if (!g_station) return;
    char ctl[112], art[192], tit[192], lbl[256];
    snprintf(ctl, sizeof ctl, "~n~~n~~INPUT_SCRIPT_LT~ ~INPUT_SCRIPT_RT~ Skip   ~INPUT_SCRIPT_LS~ Shuffle: %s",
             g_shuffle ? "On" : "Off");
    const char *sep = strstr(g_title, " - ");
    size_t room = 191 - strlen(APP_NAME "~n~~n~") - strlen(ctl), an = sep ? (size_t)(sep - g_title) : 0;
    const char *ti = sep ? sep + 3 : g_title;
    size_t tn = strlen(ti);
    if (tn + an > room) {                      // share the room: the artist gets at most half
        size_t ta = room - (an < room / 2 ? an : room / 2);
        if (ta > tn) ta = tn;
        if (an > room - ta) an = room - ta;
        tn = ta;
    }
    cut_utf8(tit, sizeof tit, ti, tn);
    cut_utf8(art, sizeof art, g_title, an);
    if (!g_title[0]) snprintf(lbl, sizeof lbl, "%s%s", APP_NAME, ctl);
    else if (art[0]) snprintf(lbl, sizeof lbl, "%s~n~%s~n~%s%s", APP_NAME, tit, art, ctl);
    else snprintf(lbl, sizeof lbl, "%s~n~%s%s", APP_NAME, tit, ctl);
    game_station_label(lbl);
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
        g_override = g_q[j];
        memmove(g_q, g_q + j + 1, (size_t)(g_nq - j - 1) * sizeof g_q[0]);
        g_nq -= j + 1;
        L("play queue entry %d: track %d", j, g_override);
        return C_JUMP;
    }
    if (!strncmp(c, "play ", 5)) {
        int i = atoi(c + 5);
        if (i < 0 || i >= g_nt) return C_NONE;
        for (int k = 0; k < g_nt; k++) if (g_ord[k] == i) { g_pos = k; break; }
        g_override = i;
        L("play track %d", i);
        return C_JUMP;
    }
    if (!strncmp(c, "enqueue ", 8)) {
        int i = atoi(c + 8);
        if (i >= 0 && i < g_nt && g_nq < MAXQ) { g_q[g_nq++] = i; notify("Queued: %.80s", g_t[i].label); }
        return C_NONE;
    }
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
        int el = (int)((g_outf - g_lastq) / RATE), tot = g_nt ? g_t[g_cur].secs : 0;
        if (el < 0) el = 0;
        if (tot > 0 && el > tot) el = tot;
        return snprintf(a, an, "%d %d %s %d/%d vol %d sh %d q %d %s", tot > 0 ? el : -1, tot > 0 ? tot : -1,
                        g_paused ? "paused" : "playing", g_nt ? g_cur + 1 : 0, g_nt, g_volume, g_shuffle, g_nq, g_title);
    }
    int up = c[0] == 'u', off = 0, n = 8;
    sscanf(c + (up ? 6 : 3), "%d %d", &off, &n);
    if (n > 12) n = 12;
    int total = up ? g_nq + (g_nt > 1 ? g_nt - 1 : 0) : g_nt;
    int m = snprintf(a, an, "%d", total);
    for (int k = off; k >= 0 && k < off + n && k < total; k++) {
        int isq = up && k < g_nq, idx = isq ? g_q[k] : up ? g_ord[(g_pos + 1 + (k - g_nq)) % g_nt] : k;
        char t[64];
        snprintf(t, sizeof t, "%s", label_of(idx));
        m += snprintf(a + m, an - (size_t)m, "\n%c%d\t%s", isq ? 'q' : 'o', isq ? k : idx, t);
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
        APP_NAME, APP_VERSION, now_s() - g_start, g_paused ? "paused" : "playing",
        g_nt ? g_cur + 1 : 0, g_nt, g_title,
        g_nt, g_jf_ok ? "ok" : "not reached", g_shuffle, g_nq,
        (int)game_pid(), g_game_ok ? "attached" : "waiting", g_station ? "The Vault" : "tuned",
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
        if (strncmp(c, "np", 2) && strncmp(c, "status", 6)) L("ctl: %s", c);   // np / status come every second
        char a[1400];
        int m = -1;
        if (!strncmp(c, "status", 6))
            m = snprintf(a, sizeof a, "%s %d/%d vol %d mode %s %s", g_paused ? "paused" : "playing",
                         g_nt ? g_cur + 1 : 0, g_nt, g_volume, g_mode_car ? "car" : "always", g_title);
        else if (!strncmp(c, "np", 2) || !strncmp(c, "upnext", 6) || !strncmp(c, "lib", 3)) m = list_reply(c, a, sizeof a);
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
static double g_pad_t, g_feed_t, g_alive_t;
static int poll_game(void) {
    double t = now_s();
    if (g_game_ok && t - g_alive_t >= 5.0) {
        g_alive_t = t;
        if (!game_alive()) { L("game: the process is gone"); return C_GONE; }
    }
    if (g_game_ok && g_station && t - g_pad_t >= 0.05) {
        g_pad_t = t;
        game_live_tick();
        int w = game_wheel_pad();
        if (w == 1) { L("wheel: R2, next"); return C_NEXT; }
        if (w == -1) { L("wheel: L2, previous"); return C_PREV; }
        if (w == 2) toggle_shuffle();
    }
    if (t - g_feed_t >= 0.25) {
        g_feed_t = t;
        int a = pt_active();
        if (a != g_active) {
            g_active = a;
            L("radio feed %s", a ? "on (station playing)" : "off (station not streaming)");
            if (a && g_track_notify && g_title[0]) notify("\xe2\x99\xaa %s", g_title);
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
    update_label();
    g_outf = 0; g_lastq = 0;
    jf_pcm *p = jf_pcm_open(t->id, RATE, why, sizeof why);
    if (!p) {
        g_errors++;
        L("track %d (%s): cannot open: %s", i, t->id, why);
        for (int k = 0; k < 10; k++) { int c = poll_cmd(); if (!c) c = poll_game(); if (c) return c; usleep(50000); }
        return C_NEXT;
    }
    int rate, ch;
    jf_pcm_format(p, &rate, &ch);
    g_played++;
    L("playing track %d %s (%d Hz, %d ch from the server, %d s)", i, t->id, rate, ch, t->secs);
    if (!g_paused) write_nowplaying(g_title);
    if (g_cover) cover_track(t->id, t->album);
    if (g_track_notify && pt_active()) notify("\xe2\x99\xaa %s", g_title);
    static int16_t buf[PKT * 2];
    int cmd = C_NONE;
    for (;;) {
        if ((cmd = wait_room())) break;
        long k = jf_pcm_read(p, buf, PKT);
        if (k < 0) { g_errors++; L("track %d: stream error", i); break; }
        if (k == 0) break;
        pt_push(buf, (int)k);
        g_outf += k;
    }
    jf_pcm_close(p);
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

    g_ctl = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in ca;
    memset(&ca, 0, sizeof ca);
    ca.sin_family = AF_INET;
    ca.sin_port = htons(CTL_PORT);
    ca.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(g_ctl, (struct sockaddr *)&ca, sizeof ca)) {
        ca.sin_port = htons(CTL_PORT_ALT);
        if (bind(g_ctl, (struct sockaddr *)&ca, sizeof ca)) { L("control ports %d / %d busy: cmd.txt only", CTL_PORT, CTL_PORT_ALT); close(g_ctl); g_ctl = -1; }
        else L("control port %d busy: using %d", CTL_PORT, CTL_PORT_ALT);
    }

    load_settings();
    srand((unsigned)time(NULL));
    g_t = calloc(MAXT, sizeof *g_t);
    if (!g_t) { L("out of memory"); return 1; }
    int n = load_library(g_t);
    if (n > 0) { g_nt = n; g_jf_ok = 1; }   // (the count goes in the radio wheel notification: this runs at the game's launch)
    else notify("%s: no tracks - set url and api_key in %s", APP_NAME, CFG_JELLYFIN);
    set_order(g_shuffle, -1);

    // the game: wait for it, still taking commands (a "stop" lets a new copy take over)
    L("waiting for the game");
    while (game_attach(L)) {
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
    if (g_station_mode) g_station = game_station_setup();
    if (g_station) {
        pt_only(g_station);         // before the feed starts, so no other station is ever fed
        if (cover_start(L) == 0) g_cover = 1;
        update_label();
        notify("%s is on the radio wheel \xc2\xb7 %d tracks", APP_NAME, g_nt);
    } else { L("output: over whichever station is tuned"); if (g_nt) notify("%s: %d tracks, over the tuned station", APP_NAME, g_nt); }
    if (pt_start(game_pid(), L)) { notify("%s: the radio feed could not start", APP_NAME); return 1; }
    L("output: the game's radio, pid %d", (int)game_pid());

    int c = C_NONE;
    for (;;) {
        if (!g_nt && (c = idle())) break;
        int i = g_override >= 0 ? g_override : g_ord[g_pos];
        g_override = -1;
        g_cur = i;
        c = play(i);
        if (c == C_STOP || c == C_GONE) break;
        if (c == C_NEXT || c == C_PREV || c == C_JUMP) pt_flush();
        if (c == C_JUMP) continue;
        if (c == C_PREV) { if (i == g_ord[g_pos]) g_pos = (g_pos + g_nt - 1) % g_nt; }
        else if (g_nq) { g_override = g_q[0]; memmove(g_q, g_q + 1, (size_t)(g_nq - 1) * sizeof g_q[0]); g_nq--; }
        else g_pos = (g_pos + 1) % g_nt;
    }
    pt_flush();
    if (c == C_GONE) { L("game exited: stopping"); return 0; }   // nothing to restore in a dead process
    pt_pause(1);
    if (g_cover) cover_stop();
    if (g_station) game_station_restore();
    notify("%s stopped", APP_NAME);
    L("stopped");
    return 0;
}

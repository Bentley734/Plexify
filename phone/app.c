// FruityFish - the radio payload's remote in the GTA VI phone (FruitBasket app, see docs/apps.md).
// Talks to the radio payload over UDP 127.0.0.1:9112: "np" (now playing), "upnext" / "lib" (lists), "play" /
// "playq" / "enqueue", "pause", "next", ... (src/player/radio.c).
// Values (bound in layout.py):  int 0 elapsed ms, int 1 length ms, int 2 bit 0 playing, bit 1 shuffle
//                               (bit 2: Triangle on the home screen opens us; off while <dir>/triangle-off exists)
//                               text 0 title, text 1 artist, text 2 the list of the page on screen
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "phone.h"
#include "app_gen.h"

#define ROWS 7          // layout.py ROWS
// a row is two lines: the title (text 2, white), then the artist (text 3, grey, a label under the first). The cuts keep
// a page under the 511 bytes of a text: 7 x (48 + 10 of line breaks) + the range line, 7 x (40 + 10)
#define TITLE_CHARS 24
#define TITLE_BYTES 48
#define ARTIST_CHARS 24
#define ARTIST_BYTES 40

static int g_us = -1;
static int radio_cmd(const char *cmd, char *reply, size_t rn) {
    if (g_us < 0) { g_us = socket(AF_INET, SOCK_DGRAM, 0); if (g_us < 0) return -1;
        struct timeval tv = {0, 300000}; setsockopt(g_us, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv); }
    struct sockaddr_in a; memset(&a, 0, sizeof a); a.sin_family = AF_INET; a.sin_port = htons(9112); a.sin_addr.s_addr = htonl(0x7f000001);
    if (reply) { char junk[64]; while (recv(g_us, junk, sizeof junk, MSG_DONTWAIT) > 0) {} }
    if (sendto(g_us, cmd, strlen(cmd), 0, (struct sockaddr *)&a, sizeof a) < 0) return -1;
    if (!reply) return 0;
    ssize_t n = recv(g_us, reply, rn - 1, 0); if (n <= 0) { reply[0] = 0; return -1; }
    reply[n] = 0; return 0;
}

// elapsed time between radio polls: elapsed = now - anchor while playing (re-anchored when the radio disagrees)
static int g_el = -1, g_tot = -1, g_playing; static double g_anchor, g_tnp, g_tlist;
static void track_time(int el, int tot, int playing, double t) {
    if (tot <= 0 || el < 0) { g_el = g_tot = -1; phone_int(0, 0); phone_int(1, 0); return; }
    double pred = t - g_anchor;
    if (!g_playing || !playing || g_tot != tot || pred < el - 1.2 || pred > el + 1.2) g_anchor = t - el - (playing ? 0.5 : 0);
    g_el = el; g_tot = tot;
}
static void clean(char *d, const char *s, size_t n) {   // copy without ~game text codes~
    size_t k = 0; for (; *s && k + 1 < n; s++) if (*s != '~') d[k++] = *s; d[k] = 0; }
static void split(const char *s, char *artist, char *title, size_t n) {   // "Artist - Title"
    const char *dash = strstr(s, " - ");
    if (dash) { char ar[160]; size_t an = (size_t)(dash - s); if (an > sizeof ar - 1) an = sizeof ar - 1; memcpy(ar, s, an); ar[an] = 0;
        clean(artist, ar, n); clean(title, dash + 3, n); }
    else { clean(title, s[0] ? s : "Nothing playing", n); artist[0] = 0; }
}

static int g_tri = 1;   // Triangle opens us (the switch on page 0)
static char g_tri_off[160];
static int g_widget = 1;   // the home screen widget (the card) shown; off while <dir>/widget-off exists
static char g_widget_off[160];
static void now_playing(double t) {
    char st[600] = {0}, title[160], artist[160], state[16] = {0};
    int el = -1, tot = -1, pos = 0, cur = 0, nt = 0, vol = 0, sh = 0, nq = 0;
    // np: "<elapsed s> <length s> <state> <cur>/<n> vol <v> sh <0|1> q <queued> <artist - title>"
    if (!radio_cmd("np", st, sizeof st) && st[0] && sscanf(st, "%d %d %15s %d/%d vol %d sh %d q %d %n", &el, &tot, state, &cur, &nt, &vol, &sh, &nq, &pos) >= 8 && pos) {}
    else if (!radio_cmd("status", st, sizeof st) && st[0]) {          // an older radio: "<state> <cur>/<n> vol <v> mode <m> <title>"
        char mode[16]; el = tot = -1; pos = 0;
        if (sscanf(st, "%15s %d/%d vol %d mode %15s %n", state, &cur, &nt, &vol, mode, &pos) < 5 || !pos) pos = (int)strlen(st);
    } else {
        phone_require(0, 0);   // no radio (for 3 s: the Needs screen)
        phone_text(0, "FruityFish"); phone_text(1, "The radio is not running");
        phone_int(0, 0); phone_int(1, 0); phone_int(2, g_tri << 2 | g_widget << 3); g_el = g_tot = -1; return;
    }
    phone_require(0, 1);
    split(st + pos, artist, title, sizeof title);
    if (!nt) { snprintf(title, sizeof title, "See Settings"); snprintf(artist, sizeof artist, "Coming soon: proper Jellyfin login with username and password"); }   // a fresh install / server not reached
    int playing = strcmp(state, "paused") != 0;
    track_time(el, tot, playing, t);
    g_playing = playing;
    phone_text(0, title); phone_text(1, artist); phone_int(2, playing | sh << 1 | g_tri << 2 | g_widget << 3);
}

// ---- the lists (pages 1 Up Next, 2 Library): ROWS rows of texts 2 + 3, rows map to radio entries ----
static int g_page, g_off[3], g_total;
static char g_kind[ROWS]; static int g_idx[ROWS];      // row i: 'q' queue entry / 'o' track (index), 0 = empty
static size_t prefix(const char *s, size_t chars, size_t bytes) {   // bytes of the longest prefix of whole UTF-8
    size_t k = 0, c = 0, best = 0;                                     // characters within both limits
    for (;; k++) {
        if (!s[k] || ((unsigned char)s[k] & 0xc0) != 0x80) { if (k > bytes || c > chars) break; best = k; if (!s[k]) break; c++; }
    }
    return best;
}
static void cut(char *d, const char *s, size_t chars, size_t bytes) {   // s within chars characters / bytes bytes, "..." when cut
    size_t k = prefix(s, chars, bytes);
    if (!s[k]) { memcpy(d, s, k + 1); return; }
    k = prefix(s, chars - 1, bytes - 3); while (k && s[k - 1] == ' ') k--;
    memcpy(d, s, k); memcpy(d + k, "\xe2\x80\xa6", 4);
}
static void row_for(char *ta, char *aa, const char *entry, int queued) {   // a row's title and artist, cut to fit
    char artist[160], title[160], t[200];
    split(entry, artist, title, sizeof title);
    snprintf(t, sizeof t, "%s%s", queued ? "\xe2\x99\xaa " : "", title);
    cut(ta, t, TITLE_CHARS, TITLE_BYTES); cut(aa, artist[0] ? artist : " ", ARTIST_CHARS, ARTIST_BYTES);
}
static void list_refresh(void) {   // text 2: titles (white), text 3: artists (grey); two labels over each other, a
    if (g_page != 1 && g_page != 2) return;   // blank line in each where the other has text (row i = lines 2i, 2i + 1)
    char cmd[32], r[1500], ti[512], ar[512]; size_t o = 0, q = 0;
    snprintf(cmd, sizeof cmd, "%s %d %d", g_page == 1 ? "upnext" : "lib", g_off[g_page], ROWS);
    memset(g_kind, 0, sizeof g_kind);
    if (radio_cmd(cmd, r, sizeof r) || !r[0]) { phone_text(2, "The radio is not running"); phone_text(3, " "); return; }
    g_total = atoi(r);
    char *p = strchr(r, '\n'); int i = 0;
    for (; p && i < ROWS; i++) {
        char *e = p + 1, *nl = strchr(e, '\n'); if (nl) *nl = 0;
        char *tab = strchr(e, '\t'), ta[TITLE_BYTES + 4] = " ", aa[ARTIST_BYTES + 4] = " ";
        if (tab && (e[0] == 'q' || e[0] == 'o')) { g_kind[i] = e[0]; g_idx[i] = atoi(e + 1); row_for(ta, aa, tab + 1, e[0] == 'q'); }
        o += (size_t)snprintf(ti + o, sizeof ti - o, "%s%s~n~ ", i ? "~n~" : "", ta);
        q += (size_t)snprintf(ar + q, sizeof ar - q, "%s ~n~%s", i ? "~n~" : "", aa);
        p = nl; if (o >= sizeof ti - 1 || q >= sizeof ar - 1) break;
    }
    if (!g_total && !i) { o = (size_t)snprintf(ti, sizeof ti, "%s~n~ ", g_page == 1 ? "Nothing up next" : "No tracks"); i = 1; }
    for (; i < ROWS && o < sizeof ti - 8; i++) o += (size_t)snprintf(ti + o, sizeof ti - o, "%s ~n~ ", i ? "~n~" : "");
    int a = g_off[g_page] + 1, b = g_off[g_page] + ROWS; if (b > g_total) b = g_total;
    if (g_total && o < sizeof ti - 24) snprintf(ti + o, sizeof ti - o, "~n~~n~%d\xe2\x80\x93%d of %d", a, b, g_total);
    phone_text(2, ti); phone_text(3, q ? ar : " ");
}
static void page_move(int by) {
    if (g_page != 1 && g_page != 2) return;
    int off = g_off[g_page] + by;
    if (off > g_total - 1) off = (g_total - 1) / ROWS * ROWS;
    if (off < 0) off = 0;
    g_off[g_page] = off; list_refresh();
}

void app_init(void) {
    snprintf(g_tri_off, sizeof g_tri_off, "%s/triangle-off", phone_dir());
    g_tri = access(g_tri_off, F_OK) != 0; phone_card_hotkey(g_tri);
    snprintf(g_widget_off, sizeof g_widget_off, "%s/widget-off", phone_dir());
    g_widget = access(g_widget_off, F_OK) != 0; phone_card_show(g_widget);
}
void app_tick(double t) {
    if (t - g_tnp > 1.0) { g_tnp = t; now_playing(t); }
    if (t - g_tlist > 3.0) { g_tlist = t; list_refresh(); }   // the queue moves on as tracks end
    if (g_el >= 0 && g_tot > 0) {      // progress (the meter's Value/Maximum and the m:ss labels bind these)
        double el = g_playing ? t - g_anchor : g_el; if (el < 0) el = 0; if (el > g_tot) el = g_tot;
        phone_int(0, (int32_t)(el * 1000)); phone_int(1, g_tot * 1000);
    }
}
void app_event(int ev) {
    char st[600] = {0}, c[32];
    if (PHONE_EV_IS_LEFT(ev)) ev &= ~PHONE_EV_LEFT;   // Left on a switch row flips it like Right / Cross
    if (ev >= PHONE_EV_PAGE(0) && ev < PHONE_EV_PAGE(8)) {          // a page came on screen: its list in text 2
        g_page = ev - PHONE_EV_PAGE(0); phone_log("page %d", g_page); list_refresh(); return;
    }
    switch (ev) {
    case EV_FF_PLAYPAUSE: case PHONE_EV_CARD_PLAYPAUSE: radio_cmd("status", st, sizeof st);
        radio_cmd(!strncmp(st, "paused", 6) ? "resume" : "pause", NULL, 0); phone_log("play/pause (was: %.60s)", st[0] ? st : "no reply"); break;
    case EV_FF_NEXT: case PHONE_EV_CARD_NEXT: radio_cmd("next", NULL, 0); break;
    case EV_FF_PREV: case PHONE_EV_CARD_PREV: radio_cmd("prev", NULL, 0); break;
    case EV_FF_SHUFFLE: radio_cmd("shuffle", NULL, 0); g_off[1] = 0; break;
    case EV_FF_TRIANGLE:
        g_tri = !g_tri; phone_card_hotkey(g_tri); phone_log("Triangle %s", g_tri ? "opens FruityFish" : "off");
        if (g_tri) unlink(g_tri_off); else { FILE *f = fopen(g_tri_off, "w"); if (f) fclose(f); }
        break;
    case EV_FF_WIDGET:
        g_widget = !g_widget; phone_card_show(g_widget); phone_log("home screen widget %s", g_widget ? "shown" : "hidden");
        if (g_widget) unlink(g_widget_off); else { FILE *f = fopen(g_widget_off, "w"); if (f) fclose(f); }
        break;
    case EV_FF_REFRESH: radio_cmd("reload", NULL, 0); phone_log("refresh: the radio reloads the library"); break;
    case EV_FF_PGPREV: page_move(-ROWS); return;
    case EV_FF_PGNEXT: page_move(ROWS); return;
    case EV_FF_PGBACK: page_move(-100); return;
    case EV_FF_PGFWD: page_move(100); return;
    default: {
        static const int row_ev[ROWS] = {EV_FF_ROW0, EV_FF_ROW1, EV_FF_ROW2, EV_FF_ROW3, EV_FF_ROW4, EV_FF_ROW5, EV_FF_ROW6};
        static const int add_ev[ROWS] = {EV_FF_ADD0, EV_FF_ADD1, EV_FF_ADD2, EV_FF_ADD3, EV_FF_ADD4, EV_FF_ADD5, EV_FF_ADD6};
        for (int i = 0; i < ROWS; i++) {
            if (ev == row_ev[i] && g_kind[i]) {        // play it (a queue entry: the ones before it go)
                snprintf(c, sizeof c, g_kind[i] == 'q' ? "playq %d" : "play %d", g_idx[i]); radio_cmd(c, NULL, 0);
                phone_log("%s", c); if (g_page == 1) g_off[1] = 0; break;
            }
            if (ev == add_ev[i] && g_kind[i] == 'o') { snprintf(c, sizeof c, "enqueue %d", g_idx[i]); radio_cmd(c, NULL, 0); phone_log("%s", c); break; }
        }
    } }
    g_tnp = 0; g_tlist = phone_now() - 2.7;   // now playing right away, the list a moment later (the radio switches tracks)
}

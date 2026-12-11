// Plexify - the radio payload's remote in the GTA VI phone (FruitBasket app, see docs/apps.md).
// Talks to the radio payload over UDP 127.0.0.1:9112 for playback, the queue and revision-checked library browsing.
// Values (bound in layout.py):  int 0 elapsed ms, int 1 length ms, int 2 bit 0 playing, bit 1 shuffle
//                               (bit 2: Triangle on the home screen opens us; off while <dir>/triangle-off exists)
//                               text 0 title, text 1 artist, text 2 the list of the page on screen
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "phone.h"
#include "app_gen.h"
#include "playback_view.h"

#define ROWS 7          // layout.py ROWS
// a row is two lines: the title (text 2, white), then the artist (text 3, grey, a label under the first). The cuts keep
// a page under the 511 bytes of a text: 7 x (48 + 10 of line breaks) + the range line, 7 x (40 + 10)
#define TITLE_CHARS 24
#define TITLE_BYTES 48
#define ARTIST_CHARS 24
#define ARTIST_BYTES 40

enum { NOW_PLAYING, UP_NEXT, LIBRARY, SEARCH, SEARCH_INPUT, SETTINGS };
enum { SONGS, ARTISTS, ALBUMS, GENRES };
enum { LIBRARY_JUMP = -48, ARTIST_ALBUMS = -16, ALL_SONGS = 16, GROUP_TRACKS = 32,
       ALBUM_PLAY = 64, SEARCH_GROUP = 16, KEYBOARD_FIRST = 128 };
enum { FETCH_STALE = 1, FETCH_NO_LETTER };
static const char *const library_kind[] = {"songs", "artists", "albums", "genres"};
static const char *const library_label[] = {"Songs", "Artists", "Albums", "Genres"};
static const char *const keyboard_keys[] = {"ABCDEFGHIJKLMN", "OPQRSTUVWXYZ", "0123456789'-&"};
static char g_query[97], g_draft[97];  // radio accepts up to 96 bytes
static int g_page, g_category = SONGS, g_library_depth, g_total, g_jump, g_keybank;
static char g_missing_letter;
static unsigned g_list_revision;
static struct library_level {
    int id, offset;
    unsigned revision;
    char kind;
    char name[TITLE_BYTES + 4];
} g_library[3];   // category, group, album under an artist

static int in_catalog(void) { return g_page == LIBRARY || g_page == SEARCH; }
static int in_track_list(void) { return g_page == UP_NEXT || in_catalog(); }
static int search_root(void) { return g_page == SEARCH && !g_library_depth; }
static struct library_level *library_current(void) { return &g_library[g_library_depth]; }

static int library_has_albums(void) {
    return g_library_depth && (g_page == SEARCH ? library_current()->kind == 'a' :
                               g_category == ARTISTS && g_library_depth == 1);
}

static int library_has_songs(void) {
    if (g_library_depth) return !library_has_albums();
    return g_page == LIBRARY && g_category == SONGS;
}

static int library_can_play_album(void) {
    return in_catalog() && g_library_depth && library_has_songs() &&
           (g_page == SEARCH || g_category == ALBUMS || g_category == ARTISTS) &&
           g_total > 0 && g_list_revision && g_list_revision == library_current()->revision;
}

static int radio_cmd(const char *cmd, char *reply, size_t rn) {
    struct sockaddr_in a = {0};
    a.sin_family = AF_INET;
    a.sin_port = htons(9112);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    // Give each reply a separate socket so a late reply cannot fill a subsequent list.
    int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return -1;
    struct timeval timeout = {0, 300000};
    if ((reply && setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout)) ||
        connect(s, (struct sockaddr *)&a, sizeof a) || send(s, cmd, strlen(cmd), 0) < 0) {
        close(s);
        return -1;
    }
    ssize_t n = reply ? recv(s, reply, rn - 1, 0) : 0;
    close(s);
    if (reply) {
        if (n <= 0) return -1;
        reply[n] = 0;
    }
    return 0;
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
static int g_radio_bits, g_radio_connected;
static void state_sync(void) {
    int view = 0;
    if (g_page == SEARCH_INPUT) view = KEYBOARD_FIRST + 16 * g_keybank;
    else if (g_page == LIBRARY) {
        if (g_jump) view = LIBRARY_JUMP;
        else if (g_library_depth) {
            view = library_has_songs() ? GROUP_TRACKS : ARTIST_ALBUMS;
            if (library_can_play_album()) view |= ALBUM_PLAY;
        } else if (g_category == SONGS) view = ALL_SONGS;
    } else if (g_page == SEARCH && g_library_depth) {
        view = SEARCH_GROUP;
        if (library_has_songs()) view |= GROUP_TRACKS;
        if (library_can_play_album()) view |= ALBUM_PLAY;
    }
    phone_int(2, g_radio_bits | g_tri << 2 | g_widget << 3 | view);
}
static void now_playing(double t) {
    char st[600] = {0}, title[160], artist[160], state[16] = {0};
    int el = -1, tot = -1, pos = 0, cur = 0, nt = 0, vol = 0, sh = 0, nq = 0;
    // np: "<elapsed s> <length s> <state> <cur>/<n> vol <v> sh <0|1> q <queued> <artist - title>"
    if (!radio_cmd("np", st, sizeof st) && st[0] && sscanf(st, "%d %d %15s %d/%d vol %d sh %d q %d %n", &el, &tot, state, &cur, &nt, &vol, &sh, &nq, &pos) >= 8 && pos) {}
    else if (!radio_cmd("status", st, sizeof st) && st[0]) {          // an older radio: "<state> <cur>/<n> vol <v> mode <m> <title>"
        char mode[16]; el = tot = -1; pos = 0;
        if (sscanf(st, "%15s %d/%d vol %d mode %15s %n", state, &cur, &nt, &vol, mode, &pos) < 5 || !pos) pos = (int)strlen(st);
    } else {
        g_radio_connected = 0;
        phone_require(0, 0);   // no radio (for 3 s: the Needs screen)
        phone_text(0, "Plexify"); phone_text(1, "The radio is not running");
        phone_text(4, "Waiting for Plexify radio");
        phone_int(0, 0); phone_int(1, 0); g_radio_bits = 0; state_sync(); g_el = g_tot = -1; return;
    }
    g_radio_connected = 1;
    phone_require(0, 1);
    split(st + pos, artist, title, sizeof title);
    if (!nt) { snprintf(title, sizeof title, "See Settings"); snprintf(artist, sizeof artist, "Check Plex settings in /data/fruityfish/plex.txt"); }   // a fresh install / server not reached
    int playing = ff_progress_running(state);
    track_time(el, tot, playing, t);
    g_playing = playing;
    phone_text(0, title); phone_text(1, artist); phone_text(4, ff_feed_message(state));
    g_radio_bits = ff_transport_armed(state) | sh << 1;
    state_sync();
}

// Up Next has its own cursor. Library group IDs and song indices belong to a single catalog revision.
static int g_queue_off;
static struct list_row {
    char kind;
    int id;
    char title[TITLE_BYTES + 4], subtitle[ARTIST_BYTES + 4];
} g_rows[ROWS];

static void library_root(void) {
    g_library_depth = 0;
    g_library[0].offset = 0;
    g_missing_letter = 0;
}

static int *list_offset(void) { return g_page == UP_NEXT ? &g_queue_off : &library_current()->offset; }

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
static void queue_row(struct list_row *row, const char *entry) {
    char artist[160], title[160], t[200];
    split(entry, artist, title, sizeof title);
    snprintf(t, sizeof t, "%s%s", row->kind == 'q' ? "\xe2\x99\xaa " : "", title);
    cut(row->title, t, TITLE_CHARS, TITLE_BYTES);
    cut(row->subtitle, artist, ARTIST_CHARS, ARTIST_BYTES);
}

static void clean_field(char *field) {
    char *out = field;
    for (; *field; field++) if (*field != '~' && (unsigned char)*field >= 32) *out++ = *field;
    *out = 0;
}

static int read_number(const char *s, char **end, unsigned limit, unsigned *out) {
    if (*s < '0' || *s > '9') return -1;
    errno = 0;
    unsigned long n = strtoul(s, end, 10);
    if (errno || n > limit) return -1;
    *out = (unsigned)n;
    return 0;
}

static int list_fetch(char jump) {
    char cmd[128], reply[1536];
    const struct library_level *level = library_current();
    if (jump) {
        snprintf(cmd, sizeof cmd, "jump %s %c %d", library_kind[g_category], jump, ROWS);
    } else if (search_root()) {
        if (!g_query[0]) return 0;
        snprintf(cmd, sizeof cmd, "search %d %d %s", level->offset, ROWS, g_query);
    } else if (in_catalog()) {
        const char *kind = library_kind[g_category];
        if (library_has_albums()) kind = "artistalbums";
        else if (g_library_depth && (g_page == SEARCH || g_category == ARTISTS)) kind = "albums";
        snprintf(cmd, sizeof cmd, "browse %s %d %d %d %u", kind, g_library_depth ? level->id : -1,
                 level->offset, ROWS, g_library_depth ? level->revision : 0u);
    } else {
        snprintf(cmd, sizeof cmd, "upnext %d %d", g_queue_off, ROWS);
    }
    if (radio_cmd(cmd, reply, sizeof reply) || !reply[0]) return -1;

    char *end = NULL;
    unsigned total = 0, revision = 0, start = 0;
    if (read_number(reply, &end, INT_MAX, &total)) return -2;
    if (in_catalog()) {
        if (*end != ' ' || read_number(end + 1, &end, UINT_MAX, &revision) || !revision) return -2;
        if (g_library_depth && level->revision != revision) return FETCH_STALE;
    }
    if (jump) {
        if (*end++ != ' ') return -2;
        if (end[0] == '-' && end[1] == '1' && (!end[2] || end[2] == '\n')) return FETCH_NO_LETTER;
        if (read_number(end, &end, INT_MAX, &start) || start >= total) return -2;
    }
    if (*end && *end != '\n') return -2;
    if (jump) *list_offset() = (int)start;
    g_total = (int)total;
    g_list_revision = revision;
    char *entry = *end ? end + 1 : NULL;
    for (int i = 0; entry && *entry && i < ROWS; i++) {
        char *next = strchr(entry, '\n');
        if (next) *next = 0;
        char kind = entry[0], *id_end = NULL;
        char expected = in_catalog() && !library_has_songs() ? 'g' : 'o';
        int mixed = search_root() && (kind == 'a' || kind == 'g' || kind == 'o');
        unsigned id = 0;
        if ((kind == expected || mixed || (g_page == UP_NEXT && kind == 'q')) &&
            !read_number(entry + 1, &id_end, INT_MAX, &id) && *id_end == '\t') {
            struct list_row *row = &g_rows[i];
            row->kind = kind;
            row->id = (int)id;
            if (in_catalog()) {
                char *title = id_end + 1, *subtitle = strchr(title, '\t');
                if (subtitle) { *subtitle++ = 0; clean_field(subtitle); }
                clean_field(title);
                cut(row->title, title, TITLE_CHARS, TITLE_BYTES);
                if (mixed) {
                    char detail[ARTIST_BYTES + 24];
                    const char *type = kind == 'a' ? "Artist" : kind == 'g' ? "Album" : "Song";
                    char short_text[ARTIST_BYTES + 4];
                    cut(short_text, subtitle ? subtitle : "", ARTIST_CHARS, ARTIST_BYTES);
                    snprintf(detail, sizeof detail, "%s%s%s", type, short_text[0] ? " \xc2\xb7 " : "", short_text);
                    cut(row->subtitle, detail, ARTIST_CHARS, ARTIST_BYTES);
                } else cut(row->subtitle, subtitle ? subtitle : "", ARTIST_CHARS, ARTIST_BYTES);
            } else {
                queue_row(row, id_end + 1);
            }
        }
        entry = next ? next + 1 : NULL;
    }
    return 0;
}

static void list_refresh_at(char jump) {
    if (!in_track_list() || g_jump) return;
    g_total = 0; g_list_revision = 0;
    memset(g_rows, 0, sizeof g_rows);
    int result = list_fetch(jump);
    if (result == FETCH_NO_LETTER) {
        g_missing_letter = jump;
        result = list_fetch(0);
    }
    if (result == FETCH_STALE) {
        library_root();
        result = list_fetch(0);
    }
    if (!result && *list_offset() >= g_total && *list_offset() != 0) {
        *list_offset() = g_total > 0 ? (g_total - 1) / ROWS * ROWS : 0;
        memset(g_rows, 0, sizeof g_rows);
        result = list_fetch(0);
        if (result == FETCH_STALE) { library_root(); result = list_fetch(0); }
    }
    if (result) {
        g_total = 0; g_list_revision = 0;
        memset(g_rows, 0, sizeof g_rows);
    }
    if (in_catalog()) {
        char heading[sizeof g_query + 24];
        if (library_has_albums()) snprintf(heading, sizeof heading, "Albums by %s", library_current()->name);
        else if (g_library_depth) snprintf(heading, sizeof heading, "%s", library_current()->name);
        else if (g_page == SEARCH && g_query[0]) snprintf(heading, sizeof heading, "Results for %s", g_query);
        else if (g_page == SEARCH) snprintf(heading, sizeof heading, "Search");
        else if (g_missing_letter) snprintf(heading, sizeof heading, "No %c entries in %s", g_missing_letter, library_label[g_category]);
        else snprintf(heading, sizeof heading, "%s", library_label[g_category]);
        phone_text(5, heading);
        state_sync();
    }
    if (result) {
        const char *msg = result == -1 && !g_radio_connected ? "Waiting for Plexify radio" :
                          g_page == SEARCH ? "Search unavailable. Check radio version." :
                          g_page == LIBRARY ? "Library unavailable. Check radio version." : "Up Next unavailable";
        phone_text(2, msg);
        phone_text(3, " ");
        return;
    }
    if (!g_total) {
        const char *empty = "No albums";
        if (g_page == UP_NEXT) empty = "Nothing up next";
        else if (search_root()) empty = g_query[0] ? "No results" : "Enter a search to see results";
        else if (library_has_songs()) empty = "No songs";
        else if (g_category == ARTISTS && !g_library_depth) empty = "No artists";
        else if (g_category == GENRES) empty = "No genres";
        phone_text(2, empty);
        phone_text(3, " ");
        return;
    }
    char titles[512], subtitles[512];
    size_t a = 0, b = 0;
    for (int i = 0; i < ROWS; i++) {
        const char *title = g_rows[i].title[0] ? g_rows[i].title : " ";
        const char *subtitle = g_rows[i].subtitle[0] ? g_rows[i].subtitle : " ";
        a += (size_t)snprintf(titles + a, sizeof titles - a, "%s%s~n~ ", i ? "~n~" : "", title);
        b += (size_t)snprintf(subtitles + b, sizeof subtitles - b, "%s ~n~%s", i ? "~n~" : "", subtitle);
    }
    int off = *list_offset(), last = g_total - off > ROWS ? off + ROWS : g_total;
    snprintf(titles + a, sizeof titles - a, "~n~~n~%d\xe2\x80\x93%d of %d", off + 1, last, g_total);
    phone_text(2, titles); phone_text(3, subtitles);
}

static void list_refresh(void) { list_refresh_at(0); }

static void page_move(int by) {
    if (!in_track_list() || !g_total) return;
    int *off = list_offset();
    int max_off = *off + (g_total - 1 - *off) / ROWS * ROWS;
    if (by > max_off - *off) *off = max_off;
    else if (by < -*off) *off = 0;
    else *off += by;
    g_missing_letter = 0;
    list_refresh();
}

static const int row_ev[ROWS] = {EV_FF_ROW0, EV_FF_ROW1, EV_FF_ROW2, EV_FF_ROW3, EV_FF_ROW4, EV_FF_ROW5, EV_FF_ROW6};
static const int add_ev[ROWS] = {EV_FF_ADD0, EV_FF_ADD1, EV_FF_ADD2, EV_FF_ADD3, EV_FF_ADD4, EV_FF_ADD5, EV_FF_ADD6};

static int key_position(int ev) {
    for (int i = 0; i < ROWS; i++) {
        if (ev == row_ev[i]) return i;
        if (ev == add_ev[i]) return ROWS + i;
    }
    return -1;
}

static void keyboard_text(void) {
    phone_text(5, g_draft[0] ? g_draft : "Enter artist, album, or song");
}

static void keyboard_event(int ev) {
    if (ev == EV_FF_PREV || ev == EV_FF_PLAYPAUSE || ev == EV_FF_NEXT) {
        g_keybank = ev == EV_FF_PREV ? 0 : ev == EV_FF_PLAYPAUSE ? 1 : 2;
        state_sync();
        return;
    }
    size_t used = strlen(g_draft);
    if (ev == EV_FF_REFRESH) g_draft[0] = 0;
    else if (ev == EV_FF_PGNEXT) {
        if (used) g_draft[used - 1] = 0;
    } else if (used + 1 < sizeof g_draft) {
        int key = key_position(ev);
        const char *keys = keyboard_keys[g_keybank];
        if (key >= 0 && (size_t)key < strlen(keys)) g_draft[used] = keys[key];
        else if (ev == EV_FF_PGPREV && used && g_draft[used - 1] != ' ') g_draft[used] = ' ';
        g_draft[used + 1] = 0;
    }
    keyboard_text();
}

static void jump_event(int ev) {
    static const char letters[] = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    static const int extra[] = {EV_FF_PREV, EV_FF_PLAYPAUSE, EV_FF_NEXT, EV_FF_SHUFFLE,
        EV_FF_PGPREV, EV_FF_PGNEXT, EV_FF_PGBACK, EV_FF_PGFWD, EV_FF_LIBRARY_BACK,
        EV_FF_REFRESH, EV_FF_PLAY_ALBUM, EV_FF_TRIANGLE, EV_FF_WIDGET};
    _Static_assert(2 * ROWS + sizeof extra / sizeof extra[0] == sizeof letters - 1, "letter events");
    if (ev == EV_FF_JUMP) {
        g_jump = 0;
        state_sync();
        return;
    }
    int key = key_position(ev);
    for (size_t i = 0; key == -1 && i < sizeof extra / sizeof extra[0]; i++)
        if (ev == extra[i]) key = 2 * ROWS + (int)i;
    if (key < 0) return;
    g_jump = 0;
    g_missing_letter = 0;
    list_refresh_at(letters[key]);
}

static void show_page(int page) {
    int previous = g_page;
    if (previous != page) {
        g_jump = 0;
        library_root();
        if (page == SEARCH_INPUT) {
            memcpy(g_draft, g_query, sizeof g_draft);
            g_keybank = 0;
        } else if (page == SEARCH && previous == SEARCH_INPUT) {
            size_t used = strlen(g_draft);
            while (used && g_draft[used - 1] == ' ') g_draft[--used] = 0;
            memcpy(g_query, g_draft, sizeof g_query);
        }
    }
    g_page = page;
    if (page == SEARCH_INPUT) keyboard_text();
    state_sync();
    list_refresh();
}

void app_init(void) {
    snprintf(g_tri_off, sizeof g_tri_off, "%s/triangle-off", phone_dir());
    g_tri = access(g_tri_off, F_OK) != 0; phone_card_hotkey(g_tri);
    snprintf(g_widget_off, sizeof g_widget_off, "%s/widget-off", phone_dir());
    g_widget = access(g_widget_off, F_OK) != 0; phone_card_show(g_widget);
    state_sync();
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
    char st[600] = {0}, c[64];
    if (PHONE_EV_IS_LEFT(ev)) ev &= ~PHONE_EV_LEFT;   // Left on a switch row flips it like Right / Cross
    if (ev >= PHONE_EV_PAGE(0) && ev < PHONE_EV_PAGE(8)) {
        show_page(ev - PHONE_EV_PAGE(0));
        return;
    }
    if (ev < APP_NEVENTS && g_page == SEARCH_INPUT) { keyboard_event(ev); return; }
    if (ev < APP_NEVENTS && g_jump) { jump_event(ev); return; }
    if (g_page == LIBRARY) {
        int category = -1;
        switch (ev) {
        case EV_FF_PREV: category = ARTISTS; break;
        case EV_FF_PLAYPAUSE: category = ALBUMS; break;
        case EV_FF_NEXT: category = GENRES; break;
        case EV_FF_SHUFFLE: category = SONGS; break;
        case EV_FF_JUMP:
            if (!g_library_depth) { g_jump = 1; state_sync(); }
            return;
        }
        if (category >= 0) {
            if (g_category != category || g_library_depth) {
                g_category = category;
                library_root();
                list_refresh();
            }
            return;
        }
    }
    if (g_page != NOW_PLAYING && (ev == EV_FF_PLAYPAUSE || ev == EV_FF_NEXT || ev == EV_FF_PREV || ev == EV_FF_SHUFFLE)) return;
    switch (ev) {
    case EV_FF_PLAYPAUSE: case PHONE_EV_CARD_PLAYPAUSE: radio_cmd("status", st, sizeof st);
        radio_cmd(!strncmp(st, "paused", 6) ? "resume" : "pause", NULL, 0); phone_log("play/pause (was: %.60s)", st[0] ? st : "no reply"); break;
    case EV_FF_NEXT: case PHONE_EV_CARD_NEXT: radio_cmd("next", NULL, 0); break;
    case EV_FF_PREV: case PHONE_EV_CARD_PREV: radio_cmd("prev", NULL, 0); break;
    case EV_FF_SHUFFLE: radio_cmd("shuffle", NULL, 0); g_queue_off = 0; break;
    case EV_FF_TRIANGLE:
        if (g_page != SETTINGS) return;
        g_tri = !g_tri; phone_card_hotkey(g_tri); phone_log("Triangle %s", g_tri ? "opens Plexify" : "off");
        if (g_tri) unlink(g_tri_off); else { FILE *f = fopen(g_tri_off, "w"); if (f) fclose(f); }
        break;
    case EV_FF_WIDGET:
        if (g_page != SETTINGS) return;
        g_widget = !g_widget; phone_card_show(g_widget); phone_log("home screen widget %s", g_widget ? "shown" : "hidden");
        if (g_widget) unlink(g_widget_off); else { FILE *f = fopen(g_widget_off, "w"); if (f) fclose(f); }
        break;
    case EV_FF_REFRESH:
        if (g_page != LIBRARY) return;
        radio_cmd("reload", NULL, 0);
        library_root(); g_queue_off = 0; g_total = 0; g_list_revision = 0;
        memset(g_rows, 0, sizeof g_rows);
        phone_text(2, "Refreshing library");
        phone_text(3, " ");
        phone_text(5, library_label[g_category]);
        state_sync();
        phone_log("refresh: the radio reloads the library");
        break;
    case EV_FF_LIBRARY_BACK:
        if (in_catalog() && g_library_depth) { --g_library_depth; list_refresh(); }
        return;
    case EV_FF_PLAY_ALBUM:
        if (!library_can_play_album()) return;
        snprintf(c, sizeof c, "bplayalbum %u %d", g_list_revision, library_current()->id);
        radio_cmd(c, NULL, 0);
        phone_log("%s", c);
        break;
    case EV_FF_PGPREV: page_move(-ROWS); return;
    case EV_FF_PGNEXT: page_move(ROWS); return;
    case EV_FF_PGBACK: page_move(-100); return;
    case EV_FF_PGFWD: page_move(100); return;
    default: {
        if (!in_track_list()) return;
        for (int i = 0; i < ROWS; i++) {
            const struct list_row *row = &g_rows[i];
            int can_open = in_catalog() && (!g_library_depth || library_has_albums());
            if (can_open && ev == row_ev[i] && (row->kind == 'g' || row->kind == 'a') && g_list_revision) {
                g_missing_letter = 0;
                ++g_library_depth;
                struct library_level *level = library_current();
                *level = (struct library_level){ .id = row->id, .revision = g_list_revision, .kind = row->kind };
                snprintf(level->name, sizeof level->name, "%s", row->title[0] ? row->title : "Library");
                list_refresh();
                return;
            }
            if (in_catalog() && row->kind == 'o' && g_list_revision &&
                (ev == row_ev[i] || ev == add_ev[i])) {
                snprintf(c, sizeof c, ev == row_ev[i] ? "bplay %u %d" : "bqueue %u %d", g_list_revision, row->id);
                radio_cmd(c, NULL, 0);
                phone_log("%s", c);
                break;
            }
            if (g_page == UP_NEXT && ev == row_ev[i] && row->kind) {
                snprintf(c, sizeof c, row->kind == 'q' ? "playq %d" : "play %d", row->id);
                radio_cmd(c, NULL, 0);
                phone_log("%s", c);
                g_queue_off = 0;
                break;
            }
        }
    } }
    g_tnp = 0; g_tlist = phone_now() - 2.7;   // now playing right away, the list a moment later (the radio switches tracks)
}

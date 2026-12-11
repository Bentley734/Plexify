// Native Plex Media Server client. GPL-3.0-or-later; see LICENSE.
#pragma once
#include <stddef.h>

typedef void (*plex_log_fn)(const char *fmt, ...);
#define PLEX_MAX_GENRES 16
#define PLEX_GENRE_NAME 80
typedef struct {
    char id[40];          // Plex ratingKey, decimal
    char album_id[40];    // parentRatingKey, decimal
    char name[160];
    char artist[160];
    char album_name[160]; // parentTitle
    char album_artist[160]; // grandparentTitle; artist retains the track/display override
    int track_number;     // index, zero when missing/invalid; capped at INT_MAX
    int disc_number;      // parentIndex, zero when missing/invalid; capped at INT_MAX
    int album_year;       // parentYear, then optional album year; 1..9999 or zero
    int genre_count;
    char genres[PLEX_MAX_GENRES][PLEX_GENRE_NAME]; // actual Genre.tag values, track first then album fallback
    int secs;            // duration in milliseconds / 1000
} plex_item;

// 1 configured, 0 missing/incomplete (a template is written if missing), -1 invalid.
int plex_config_load(const char *path, plex_log_fn log);
int plex_connect(void);
// Lists only music tracks; preserves playlist order and duplicates. cb nonzero stops.
// Returns items passed to cb, or -1 on any failed/incomplete page.
// Storage grows with encountered albums, independent of max. Optional metadata is
// cached for up to 65536 distinct albums; allocation failure never drops audio.
int plex_list_audio(int (*cb)(const plex_item *, void *), void *ud, int max);
// Only the player accesses this configuration. Artwork jobs hold copies of
// their URLs and headers while the player can load, accept, or restore config.
void plex_config_accept(void);
void plex_config_restore(void);
const char *plex_base(void);
// Contains the private token. Never log this string.
const char *plex_headers(void);
// URLs never contain credentials. Invalid IDs / insufficient output space => "".
void plex_audio_url(const char *id, int rate, char *out, size_t n);
void plex_image_url(const char *id, int size, char *out, size_t n);

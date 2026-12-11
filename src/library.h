#pragma once
#include <stddef.h>
#include "plex/plex.h"

struct track_metadata {
    const char *id, *album_id, *name, *artist, *album_name, *album_artist;
    const char *const *genres;
    int track_number, disc_number, album_year, genre_count, secs;
};

struct track {
    struct track_metadata item;
    char *label;                       // legacy protocol: Artist - Title
    void *storage;                     // owns the metadata strings, genre array and label
};

// Initialize an unused track. On failure the destination is untouched.
int track_init(struct track *track, const plex_item *item);
// Free an initialized or zeroed track. Safe to call again.
void track_clear(struct track *track);

struct library_entry;
struct library_hit;
struct library_section {
    struct library_entry *entries;
    int *starts;
    int groups;
};

#define LIBRARY_SEARCH_BYTES 96

struct library {
    const struct track *tracks;
    int count, revision;
    struct library_section sections[4];
    int *artist_album_ids, *artist_album_starts;
    struct library_hit *search_hits;
    int search_count;
    char search_query[LIBRARY_SEARCH_BYTES + 1];
};

// Rebuild once per successful refresh; the catalog borrows the track array.
// Songs remain available if allocation for a grouping fails.
int library_rebuild(struct library *lib, const struct track *tracks, int count);
void library_clear(struct library *lib);
int library_reply(const struct library *lib, const char *query, char *out, size_t size);
int library_jump_reply(const struct library *lib, const char *query, char *out, size_t size);
int library_search_reply(struct library *lib, const char *query, char *out, size_t size);
int library_pick(const struct library *lib, const char *args);
// Resolve a revision and album ID, then copy the full disc/track sequence.
int library_album_tracks(const struct library *lib, const char *args, int *tracks, int capacity);

// jf.h - a small client for a Jellyfin server: config, auth, users, item lists, stream and image URLs.
// Knows nothing about the game or the radio, so a later video player can use it too.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once
#include <stddef.h>
#include <stdint.h>

typedef void (*jf_log_fn)(const char *fmt, ...);

typedef struct {
    char id[40];          // item id (32 hex digits)
    char album_id[40];    // AlbumId, "" if none
    char name[160];       // Name
    char artist[160];     // AlbumArtist, else Artists[0]
    int  secs;            // RunTimeTicks / 10^7, 0 = unknown
} jf_item;

// Reads the config file (writes a commented template if it is missing).
// 1: configured, 0: not configured (url or api_key empty), -1: unreadable / bad url.
int jf_config_load(const char *path, jf_log_fn log);
// Finds the user (config user=, else the first one). 0 ok, -1 failed.
int jf_connect(void);
// Lists the audio items the config selects (playlist= / parent_id= / genre=, limit=), calling cb for each.
// cb returns nonzero to stop. Returns the number of items passed to cb, -1 on error.
int jf_list_audio(int (*cb)(const jf_item *it, void *ud), void *ud, int max);

const char *jf_base(void);          // "http://host:8096", no trailing slash
const char *jf_headers(void);       // the Authorization header lines (contain the api key: never log them)
// URLs carry no credentials (auth goes in jf_headers), so they are safe to log.
// PCM: 16-bit little-endian WAV, transcoded by the server to `rate` Hz and 2 channels.
void jf_audio_wav_url(const char *id, int rate, char *out, size_t n);
void jf_image_url(const char *id, int size, char *out, size_t n);

// GET base+path into memory (NUL-terminated, caller frees). NULL on failure (logged).
char *jf_get(const char *path, size_t max, size_t *len);

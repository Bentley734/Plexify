// Native Plex MP3 stream decoder. Output matches the game's stereo PCM ring.
// GPL-3.0-or-later; the bundled dr_mp3 decoder has its own license.
#pragma once
#include <stdint.h>

typedef struct plex_pcm plex_pcm;
plex_pcm *plex_pcm_open(const char *id, int rate, char *why, int wn);
// Up to frames stereo int16 frames, resampled to the requested output rate.
// Returns frames read, zero at EOF, or -1 on a network/decode failure.
long plex_pcm_read(plex_pcm *p, int16_t *out, long frames);
void plex_pcm_format(plex_pcm *p, int *rate, int *channels);
void plex_pcm_close(plex_pcm *p);

#ifndef PASSTHRU_H
#define PASSTHRU_H
#include <stdint.h>
#include <sys/types.h>
// Radio passthrough: play our PCM through GTA VI's own radio stream (GTA6-FM-jellyfin docs/radio-passthrough.md).
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
int  pt_start(pid_t pid, void (*log)(const char *fmt, ...));   // requires a nonzero pt_only binding first
void pt_stop(void);                                           // control thread: stop and join before teardown
void pt_push(const int16_t *pcm, int frames);                  // 48 kHz stereo; caller keeps pt_buffered() < cap
long pt_buffered(void);                                        // frames queued
void pt_flush(void);                                           // drop queued audio (skip track)
void pt_pause(int on);                                         // paused: the station's own audio plays
int  pt_active(void);                                          // 1 while a target station stream is being fed
void pt_only(uint64_t station);                                // explicit station binding; 0 revokes all PCM writes
#endif

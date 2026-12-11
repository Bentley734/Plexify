// FruityFish game discovery, station setup and read-only wheel controls.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once
#include <stdint.h>
#include <sys/types.h>

typedef void (*game_log_fn)(const char *fmt, ...);
int game_attach(game_log_fn log); // 0 ok, -1 not running, -2 unsupported/unreadable content version
pid_t game_pid(void);
int game_alive(void);
double game_age(void); // seconds since the game started (-1 unknown)
int game_radio_ready(void);
// Unhide exactly one matching native The Vault entry. Returns its pointer, or 0
// if the full bounded list is unreadable, changes, or has zero/multiple matches.
// The only station writes clear the hidden flag and mark the radio list dirty.
uint64_t game_station_setup(void);
// Read-only native-wheel controls: one R2 next=1 / L2 previous=-1 per press,
// only after fresh focus on the unique native Vault and neutral triggers.
// Unknown/old focus or two-trigger transitions return 0. No L3 binding.
int game_wheel_pad(void);
// Main thread only; caller keeps the 256x256 swizzled BC7 input stable during the call.
// 1 applied/already identical; 0 texture absent/not ready (NULL: nothing owned);
// -1 artwork disabled for this game session after uncertainty/failure. NULL
// conditionally restores the original only while all pixels still match ours.
// A successful restore may be followed by another cover on the same allocation.
#define GAME_COVER_BYTES 65536u
int game_cover_set(const uint8_t *swizzled_bc7);

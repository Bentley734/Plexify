// FruityFish - build-wide names, paths and ports. Every user-visible name comes from APP_NAME.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once

#ifndef APP_NAME
#define APP_NAME "Plexify"             // the Makefile passes -DAPP_NAME from its APP_NAME variable
#endif
#define APP_VERSION "0.1.12-plex"

// Console paths. FruitBasket installs the ELF to /data/fruitbasket/apps/fruityfish_radio/. The data folder was
// /data/gta6-fm before 0.1 (the radio this payload replaces): moved here at start (OLD_DATA_DIR).
#define DATA_DIR      "/data/fruityfish"
#define OLD_DATA_DIR  "/data/gta6-fm"
#define CFG_RADIO     DATA_DIR "/radio.txt"      // shuffle=, track_notify=, ...
#define CFG_PLEX      DATA_DIR "/plex.txt"       // url=, token=, section_id=, playlist=, playlist_id=, limit=
#define LOG_FILE      DATA_DIR "/radio.log"
#define NOWPLAYING    DATA_DIR "/nowplaying.txt"
#define CMD_FILE      DATA_DIR "/cmd.txt"        // one command, read and deleted every 0.5 s
#define FB_STOP       "/data/fruitbasket/apps/fruityfish_radio/stop"   // FruitBasket's uninstall: stop cleanly (as "stop")

// UDP ports (see PROTOCOL.md)
#define CTL_PORT      9112                       // control, 0.0.0.0
#define LOCK_PORT     9118                       // single-instance lock, 127.0.0.1

// Audio: what the game's radio decoder ring holds (docs: 48 kHz, int16, interleaved stereo)
#define RATE          48000

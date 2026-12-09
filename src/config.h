// FruityFish - build-wide names, paths and ports. Every user-visible name comes from APP_NAME.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
#pragma once

#ifndef APP_NAME
#define APP_NAME "FruityFish"          // the Makefile passes -DAPP_NAME from its APP_NAME variable
#endif
#define APP_VERSION "0.1"

// Console paths. Kept identical to the radio this payload replaces (GTA6-FM-jellyfin), so the jfm phone app
// and existing configs keep working. FruitBasket itself installs the ELF to /data/fruitbasket/apps/jfm_radio/.
#define DATA_DIR      "/data/gta6-fm"
#define CFG_RADIO     DATA_DIR "/radio.txt"      // shuffle=, track_notify=, ...
#define CFG_JELLYFIN  DATA_DIR "/jellyfin.txt"   // url=, api_key=, user=, playlist=, parent_id=, genre=, limit=
#define LOG_FILE      DATA_DIR "/radio.log"
#define NOWPLAYING    DATA_DIR "/nowplaying.txt"
#define CMD_FILE      DATA_DIR "/cmd.txt"        // one command, read and deleted every 0.5 s
#define ICON_BACKUP   DATA_DIR "/vault_icon.bin" // the game's own wheel icon (64 KB BC7), restored on stop
#define LABEL_STATE   DATA_DIR "/label.txt"      // pid, text object, its own string pointer (restore after a crash)

// UDP ports (see PROTOCOL.md)
#define CTL_PORT      9112                       // control, 0.0.0.0
#define CTL_PORT_ALT  9122                       // control fallback when 9112 is taken
#define LOCK_PORT     9118                       // single-instance lock, 127.0.0.1

// Audio: what the game's radio decoder ring holds (docs: 48 kHz, int16, interleaved stereo)
#define RATE          48000

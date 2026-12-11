// GPL-3.0-or-later. Transport remains armed while waiting; progress advances only with the radio feed.
#pragma once
#include <string.h>
static int ff_progress_running(const char *state) { return !strcmp(state, "playing"); }
static int ff_transport_armed(const char *state) { return strcmp(state, "paused") != 0; }
static const char *ff_feed_message(const char *state) {
    return !strcmp(state, "waiting") ? "Waiting for car radio - select The Vault on the wheel" :
           !strcmp(state, "paused") ? "Paused" : "Playing through car radio";
}

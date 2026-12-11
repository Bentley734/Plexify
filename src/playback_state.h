// GPL-3.0-or-later. Waiting keeps the selected track queued without pretending it is playing.
#pragma once
static const char *ff_playback_state(int paused, int active) {
    return paused ? "paused" : active ? "playing" : "waiting";
}

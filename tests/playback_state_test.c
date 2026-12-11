#include <assert.h>
#include <stdio.h>
#include "../src/playback_state.h"
#include "../phone/playback_view.h"
int main(void) {
    const char *state = ff_playback_state(0, 0);
    assert(!strcmp(state,"waiting") && !ff_progress_running(state) && ff_transport_armed(state));
    assert(strstr(ff_feed_message(state),"select The Vault"));
    state=ff_playback_state(0,1);
    assert(ff_progress_running(state) && ff_transport_armed(state));
    state=ff_playback_state(1,1);
    assert(!ff_progress_running(state) && !ff_transport_armed(state));
    state=ff_playback_state(1,0);
    assert(!strcmp(state,"paused") && !ff_progress_running(state) && !ff_transport_armed(state));
    puts("Playback states: idle radio waits without advancing progress; playing and paused preserve transport controls");
    return 0;
}

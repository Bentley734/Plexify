#include <assert.h>
#include <stdio.h>
#include "../src/radio/build_guard.h"
int main(void) {
    assert(radio_version_matches("{\"contentVersion\":\"01.002.001\"}"));
    assert(radio_version_matches("{\"contentVersion\" \t: \n\"01.002.001\"}"));
    assert(!radio_version_matches(NULL));
    assert(!radio_version_matches("{}"));
    assert(!radio_version_matches("{\"contentVersion\":\"01.002.002\"}"));
    assert(!radio_version_matches("{\"contentVersion\":\"01.002.0010\"}"));
    assert(!radio_version_matches("{\"contentVersion\":null}"));
    assert(!radio_version_matches("{\"contentVersion\" \"01.002.001\"}"));
    assert(!radio_version_matches("{\"contentVersion\":\"01.002.001"));
    assert(!radio_version_matches("{\"contentVersion\":\"01.002.001\"junk}"));
    puts("Build guard: supported metadata accepted; missing, malformed and other versions refused");
    return 0;
}

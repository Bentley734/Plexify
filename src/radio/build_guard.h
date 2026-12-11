// FruityFish's fixed game addresses require this exact content version.
// GPL-3.0-or-later.
#pragma once
#include <ctype.h>
#include <string.h>
#define RADIO_GAME_VERSION "01.002.001"
static int radio_version_matches(const char *json) {
    const char *p = json ? strstr(json, "\"contentVersion\"") : NULL;
    if (!p) return 0;
    p += strlen("\"contentVersion\"");
    while (isspace((unsigned char)*p)) ++p;
    if (*p++ != ':') return 0;
    while (isspace((unsigned char)*p)) ++p;
    if (strncmp(p, "\"" RADIO_GAME_VERSION "\"", sizeof(RADIO_GAME_VERSION) + 1)) return 0;
    p += sizeof(RADIO_GAME_VERSION) + 1;
    while (isspace((unsigned char)*p)) ++p;
    return *p == ',' || *p == '}';
}

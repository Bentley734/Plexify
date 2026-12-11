#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/library.h"

static void track_storage_test(void) {
    plex_item source = {
        .id = "id", .name = "A\tB\nC\rD", .artist = "A\rB", .track_number = 8,
        .disc_number = 2, .album_year = 2005, .secs = 821,
        .genre_count = 2, .genres = { "A", "B" },
    };
    struct track track;
    assert(sizeof track < sizeof source / 3);
    assert(!track_init(&track, &source));
    memset(&source, 0, sizeof source);
    assert(!strcmp(track.item.id, "id") && !strcmp(track.item.album_id, ""));
    assert(!strcmp(track.item.name, "A\tB\nC\rD") && !strcmp(track.item.artist, "A\rB"));
    assert(!strcmp(track.item.album_name, "") && !strcmp(track.item.album_artist, ""));
    assert(track.item.track_number == 8 && track.item.disc_number == 2 && track.item.album_year == 2005);
    assert(track.item.genre_count == 2 && track.item.secs == 821);
    assert(!strcmp(track.item.genres[0], "A") && !strcmp(track.item.genres[1], "B"));
    assert(!strcmp(track.label, "A B - A B C D"));
    struct track moved = track;
    track = (struct track){0};
    assert(!strcmp(moved.item.genres[1], "B") && !strcmp(moved.label, "A B - A B C D"));
    track_clear(&moved);
    track_clear(&moved);
    assert(!moved.label && !moved.storage && !moved.item.genre_count);
    source = (plex_item){ .id = "fallback", .genre_count = PLEX_MAX_GENRES + 1 };
    assert(!track_init(&track, &source));
    assert(!strcmp(track.label, "fallback") && !track.item.genre_count && !track.item.genres);
    track_clear(&track);
}

static void jump_and_search_test(void) {
    const plex_item items[] = {
        { .id = "5", .name = "Zero", .artist = "Zen", .album_name = "Soil" },
        { .id = "4", .name = "\xc3\x89" "lan Bleu", .artist = "Beyonc\xc3\xa9", .album_name = "Caf\xc3\xa9 Society",
                        .genre_count = 1, .genres = { "\xc3\x89lectro" } },
        { .id = "3", .name = "2112", .artist = "Rush", .album_name = "2112", .genre_count = 1, .genres = { "Rock" } },
        { .id = "2", .name = "Echo", .artist = "Sand", .album_name = "Other" },
        { .id = "1", .name = "A Run", .artist = "Amina", .album_name = "Close", .genre_count = 1, .genres = { "Hip-Hop" } },
    };
    struct track tracks[5] = {0};
    for (int i = 0; i < 5; i++) assert(!track_init(&tracks[i], &items[i]));
    struct library lib = {0};
    char response[1400];
    assert(!library_rebuild(&lib, tracks, 5));
    library_reply(&lib, "songs -1 0 7 0", response, sizeof response);
    assert(!strcmp(response, "5 1\no2\t2112\tRush\no4\tA Run\tAmina\no3\tEcho\tSand\no1\t\xc3\x89lan Bleu\tBeyonc\xc3\xa9\no0\tZero\tZen"));
    library_jump_reply(&lib, "songs # 1", response, sizeof response);
    assert(!strcmp(response, "5 1 0\no2\t2112\tRush"));
    library_jump_reply(&lib, "songs E 2", response, sizeof response);
    assert(!strcmp(response, "5 1 2\no3\tEcho\tSand\no1\t\xc3\x89lan Bleu\tBeyonc\xc3\xa9"));
    library_jump_reply(&lib, "songs Y 7", response, sizeof response);
    assert(!strcmp(response, "5 1 -1"));
    library_jump_reply(&lib, "artists B 1", response, sizeof response);
    assert(!strcmp(response, "5 1 1\ng1\tBeyonc\xc3\xa9\t"));
    library_jump_reply(&lib, "albums C 1", response, sizeof response);
    assert(!strcmp(response, "5 1 1\ng1\tCaf\xc3\xa9 Society\tBeyonc\xc3\xa9"));
    library_jump_reply(&lib, "genres E 1", response, sizeof response);
    assert(!strcmp(response, "3 1 0\ng0\t\xc3\x89lectro\t"));
    library_jump_reply(&lib, "artistalbums C 1", response, sizeof response);
    assert(!strcmp(response, "0 1 -1"));
    library_jump_reply(&lib, "songs A", response, sizeof response);
    assert(!strcmp(response, "0 1 -1"));

    library_search_reply(&lib, "0 2 BEYONCE", response, sizeof response);
    assert(!strcmp(response, "3 1\na1\tBeyonc\xc3\xa9\t\ng1\tCaf\xc3\xa9 Society\tBeyonc\xc3\xa9"));
    library_search_reply(&lib, "2 7 beyonce\xcc\x81", response, sizeof response);
    assert(!strcmp(response, "3 1\no1\t\xc3\x89lan Bleu\tBeyonc\xc3\xa9"));
    library_search_reply(&lib, "0 7 LAN   CAFE   beYONce  ", response, sizeof response);
    assert(!strcmp(response, "1 1\no1\t\xc3\x89lan Bleu\tBeyonc\xc3\xa9"));
    library_search_reply(&lib, "0 7 CAFE", response, sizeof response);
    assert(!strcmp(response, "2 1\ng1\tCaf\xc3\xa9 Society\tBeyonc\xc3\xa9\no1\t\xc3\x89lan Bleu\tBeyonc\xc3\xa9"));
    library_search_reply(&lib, "0 7    ", response, sizeof response);
    assert(!strcmp(response, "0 1"));
    library_search_reply(&lib, "0 7 CAFE", response, 7);
    assert(!strcmp(response, "2 1"));
    assert(!library_rebuild(&lib, tracks, 1));
    library_search_reply(&lib, "0 7 CAFE", response, sizeof response);
    assert(!strcmp(response, "0 2"));
    assert(library_pick(&lib, "1 1") == -1);
    library_clear(&lib);
    for (int i = 0; i < 5; i++) track_clear(&tracks[i]);
}

static void large_search_test(void) {
    enum { COUNT = 19000 };
    struct track *tracks = calloc(COUNT, sizeof *tracks);
    assert(tracks);
    for (int i = 0; i < COUNT; i++) {
        plex_item item = { .album_name = "Large Album", .artist = "One Artist" };
        snprintf(item.id, sizeof item.id, "%d", i);
        snprintf(item.name, sizeof item.name, "Title %05d", COUNT - i);
        assert(!track_init(&tracks[i], &item));
    }
    struct library lib = {0};
    char response[1400];
    assert(!library_rebuild(&lib, tracks, COUNT));
    library_search_reply(&lib, "0 7 TITLE 19000", response, sizeof response);
    assert(!strcmp(response, "1 1\no0\tTitle 19000\tOne Artist"));
    library_search_reply(&lib, "18999 7 TITLE", response, sizeof response);
    assert(!strcmp(response, "19000 1\no0\tTitle 19000\tOne Artist"));
    library_search_reply(&lib, "18998 7 title", response, sizeof response);
    assert(!strcmp(response, "19000 1\no1\tTitle 18999\tOne Artist\no0\tTitle 19000\tOne Artist"));
    library_jump_reply(&lib, "songs T 1", response, sizeof response);
    assert(!strcmp(response, "19000 1 0\no18999\tTitle 00001\tOne Artist"));
    library_clear(&lib);
    for (int i = 0; i < COUNT; i++) track_clear(&tracks[i]);
    free(tracks);
}

int main(void) {
    track_storage_test();
    jump_and_search_test();
    large_search_test();
    const plex_item items[] = {
        { .id = "101", .name = "Song A", .artist = "Beta", .album_id = "40",
                    .album_name = "Same Title", .album_artist = "Various Artists",
                    .genre_count = 3, .genres = {"Rock", "rock", "Soul"} },
        { .id = "102", .name = "Song B", .artist = "alpha", .album_id = "50",
                    .album_name = "Same Title", .genre_count = 1, .genres = {"SOUL"} },
        { .id = "103", .name = "Song - C\t~\n", .artist = "Alpha", .album_id = "40",
                    .album_name = "Same Title", .album_artist = "Various Artists" },
        { .id = "104", .name = "Song D", .album_name = "Standalone" },
    };
    struct track tracks[4] = {0};
    for (int i = 0; i < 4; i++) assert(!track_init(&tracks[i], &items[i]));
    struct library lib = {0};
    char response[1400];
    assert(!library_rebuild(&lib, tracks, 4));
    library_reply(&lib, "artists -1 0 2 0", response, sizeof response);
    assert(!strcmp(response, "3 1\ng0\talpha\t\ng1\tBeta\t"));
    library_reply(&lib, "albums -1 0 7 0", response, sizeof response);
    assert(!strcmp(response, "3 1\ng0\tSame Title\tVarious Artists\ng1\tSame Title\talpha\ng2\tStandalone\t"));
    library_reply(&lib, "artistalbums 0 0 7 1", response, sizeof response);
    assert(!strcmp(response, "2 1\ng0\tSame Title\tVarious Artists\ng1\tSame Title\talpha"));
    library_reply(&lib, "artistalbums 1 0 7 1", response, sizeof response);
    assert(!strcmp(response, "1 1\ng0\tSame Title\tVarious Artists"));
    library_reply(&lib, "artistalbums 0 1 1 1", response, sizeof response);
    assert(!strcmp(response, "2 1\ng1\tSame Title\talpha"));
    library_reply(&lib, "genres -1 0 7 0", response, sizeof response);
    assert(!strcmp(response, "2 1\ng0\tRock\t\ng1\tSoul\t"));
    library_reply(&lib, "genres 0 0 7 1", response, sizeof response);
    assert(!strcmp(response, "1 1\no0\tSong A\tBeta"));
    library_reply(&lib, "genres 1 1 1 1", response, sizeof response);
    assert(!strcmp(response, "2 1\no1\tSong B\talpha"));
    library_reply(&lib, "albums 0 1 1 1", response, sizeof response);
    assert(!strcmp(response, "2 1\no2\tSong - C   \tAlpha"));
    library_reply(&lib, "songs -1 2 1 0", response, sizeof response);
    assert(!strcmp(response, "4 1\no1\tSong B\talpha"));
    library_reply(&lib, "songs -1 2147483647 7 0", response, sizeof response);
    assert(!strcmp(response, "4 1"));
    library_reply(&lib, "genres -1 999999999999999999999999 1 0", response, sizeof response);
    assert(!strcmp(response, "0 1"));
    assert(library_pick(&lib, "1 2") == 2);
    assert(library_pick(&lib, "1 2 abc") == -1 && library_pick(&lib, "1 4") == -1);
    assert(!library_rebuild(&lib, tracks + 2, 2));
    assert(library_pick(&lib, "1 1") == -1 && library_pick(&lib, "2 1") == 1);
    library_reply(&lib, "albums 0 0 7 1", response, sizeof response);
    assert(!strcmp(response, "0 2"));
    library_reply(&lib, "genres -1 0 7 0", response, sizeof response);
    assert(!strcmp(response, "0 2"));
    library_reply(&lib, "artistalbums 0 0 7 1", response, sizeof response);
    assert(!strcmp(response, "0 2"));
    int ordered[4] = { -1, -1, -1, -1 };
    assert(library_album_tracks(&lib, "1 0", ordered, 4) < 0 && ordered[0] == -1);

    const plex_item album_items[] = {
        { .id = "1", .name = "Last Disc", .artist = "Artist", .album_id = "20", .album_name = "Release",
                    .track_number = 1, .disc_number = 2, .album_year = 2004 },
        { .id = "2", .name = "Second", .artist = "Artist", .album_id = "20", .album_name = "Release",
                    .track_number = 2 },
        { .id = "3", .name = "First", .artist = "Artist", .album_id = "20", .album_name = "Release",
                    .track_number = 1, .disc_number = 1, .album_year = 2004 },
        { .id = "4", .name = "Bonus", .artist = "Artist", .album_id = "20", .album_name = "Release" },
    };
    struct track album[4] = {0};
    for (int i = 0; i < 4; i++) assert(!track_init(&album[i], &album_items[i]));
    assert(!library_rebuild(&lib, album, 4));
    library_reply(&lib, "artistalbums 0 0 7 3", response, sizeof response);
    assert(!strcmp(response, "1 3\ng0\tRelease\t2004 - Artist"));
    library_reply(&lib, "albums 0 0 7 3", response, sizeof response);
    assert(!strcmp(response, "4 3\no2\t01  First\tArtist\no1\t02  Second\tArtist\no3\tBonus\tArtist\no0\t2.01  Last Disc\tArtist"));
    assert(library_album_tracks(&lib, "3 0", ordered, 3) < 0 && ordered[0] == -1);
    lib.count = 3;   // The third output index is now invalid. Output must remain untouched.
    assert(library_album_tracks(&lib, "3 0", ordered, 4) < 0);
    for (int i = 0; i < 4; i++) assert(ordered[i] == -1);
    lib.count = 4;
    assert(library_album_tracks(&lib, "3 0", ordered, 4) == 4);
    assert(ordered[0] == 2 && ordered[1] == 1 && ordered[2] == 3 && ordered[3] == 0);
    library_clear(&lib);
    for (int i = 0; i < 4; i++) { track_clear(&tracks[i]); track_clear(&album[i]); }
    assert(library_pick(&lib, "2 0") == -1);
    puts("library sections, A-Z jump, search over 19000 tracks, track mapping and revision tests passed");
}

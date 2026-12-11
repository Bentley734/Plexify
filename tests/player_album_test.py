"""Compile the production player's album/queue/control functions with host mocks.

Usage: python tests/player_album_test.py --cc clang
No console, files, HTTP, or audio playback is performed by the C test.
"""
import argparse
from pathlib import Path
import subprocess

parser = argparse.ArgumentParser()
parser.add_argument('--cc', default='clang')
args = parser.parse_args()
root = Path(__file__).resolve().parents[1]
source = (root / 'src/main.c').read_text(encoding='utf-8')
library_source = (root / 'src/library.c').read_text(encoding='utf-8')


def function(name, code=source):
    token = code.index(name + '(')
    start = code.rfind('\n', 0, token) + 1
    brace = code.index('{', token)
    depth = 1
    end = brace + 1
    while depth:
        depth += (code[end] == '{') - (code[end] == '}')
        end += 1
    return code[start:end] + '\n'


enum_start = source.index('enum { C_NONE')
enum_end = source.index(';', enum_start) + 1
state_start = source.index('static int *g_ord')
state_end = source.index('static void set_order(', state_start)
load_start = source.index('struct load_ctx {')
load_end = source.index(';', source.index('}', load_start)) + 1
harness = r'''
#include <assert.h>
#include <limits.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "config.h"
#include "library.h"
#include "playback_state.h"
#define MAXQ 64
static struct track *g_t;
static int g_nt, g_server_ok;
static struct library g_library;
static int g_shuffle, g_volume = 35, g_mode_car = 1, g_track_notify, g_user_pause, g_paused, g_active;
static long long g_outf;
static long g_lastq;
static char g_title[330];
static int returned_album = 80, invalid_album, load_mode;
static void L(const char *fmt, ...) { (void)fmt; }
static void notify(const char *fmt, ...) { (void)fmt; }
static void save_shuffle(void) {}
static void apply_pause(void) { g_paused = g_user_pause; }
int library_album_tracks(const struct library *lib, const char *args, int *tracks, int capacity) {
    int revision = -1, album = -1; char extra;
    if (sscanf(args, "%d %d %c", &revision, &album, &extra) != 2 || revision != lib->revision || album != 4 || returned_album > capacity || invalid_album) return -1;
    for (int k = 0; k < returned_album; ++k) tracks[k] = returned_album == lib->count ? k : 20 + k;
    return returned_album;
}
int library_pick(const struct library *lib, const char *args) { (void)lib; return atoi(args); }
int library_rebuild(struct library *lib, const struct track *tracks, int count) {
    lib->tracks = tracks; lib->count = count; ++lib->revision; return 0;
}
'''
for name in ('field_length', 'store_field', 'track_init', 'track_clear'):
    harness += function(name, library_source)
harness += function('free_tracks')
harness += source[load_start:load_end] + '\n'
harness += r'''
static void fill_track(struct track *t, int id) {
    plex_item item = {0};
    snprintf(item.id, sizeof item.id, "id%d", id);
    snprintf(item.name, sizeof item.name, "track%03d", id);
    assert(!track_init(t, &item));
}
static int load_library(struct load_ctx *out) {
    if (load_mode < 0) return -1;
    *out = (struct load_ctx){0};
    out->t = calloc(120, sizeof *out->t);
    out->order = malloc(240 * sizeof *out->order);
    assert(out->t && out->order);
    for (int i = 0; i < 120; ++i) fill_track(&out->t[i], 119 - i);
    out->n = out->capacity = 120;
    return 0;
}
'''
harness += source[enum_start:enum_end] + '\n'
harness += source[state_start:state_end]
for name in ('set_order', 'toggle_shuffle', 'reload_library', 'select_track', 'play_album',
             'enqueue_track', 'do_cmd', 'label_of', 'list_reply'):
    harness += function(name)
harness += r'''
static void cleanup(void) {
    if (g_t) { for (int i = 0; i < g_nt; ++i) track_clear(&g_t[i]); free(g_t); }
    free(g_ord); g_ord = g_album = NULL; g_t = NULL;
}
static void setup(int count) {
    cleanup(); g_nt = count; g_t = calloc((size_t)count, sizeof *g_t); assert(g_t);
    g_ord = malloc((size_t)count * 2 * sizeof *g_ord); assert(g_ord); g_album = g_ord + count;
    for (int i = 0; i < count; ++i) fill_track(&g_t[i], i);
    g_pos = 7; g_cur = 7; g_override = -1; g_shuffle = g_user_pause = g_paused = 0;
    g_q[0] = 100; g_q[1] = 101; g_nq = 2; end_album(); set_order(0, -1);
    g_library.tracks = g_t; g_library.count = count; g_library.revision = 7;
    returned_album = 80; invalid_album = 0; load_mode = 0;
}
static int take(void) { return g_cur = take_track(); }
static void complete_album(void) {
    setup(120); assert(do_cmd("bplayalbum 7 4") == C_JUMP && g_album_count == 80 && g_nq == 2);
    for (int i = 20; i < 100; ++i) {
        assert(take() == i && g_pos == 7 && g_nq == 2);
        advance_order(i & 1 ? C_NEXT : C_NONE);
    }
    assert(!g_album_count && g_nq == 1 && take() == 100 && g_pos == 7);
    advance_order(C_NEXT); assert(take() == 101 && !g_nq && g_pos == 7);
    advance_order(C_NONE); assert(take() == 8);
    for (int count = 20000; count <= 70000; count += 50000) {
        setup(count); returned_album = count; g_nq = 0;
        assert(do_cmd("bplayalbum 7 4") == C_JUMP && g_album_count == count);
        assert(g_album == g_ord + count);
        char reply[1400], expected[90]; int total = 0;
        list_reply("upnext 0 2", reply, sizeof reply);
        assert(sscanf(reply, "%d", &total) == 1 && total == 2 * count - 2);
        snprintf(expected, sizeof expected, "upnext %d 2", count - 2);
        list_reply(expected, reply, sizeof reply);
        snprintf(expected, sizeof expected, "\no%d\ttrack%03d\no8\ttrack008", count - 1, count - 1);
        assert(strstr(reply, expected)); // IDs and offsets also exceed the 16-bit range
        for (int i = 0; i < count; ++i) { assert(take() == i); advance_order(C_NEXT); }
        assert(!g_album_count && take() == 8); // full catalog, no static or 64-song truncation
    }
    setup(20000); returned_album = 20000; g_nq = MAXQ;
    for (int i = 0; i < MAXQ; ++i) g_q[i] = 19900 + i;
    assert(do_cmd("bplayalbum 7 4") == C_JUMP && g_album_count == 20000 && g_nq == MAXQ);
    assert(do_cmd("play 19999") == C_JUMP && take() == 19999 && g_nq == MAXQ);
    for (int i = 0; i < MAXQ; ++i) { advance_order(C_NEXT); assert(take() == 19900 + i); }
    advance_order(C_NEXT); assert(take() == 8 && !g_nq);
}
static void navigation(void) {
    setup(120); assert(do_cmd("bplayalbum 7 4") == C_JUMP && take() == 20);
    advance_order(C_PREV); assert(take() == 20 && !g_album_pos);
    advance_order(C_NEXT); assert(take() == 21); advance_order(C_PREV); assert(take() == 20);
    assert(do_cmd("play 55") == C_JUMP && take() == 55 && g_album_pos == 35 && g_pos == 7);
    assert(do_cmd("enqueue 110") == C_NONE && g_nq == 3 && g_q[2] == 110);
    assert(do_cmd("play 111") == C_JUMP && !g_album_count && take() == 111 && g_pos == 111 && g_nq == 3);
    assert(do_cmd("bplayalbum 7 4") == C_JUMP && take() == 20);
    assert(do_cmd("playq 1") == C_JUMP && !g_album_count && take() == 101 && g_nq == 1 && g_q[0] == 110);
    setup(120); g_paused = g_user_pause = 1;
    assert(do_cmd("bplayalbum 6 4") == C_NONE && g_paused && g_user_pause);
    assert(do_cmd("bplayalbum 7 4") == C_JUMP && !g_paused && !g_user_pause);
}
static void up_next_and_shuffle(void) {
    setup(120); assert(do_cmd("bplayalbum 7 4") == C_JUMP && take() == 20);
    char reply[1400]; list_reply("upnext 0 4", reply, sizeof reply);
    const char *expected = "200\no21\ttrack021\no22\ttrack022";
    assert(!strncmp(reply, expected, strlen(expected)));
    list_reply("upnext 78 4", reply, sizeof reply);
    assert(strstr(reply, "\no99\ttrack099\nq0\ttrack100\nq1\ttrack101\no8\ttrack008"));
    int album[80]; memcpy(album, g_album, sizeof album); srand(1);
    assert(do_cmd("shuffle") == C_NONE && g_shuffle && !memcmp(album, g_album, sizeof album) && g_ord[g_pos] == 7);
    assert(do_cmd("shuffle") == C_NONE && !g_shuffle && g_pos == 7 && !memcmp(album, g_album, sizeof album));
}
static void reject_and_refresh(void) {
    setup(120); assert(do_cmd("bplayalbum 7 4") == C_JUMP && take() == 20);
    assert(do_cmd("bplayalbum 6 4") == C_NONE && g_album_count == 80 && !g_album_pos && g_nq == 2);
    assert(do_cmd("bplayalbum malformed") == C_NONE && g_album_count == 80);
    invalid_album = 1; assert(do_cmd("bplayalbum 7 4") == C_NONE && g_album[79] == 99 && g_album_count == 80); invalid_album = 0;
    returned_album = g_nt + 1; assert(do_cmd("bplayalbum 7 4") == C_NONE && g_album_count == 80); returned_album = 80;
    int *old_order = g_ord, *old_album = g_album;
    load_mode = -1; assert(do_cmd("reload") == C_NONE && g_album_count == 80 && g_pos == 7 && g_nq == 2 && g_ord == old_order && g_album == old_album);
    load_mode = 0; assert(do_cmd("reload") == C_NONE && !g_album_count && g_cur == 99 && g_pos == 112);
    assert(g_server_ok && g_q[0] == 19 && g_q[1] == 18 && g_nq == 2 && !strcmp(g_t[g_ord[g_pos]].item.id, "id7") && g_album == g_ord + g_nt && g_ord != old_order);
    assert(do_cmd("bplayalbum 7 4") == C_NONE); // old browse revision cannot start an album
}
static void normal_queue(void) {
    setup(120); assert(take() == 7); advance_order(C_PREV); assert(take() == 6 && g_nq == 2);
    advance_order(C_NEXT); assert(take() == 100 && g_nq == 1 && g_pos == 6);
    advance_order(C_NEXT); assert(take() == 101 && !g_nq && g_pos == 6);
    advance_order(C_NEXT); assert(take() == 7);
}
int main(void) {
    complete_album(); navigation(); up_next_and_shuffle(); reject_and_refresh(); normal_queue(); cleanup();
    puts("album playback, queue, navigation and refresh tests passed"); return 0;
}
'''
out = root / 'tests/build'
out.mkdir(parents=True, exist_ok=True)
c_file = out / 'player_album_host.c'
exe = out / 'player_album_host.exe'
c_file.write_text(harness, encoding='utf-8')
subprocess.run([args.cc, '-std=c11', '-O2', '-Wall', '-Wextra', '-Werror', '-static',
                '-I', str(root / 'src'), str(c_file), '-o', str(exe)], check=True)
subprocess.run([str(exe)], check=True)

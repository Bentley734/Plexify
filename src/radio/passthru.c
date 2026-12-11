// Radio passthrough (from GTA6-FM-jellyfin, same author). Copyright (C) 2026 hadobedo. GPL-3.0-or-later.
// The game decodes each radio station's song into a stream decoder whose PCM ring
// (30,720 bytes = 160 ms of 48 kHz stereo int16) is committed in 40/80 ms chunks and played >= 64 ms later.
// This thread follows the chain
//   radio [+0xF68] station -> pairs (+0xA20 owner / +0xA28 record, i < 8) whose owner is one of the
//   station's track objects (station +0x20..+0x38) -> record +0x48 streaming slot -> stream player
//   (pool [0xE133F80], +0x68 == slot index) -> decoder (+0x60) -> ring (+0x100) + header (+0x138)
// and, every time the target station's decoder commits n new bytes, overwrites them with n bytes from our
// queue (or silence on underrun). The game does everything else: emitter position, muffling, volume, fades,
// and the car keeps "playing" when left running. Only PCM bytes inside the ring are written, never code.
// Target: one explicitly bound station only. Zero binding authorizes no PCM writes.
// After getting out, that same station can continue in the parked car; tuning another station revokes the route.
// Other mono streams of the target (DJ / link speech) are overwritten with silence.
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <ps5/kernel.h>
#include "passthru.h"

// Game facts (runtime VAs; NOTES.md gives the function and instructions for each):
//   radio +0xF68 tuned station (data, hdump1), +0x1008 radio active (0x6C8BDE), +0xA20/+0xA28 pairs (0x491D6FF);
//   station +0x20..+0x38 track objects (data, hdump1); record +0x48 streaming slot (0x491DAF1);
//   slot stride 0x870 (0x493F15); pool u32 count +8 (0xEDA1D5), u32 stride +0xC (0xAD8266);
//   player +0x60 decoder, +0x68 s16 slot index (0xAD8470), +0x78 u16 channels (0xEF339B);
//   decoder +0x100 ring, +0x10C size, +0x134 header present, +0x138 header; header +4 write, +0xC base (0xB8AB13).
#define OBJ_VA     0xE0EC6C0ull       // (game fact: radio object pointer, 357 rip refs, e.g. 0x6A9F369)
#define SLOTS_VA   0xE179E00ull       // (game fact: streaming slots, [SLOTS_VA] + slot * 0x870, 0x493F15)
#define POOL_VA    0xE133F80ull       // (game fact: stream player pool base, 0xAD8257)
#define PLAYER_VT  0xA795598ull       // (game fact: stream player vtable, set at 0xAD8495)
#define RING       30720u
#define QCAP       (48000 * 2)        // 2 s queue, frames

static pid_t g_pid;
static void (*g_log)(const char *fmt, ...);
static int16_t g_q[QCAP * 2];
static atomic_long g_rd, g_wr;        // frames, monotonic
static atomic_int g_flush, g_paused, g_active;
static atomic_int g_quit;
static pthread_t g_thread;
static int g_running;                 // start/stop are called by the player's control thread
static _Atomic uint64_t g_only;
static _Atomic uint64_t g_binding;
static _Atomic uint64_t g_active_binding;
static long g_fed, g_under, g_commits;   // frames fed / frames of silence on underrun / chunks replaced

static int rd(uint64_t a, void *v, size_t n) {
    return g_pid > 0 && a && n <= UINT64_MAX - a ? kernel_proc_copyout(g_pid, (intptr_t)a, v, n) : -1;
}
static uint64_t rq(uint64_t a) { uint64_t v = 0; return rd(a, &v, 8) ? 0 : v; }
static uint64_t now_ns(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000000000ull + t.tv_nsec; }

void pt_push(const int16_t *pcm, int frames) {
    long w = atomic_load(&g_wr);
    for (int i = 0; i < frames; i++) {
        long k = (w + i) % QCAP;
        g_q[2 * k] = pcm[2 * i]; g_q[2 * k + 1] = pcm[2 * i + 1];
    }
    atomic_store(&g_wr, w + frames);
}
long pt_buffered(void) { return atomic_load(&g_wr) - atomic_load(&g_rd); }
void pt_flush(void) { atomic_store(&g_flush, 1); }
void pt_pause(int on) { atomic_store(&g_paused, on); }
int pt_active(void) {
    return atomic_load(&g_only) && atomic_load(&g_active) &&
           atomic_load(&g_active_binding) == atomic_load(&g_binding);
}
void pt_only(uint64_t st) {
    // Generation changes invalidate cached targets even after revoke -> rebind
    // to the same address. This does not synchronize with the game's allocator.
    atomic_fetch_add(&g_binding, 1);
    atomic_store(&g_only, st);
    atomic_store(&g_active, 0);
}

// fill out[0..n) bytes from the queue (silence past what's queued)
static void pop(uint8_t *out, uint32_t n) {
    if (atomic_exchange(&g_flush, 0)) atomic_store(&g_rd, atomic_load(&g_wr));
    long r = atomic_load(&g_rd), have = atomic_load(&g_wr) - r, fr = n / 4;
    g_fed += fr < have ? fr : have; g_under += fr > have ? fr - have : 0;
    int16_t *o = (int16_t *)out;
    for (long i = 0; i < fr; i++) {
        if (i < have) { long k = (r + i) % QCAP; o[2 * i] = g_q[2 * k]; o[2 * i + 1] = g_q[2 * k + 1]; }
        else o[2 * i] = o[2 * i + 1] = 0;
    }
    atomic_store(&g_rd, r + (fr < have ? fr : have));
}

struct tgt { uint64_t key[3], robj, pool, d, pl, hdr, ring, bound, binding; uint32_t lw, size, stride; int16_t sidx; uint8_t ch; };
static struct tgt T[8];
static uint8_t g_pool[4096 * 0x300];
struct pool_scan { uint64_t base; uint32_t count, stride; int state; };
static int target_live(const struct tgt *g, int i);
static int owned_by(uint64_t st, uint64_t own);

static void resolve(uint64_t robj, int i, struct pool_scan *scan) {
    struct tgt *g = &T[i];
    uint64_t own = 0, rec = 0, slot = 0;
    uint64_t binding = atomic_load(&g_binding), only = atomic_load(&g_only);
    if (rd(robj + 0xA20 + 0x10ull * i, &own, 8) || rd(robj + 0xA28 + 0x10ull * i, &rec, 8) ||
        !only || !own || !rec || !owned_by(only, own) || rd(rec + 0x48, &slot, 8) ||
        binding != atomic_load(&g_binding) || only != atomic_load(&g_only)) { memset(g, 0, sizeof *g); return; }
    if (g->ring && g->bound == only && g->binding == binding && g->robj == robj &&
        own == g->key[0] && rec == g->key[1] && slot == g->key[2] && target_live(g, i)) return;
    memset(g, 0, sizeof *g);
    if (!slot) return;
    uint64_t slots = 0, base = 0;
    uint32_t cnt = 0, stride = 0;
    if (rd(SLOTS_VA, &slots, 8) || rd(POOL_VA, &base, 8) || rd(POOL_VA + 8, &cnt, 4) ||
        rd(POOL_VA + 0xC, &stride, 4) || !slots || !base || slot < slots ||
        (slot - slots) % 0x870 || (slot - slots) / 0x870 > INT16_MAX ||
        stride < 0x80 || stride > 0x300 || !cnt || cnt > 4096 ||
        base > UINT64_MAX - (uint64_t)cnt * stride) return;
    int16_t sidx = (int16_t)((slot - slots) / 0x870);
    if (scan->state < 0) return;
    if (!scan->state) {
        // A failed SDK read may have filled only part of g_pool. Never scan it.
        scan->state = -1;
        if (rd(base, g_pool, (size_t)cnt * stride)) return;
        scan->base = base; scan->count = cnt; scan->stride = stride; scan->state = 1;
    }
    if (scan->base != base || scan->count != cnt || scan->stride != stride) return;
    for (uint32_t k = 0; k < cnt; k++) {
        uint8_t *p = g_pool + (size_t)k * stride;
        uint64_t vt; int16_t s16; uint16_t ch;
        memcpy(&vt, p, 8); memcpy(&s16, p + 0x68, 2); memcpy(&ch, p + 0x78, 2);
        if (vt != PLAYER_VT || s16 != sidx || (ch != 1 && ch != 2)) continue;
        uint64_t pl = base + (uint64_t)k * stride, d = 0, h = 0, r = 0;
        uint32_t size = 0, present = 0, header_base = 0, w = 0;
        if (rd(pl + 0x60, &d, 8) || !d || d > UINT64_MAX - 0x400 ||
            rd(d + 0x10c, &size, 4) || rd(d + 0x134, &present, 4) || !present || size != RING / (3 - ch) ||
            rd(d + 0x138, &h, 8) || !h || rd(d + 0x100, &r, 8) || r < d || r > d + 0x400 ||
            r > UINT64_MAX - size || rd(h + 0xc, &header_base, 4) || header_base ||
            rd(h + 4, &w, 4) || w >= size || (w & (2 * ch - 1))) return;
        g->key[0] = own; g->key[1] = rec; g->key[2] = slot;
        g->robj = robj; g->pool = base; g->stride = stride; g->d = d; g->pl = pl;
        g->hdr = h; g->ring = r; g->size = size; g->sidx = sidx; g->ch = (uint8_t)ch;
        g->bound = only; g->binding = binding;
        g->lw = w;
        return;
    }
}

static int owned_by(uint64_t st, uint64_t own) {
    if (!st || !own) return 0;
    uint64_t owners[4];
    if (rd(st + 0x20, owners, sizeof owners)) return 0;
    for (int m = 0; m < 4; m++) if (owners[m] == own) return 1;
    return 0;
}

// Recheck the live chain immediately before touching the cached ring. Pool and
// record addresses can be reused while a station changes streams.
static int target_live(const struct tgt *g, int i) {
    uint64_t robj = 0, pool = 0, own = 0, rec = 0, slot = 0, vt = 0, d = 0, h = 0, ring = 0;
    uint32_t count = 0, stride = 0, size = 0, present = 0, base = 0;
    int16_t sidx = -1; uint16_t ch = 0;
    return !rd(OBJ_VA, &robj, 8) && robj == g->robj &&
           !rd(POOL_VA, &pool, 8) && pool == g->pool &&
           !rd(POOL_VA + 8, &count, 4) && count && count <= 4096 &&
           !rd(POOL_VA + 0xC, &stride, 4) && stride >= 0x80 && stride <= 0x300 && stride == g->stride &&
           g->pl >= pool && (g->pl - pool) % stride == 0 && (g->pl - pool) / stride < count &&
           !rd(g->robj + 0xA20 + 0x10ull * i, &own, 8) && own == g->key[0] &&
           !rd(g->robj + 0xA28 + 0x10ull * i, &rec, 8) && rec == g->key[1] &&
           !rd(rec + 0x48, &slot, 8) && slot == g->key[2] &&
           !rd(g->pl, &vt, 8) && vt == PLAYER_VT &&
           !rd(g->pl + 0x68, &sidx, 2) && sidx == g->sidx &&
           !rd(g->pl + 0x78, &ch, 2) && ch == g->ch &&
           !rd(g->pl + 0x60, &d, 8) && d == g->d &&
           !rd(d + 0x100, &ring, 8) && ring == g->ring &&
           !rd(d + 0x138, &h, 8) && h == g->hdr &&
           !rd(d + 0x10c, &size, 4) && size == g->size &&
           !rd(d + 0x134, &present, 4) && present &&
           !rd(h + 0xc, &base, 4) && !base;
}

static int binding_matches(const struct tgt *g, uint64_t station) {
    return !atomic_load(&g_quit) && station && g->bound == station &&
           atomic_load(&g_only) == station && atomic_load(&g_binding) == g->binding;
}

// Recheck authorization for each ring half. In particular, an old primary index
// never permits writing a newly tuned station or a revoked binding.
static int write_allowed(const struct tgt *g, uint64_t station) {
    uint64_t cur = 0;
    return binding_matches(g, station) && owned_by(station, g->key[0]) &&
           !rd(g->robj + 0xF68, &cur, 8) && (!cur || cur == station) &&
           binding_matches(g, station);
}

static uint64_t routed_station(uint64_t only, int on, uint64_t cur, uint64_t previous) {
    if (!only || (cur && cur != only)) return 0;
    if (on && cur == only) return only;
    return previous == only ? only : 0;
}

static void commit(int i, int primary, uint64_t station) {
    static uint8_t buf[RING];
    static int16_t st2[RING];
    struct tgt *g = &T[i];
    if (atomic_load(&g_quit)) return;
    if (!g->ring) return;
    if (!binding_matches(g, station)) goto invalid;
    uint32_t w = 0;
    if ((g->ch != 1 && g->ch != 2) || g->size != RING / (3 - g->ch) ||
        g->lw >= g->size || rd(g->hdr + 4, &w, 4) || w >= g->size || (w & (2 * g->ch - 1))) goto invalid;
    if (w == g->lw) return;
    uint32_t n = (w + g->size - g->lw) % g->size;
    int mine = (i == primary || g->ch == 1) && owned_by(station, g->key[0]);
    if (mine && !atomic_load(&g_paused) && n && n <= g->size / 2 && !(n & (2 * g->ch - 1))) {
        if (!target_live(g, i)) goto invalid;
        if (!write_allowed(g, station)) goto invalid;
        if (i == primary && g->ch == 2) pop(buf, n);
        else if (i == primary) { // mono: n bytes = n/2 frames, from 2n bytes of stereo
            pop((uint8_t *)st2, 2 * n);
            int16_t *o = (int16_t *)buf;
            for (uint32_t k = 0; k < n / 2; k++) o[k] = (int16_t)(((int32_t)st2[2 * k] + st2[2 * k + 1]) / 2);
        } else memset(buf, 0, n);
        uint32_t a = n < g->size - g->lw ? n : g->size - g->lw;
        if (!write_allowed(g, station)) goto invalid;
        if (kernel_proc_copyin(g_pid, buf, (intptr_t)(g->ring + g->lw), a)) goto invalid;
        if (!write_allowed(g, station)) goto invalid;
        if (n > a && kernel_proc_copyin(g_pid, buf + a, (intptr_t)g->ring, n - a)) goto invalid;
        if (i == primary) g_commits++;
    }
    g->lw = w;
    return;
invalid:
    memset(g, 0, sizeof *g);
}

static void *thread(void *arg) {
    uint64_t last_res = 0, station = 0, last_hb = now_ns();
    int primary = -1;
    uint64_t diag_robj = 0, diag_cur = 0, diag_only = 0;
    int diag_on = 0, diag_reads = 0, diag_pairs = 0, diag_targets = 0, diag_pool = 0;
    while (!atomic_load(&g_quit)) {
        uint64_t t = now_ns();
        if (t - last_res > 100000000ull) {                       // 10x a second: follow the chain
            last_res = t;
            uint64_t robj = rq(OBJ_VA);
            struct pool_scan scan = {0};
            diag_robj = robj; diag_cur = diag_only = 0;
            diag_on = diag_reads = diag_pairs = diag_targets = 0;
            if (robj) {
                uint8_t on = 0; uint64_t cur = 0;
                int on_ok = !rd(robj + 0x1008, &on, 1), cur_ok = !rd(robj + 0xF68, &cur, 8);
                if (!on_ok) on = 0;
                if (!cur_ok) cur = 0;
                uint64_t only = atomic_load(&g_only);
                diag_on = on; diag_cur = cur; diag_only = only; diag_reads = on_ok | (cur_ok << 1);
                if (on_ok && cur_ok && only) {
                uint64_t next_station = routed_station(only, on, cur, station);
                if (next_station && next_station != station && g_log) g_log("passthru: station 0x%lx", (unsigned long)next_station);
                station = next_station;
                for (int i = 0; i < 8; i++) {
                    resolve(robj, i, &scan);
                    if (rq(robj + 0xA20 + 0x10ull * i)) diag_pairs++;
                    if (T[i].ring) diag_targets++;
                }
                // primary = a stereo pair of the target station; keep the current one while it lasts
                // else a mono one (out of the car the parked car plays the station as a mono 3D sound): music mixed down
                if (primary < 0 || !T[primary].ring || T[primary].ch != 2 || !owned_by(station, T[primary].key[0])) {
                    int np = -1, mono = -1;
                    for (int i = 0; i < 8 && np < 0; i++)
                        if (T[i].ring && owned_by(station, T[i].key[0])) { if (T[i].ch == 2) np = i; else if (mono < 0) mono = i; }
                    if (np < 0) {
                        if (primary >= 0 && T[primary].ring && T[primary].ch == 1 && owned_by(station, T[primary].key[0])) np = primary;
                        else np = mono;
                    }
                    if (np != primary && g_log) g_log("passthru: stream %d (slot %d, %s)", np, np >= 0 ? T[np].sidx : -1,
                                                      np < 0 ? "none" : T[np].ch == 2 ? "stereo" : "mono");
                    primary = np;
                }
                } else { station = 0; primary = -1; memset(T, 0, sizeof T); }
            } else { primary = -1; memset(T, 0, sizeof T); }
            diag_pool = scan.state;
            atomic_store(&g_active_binding, primary >= 0 ? T[primary].binding : atomic_load(&g_binding));
            atomic_store(&g_active, primary >= 0 && station && station == atomic_load(&g_only));
        }
        if (t - last_hb > 30000000000ull && g_log) {
            last_hb = t;
            g_log("passthru: stream %d, %ld chunks, fed %.1f s, silence %.1f s, queued %.2f s%s", primary, g_commits,
                  g_fed / 48000.0, g_under / 48000.0, pt_buffered() / 48000.0, atomic_load(&g_paused) ? ", paused" : "");
            g_log("passthru: route radio=0x%lx reads=%d on=%d current=0x%lx only=0x%lx pairs=%d targets=%d pool=%d",
                  (unsigned long)diag_robj, diag_reads, diag_on, (unsigned long)diag_cur, (unsigned long)diag_only,
                  diag_pairs, diag_targets, diag_pool);
        }
        for (int i = 0; i < 8; i++) commit(i, primary, station);
        usleep(1000);
    }
    atomic_store(&g_active, 0);
    return arg;
}

int pt_start(pid_t pid, void (*log)(const char *fmt, ...)) {
    if (g_running || pid <= 0 || !atomic_load(&g_only)) return -1;
    g_pid = pid; g_log = log;
    memset(T, 0, sizeof T);
    atomic_store(&g_quit, 0);
    atomic_store(&g_active, 0);
    int r = pthread_create(&g_thread, NULL, thread, NULL);
    if (!r) g_running = 1;
    else { g_pid = 0; pt_only(0); }
    return r;
}

void pt_stop(void) {
    atomic_store(&g_quit, 1);
    if (g_running) {
        // The SDK copy already in progress cannot be canceled. Joining ensures
        // it has returned and the worker makes no further accesses at teardown.
        pthread_join(g_thread, NULL);
        g_running = 0;
    }
    atomic_store(&g_active, 0);
    memset(T, 0, sizeof T);
    g_pid = 0;
    pt_only(0);
}

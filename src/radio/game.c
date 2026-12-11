// FruityFish game access: process discovery, station setup and read-only wheel controls.
// Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
// Runtime VAs target PPSA38500 v01.002.001; NOTES.md records their evidence.
// Station setup only clears The Vault's hidden bit and marks the radio list dirty.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/time.h>
#include <sys/user.h>
#include <ps5/kernel.h>
#include "game.h"
#include "build_guard.h"

#define GAME_TITLE   "PPSA38500"
#define GAME_COMM    "eboot.bin"

// radio object
#define RADIO_PTR    0xE0EC6C0ull   // (game fact: [RADIO_PTR] = radio object, e.g. 0xB12189)
#define R_LIST       0x40u          // (game fact: station pointer list, 256 slots up to +0x840, 0x6A9FC10)
#define R_COUNT      0x840u         // (game fact: u32 station count, 0x6A9FC09; 141 = all stations loaded)
#define R_WHEEL      0x964u         // (game fact: u32 stations on the wheel, sorted first in the list, 0x6A9FD4E)
#define R_LIST_DIRTY 0x978u         // (game fact: 1 = re-sort the list, cleared at 0x6A9FD55)
#define R_CALLBACKS  0xD88u         // (game fact: callback list {u32 cap, u32 count, u64 entries} = holder +0xD78 +0x10)
#define R_TUNED      0xF68u         // (game fact: tuned station, 0 = none; our heap dump, no code site found)
#define ST_ASSET     0x368u         // (game fact: station +0x368 = asset; asset +8 = u32 name hash, 0x1241D57)
#define AS_FLAGS     0x1u           // (game fact: asset flags; (f & 0xC) == 4 hides the station, 0x6A9FC39)
#define AS_HASH      0x8u
#define VAULT_HASH   0x914C61B6u    // The Vault (our station dump + RageForge catalog)

// wheel open
#define TIME_FLAGS   0xB1B71ACull   // (game fact: u16 time flags, rebuilt per frame in 0x152C790; bit 0x04 at 0x152D512)
#define CB_VTABLE    0xA6EE5A8ull   // (game fact: callback entry vtable, constructor 0x4CFC1E0)
#define SCRIPT_CTX   0xAFC28B8ull   // (game fact: 3 script context pointers, read at 0x14178CF)
#define DELEGATE_VT  0xA6AD150ull   // (game fact: delegate +8, set at 0x71EE4D6)
#define WHEEL_FN     0x0010A92Eu    // the radio wheel's station callback function (live probe, not a binary fact)
#define PAD_HELD     0xE463660ull   // (game fact: pad 0 = 0xE463630, held word +0x30 built at 0x881265D)
#define PAD_L2       0x1u           // (game fact: Sony L2 0x100 -> 0x1, R2 0x200 -> 0x2, L3 0x2 -> 0x200)
#define PAD_R2       0x2u


// Read-only event inspection for the wheel highlight.
#define EV_MGR       0xEB688E0ull   // (game fact: [EV_MGR] +0x30 u32 groups, +0x38 groups of 0x210 B, 0x33AE513)
#define EV_LISTEN    0x2C790E9Cu    // the radio wheel's listener (docs: game-radio.md)
#define EV_SELECT    0x984750E7u    // "station focused" event
#define EV_LIST      0x25F3C684u

static game_log_fn L;
static pid_t g_pid = -1;
static uint64_t g_radio, g_station;
static int g_build_supported;

static int rd(uint64_t a, void *v, size_t n) { return g_pid > 0 && a ? kernel_proc_copyout(g_pid, (intptr_t)a, v, n) : -1; }
static int wr(uint64_t a, const void *v, size_t n) { return g_pid > 0 && a ? kernel_proc_copyin(g_pid, v, (intptr_t)a, n) : -1; }
static uint64_t r64(uint64_t a) { uint64_t v = 0; return rd(a, &v, 8) ? 0 : v; }
static uint32_t r32(uint64_t a) { uint32_t v = 0; return rd(a, &v, 4) ? 0 : v; }


// ---- the process ----
int sceKernelGetAppInfo(pid_t pid, void *info);
static int is_title(pid_t pid) {   // the title id is found by its shape (4 capitals, 5 digits): its offset in the info isn't fixed
    uint8_t info[0x100]; memset(info, 0, sizeof info);
    if (sceKernelGetAppInfo(pid, info)) return 0;
    for (size_t i = 0; i + 9 <= sizeof info; i++) {
        size_t k;
        for (k = 0; k < 9; k++) { uint8_t c = info[i + k]; if (k < 4 ? (c < 'A' || c > 'Z') : (c < '0' || c > '9')) break; }
        if (k == 9) return !memcmp(info + i, GAME_TITLE, 9);
    }
    return 0;
}

static pid_t find_game(void) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0 };
    size_t sz = 0;
    if (sysctl(mib, 4, NULL, &sz, NULL, 0)) return -1;
    sz += 16 * sizeof(struct kinfo_proc);
    uint8_t *buf = malloc(sz);
    if (!buf) return -1;
    pid_t found = -1;
    if (!sysctl(mib, 4, buf, &sz, NULL, 0)) {
        for (uint8_t *p = buf; p + sizeof(struct kinfo_proc) <= buf + sz; ) {
            struct kinfo_proc *k = (struct kinfo_proc *)p;
            if (k->ki_structsize <= 0) break;
            p += k->ki_structsize;
            if (k->ki_pid > 0 && !strncmp(k->ki_comm, GAME_COMM, sizeof GAME_COMM - 1) && is_title(k->ki_pid)) { found = k->ki_pid; break; }
        }
    }
    free(buf);
    return found;
}

int game_attach(game_log_fn log) {
    L = log;
    g_build_supported = 0;
    g_pid = find_game();
    g_radio = g_station = 0;
    if (g_pid < 0) return -1;
    // Refuse an unknown or different content version before any game-memory write.
    // A matching title alone does not validate this file's fixed addresses.
    FILE *param = fopen("/system_data/priv/appmeta/" GAME_TITLE "/param.json", "rb");
    char *json = param ? malloc(65536) : NULL;
    int supported = 0;
    if (json) {
        size_t n = fread(json, 1, 65535, param);
        json[n] = 0;
        supported = !ferror(param) && feof(param) && radio_version_matches(json);
    }
    if (param) fclose(param);
    free(json);
    if (!supported) {
        L("game: unsupported or unreadable content version; expected %s; refusing game writes", RADIO_GAME_VERSION);
        g_pid = -1;
        return -2;
    }
    g_build_supported = 1;
    L("game: %s pid %d", GAME_TITLE, (int)g_pid);
    return 0;
}
pid_t game_pid(void) { return g_pid; }
int game_alive(void) { return g_pid > 0 && find_game() == g_pid; }
double game_age(void) {   // seconds since the game process started (kinfo_proc ki_start), -1 if unknown
    if (g_pid <= 0) return -1;
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, (int)g_pid }; uint8_t b[8192]; size_t len = sizeof b;
    if (sysctl(mib, 4, b, &len, NULL, 0) || len < sizeof(struct kinfo_proc)) return -1;
    const struct kinfo_proc *k = (const struct kinfo_proc *)b; struct timeval now; gettimeofday(&now, NULL);
    return (double)(now.tv_sec - k->ki_start.tv_sec) + (now.tv_usec - k->ki_start.tv_usec) / 1e6;
}

int game_radio_ready(void) {
    uint64_t r = r64(RADIO_PTR);
    uint32_t n = r ? r32(r + R_COUNT) : 0;
    if (!r || n < 141 || n > 256) return 0;
    if (r != g_radio) L("game: radio object %llx, %u stations", (unsigned long long)r, n);
    g_radio = r;
    return 1;
}

// ---- our station: one unique native The Vault entry, unhidden ----

uint64_t game_station_setup(void) {
    uint64_t previous = g_station;
    g_station = 0;                          // a failed bind must not retain an earlier target
    if (!game_radio_ready()) return 0;
    uint32_t n = r32(g_radio + R_COUNT);
    static uint64_t list[256], check[256];
    if (n < 141 || n > sizeof list / sizeof list[0]) {
        L("game: station count changed or unreadable (%u); refusing station setup", n);
        return 0;
    }
    if (rd(g_radio + R_LIST, list, sizeof list[0] * n)) { L("game: station list unreadable; refusing station setup"); return 0; }
    uint64_t st = 0, as = 0;
    uint32_t matches = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (!list[i]) continue;
        uint64_t a = 0; uint32_t hash = 0;
        if (list[i] > UINT64_MAX - ST_ASSET || rd(list[i] + ST_ASSET, &a, 8) ||
            (a && (a > UINT64_MAX - AS_HASH || rd(a + AS_HASH, &hash, 4)))) {
            L("game: station entry %u unreadable; refusing station setup", i);
            return 0;
        }
        if (a && hash == VAULT_HASH) { matches++; st = list[i]; as = a; }
    }
    if (matches != 1) { L("game: The Vault (%08x) has %u matching entries; refusing ambiguous or missing station", VAULT_HASH, matches); return 0; }
    // Complete the scan before any write; reject a moved/changed list as well.
    uint64_t radio = 0, asset = 0; uint32_t count = 0, hash = 0;
    if (rd(RADIO_PTR, &radio, 8) || radio != g_radio || rd(g_radio + R_COUNT, &count, 4) || count != n ||
        rd(g_radio + R_LIST, check, sizeof check[0] * n) || memcmp(list, check, sizeof list[0] * n) ||
        rd(st + ST_ASSET, &asset, 8) || asset != as || rd(as + AS_HASH, &hash, 4) || hash != VAULT_HASH) {
        L("game: station identity changed or unreadable; refusing station setup");
        return 0;
    }
    uint8_t f = 0, one = 1;
    if (rd(as + AS_FLAGS, &f, 1)) return 0;
    if (f & 0x4) {
        uint8_t nf = (uint8_t)(f & ~0x4);
        if (wr(as + AS_FLAGS, &nf, 1) || wr(g_radio + R_LIST_DIRTY, &one, 1)) { L("game: could not unhide The Vault"); return 0; }
        L("game: The Vault on the wheel (flags %02x -> %02x)", f, nf);
    }
    if (st != previous) L("game: our station = The Vault %llx", (unsigned long long)st);
    g_station = st;
    return st;
}

// ---- wheel open ----
// (game fact: a script function handle h is valid with bit 31 set; bits 28..30 = heap id (u32 at context +0x17E8,
//  0x36DB8A0), bits 0..3 = table, bits 4..19 = slot. Table t at context +0x15A0 + t * 0x40: +8 u64 base, +0x10 u32
//  capacity, +0x14 u32 stride; slot value masked to 56 bits = the delegate (0x137D8AC). Delegate +8 = DELEGATE_VT,
//  +0x10 = 0, +0x18 = function reference (0x71EE4CF).)
static uint32_t script_function(uint32_t h) {
    if (!(h & 0x80000000u)) return 0;
    uint64_t ctx[3];
    if (rd(SCRIPT_CTX, ctx, sizeof ctx)) return 0;
    uint32_t heap = (h >> 28) & 7, table = h & 0xF, slot = (h >> 4) & 0xFFFF;
    for (int i = 0; i < 3; i++) {
        if (!ctx[i] || r32(ctx[i] + 0x17E8) != heap) continue;
        struct { uint64_t base; uint32_t cap, stride; } t;
        if (rd(ctx[i] + 0x15A8 + table * 0x40ull, &t, sizeof t) || !t.base || t.stride != 8 || slot >= t.cap) return 0;
        uint64_t d = r64(t.base + slot * 8ull) & 0x00FFFFFFFFFFFFFFull, del[4];
        if (!d || rd(d, del, sizeof del) || del[1] != DELEGATE_VT || del[2]) return 0;
        return (uint32_t)del[3];
    }
    return 0;
}
// (game fact: callback entry = {u64 vtable CB_VTABLE, +8 i32 kind, +0xC u32 thread id, +0x10 u32 function handle,
//  +0x14 u32 id from a global counter}, 0x4CFC3D5..0x4CFC3FB)
static uint32_t radio_wheel_id(void) {
    uint8_t tf[2];
    if (rd(TIME_FLAGS, tf, 2) || !(tf[0] & 0x04) || tf[1]) return 0;
    struct { uint32_t cap, count; uint64_t arr; } cb;
    uint64_t ent[16];
    if (rd(g_radio + R_CALLBACKS, &cb, sizeof cb) || !cb.count || cb.count > 16 || cb.count > cb.cap || !cb.arr ||
        rd(cb.arr, ent, 8ull * cb.count)) return 0;
    for (uint32_t i = 0; i < cb.count; i++) {
        struct { uint64_t vt; int32_t kind; uint32_t thread, fn, id; } e;
        if (!ent[i] || rd(ent[i], &e, sizeof e) || e.vt != CB_VTABLE || e.kind != 1 || !e.id) continue;
        if (script_function(e.fn) == WHEEL_FN) return e.id;
    }
    return 0;
}

// ---- the wheel's event queue (listener EV_LISTEN) ----
typedef struct { uint64_t key; uint32_t cap, count, head, tail; uint64_t ring; } ev_q;
typedef struct { uint32_t id, index; uint64_t list; uint32_t zero, arg; } ev_t;   // 24 bytes
static int ev_valid(const ev_q *q) {
    return (uint32_t)q->key == EV_LISTEN && q->cap && q->cap <= 64 && q->ring &&
           q->ring <= UINT64_MAX - (uint64_t)q->cap * sizeof(ev_t) &&
           q->head < q->cap && q->tail < q->cap && q->count <= q->cap;
}

static uint64_t ev_queue(ev_q *q) {           // address of the listener's queue entry, 0 = none
    uint64_t mgr = r64(EV_MGR), tab = mgr ? r64(mgr + 0x38) : 0;
    uint32_t n = mgr ? r32(mgr + 0x30) : 0;
    if (!tab || !n || n > 64) return 0;
    static uint8_t grp[0x210];
    for (uint32_t g = 0; g < n; g++) {
        if (rd(tab + g * 0x210ull, grp, sizeof grp)) return 0;
        for (int s = 0; s < 16; s++) {
            memcpy(q, grp + 0x10 + s * 0x20, sizeof *q);
            if (grp[s] < 0x80 && (uint32_t)q->key == EV_LISTEN)
                return ev_valid(q) ? tab + g * 0x210ull + 0x10 + s * 0x20ull : 0;
        }
    }
    return 0;
}
static int wheel_index(void) {                // our station's place on the wheel, -1 = not on it
    static uint64_t st[64];
    uint32_t w = 0;
    if (rd(g_radio + R_WHEEL, &w, 4) || w < 1 || w > 64 || rd(g_radio + R_LIST, st, w * 8ull)) return -1;
    int index = -1;
    for (uint32_t i = 0; i < w; i++) if (st[i] == g_station) { if (index >= 0) return -1; index = (int)i; }
    return index;
}

// ---- wheel buttons ----
// Only fresh native focus events authorize controls. Historical entries, tuned
// station alone, an unknown queue, or held/two-trigger transitions never do.
static int wheel_native_vault(void);
static struct {
    pid_t pid; uint64_t radio, station, queue, ring;
    uint32_t cap, tail, callback; int resolved_once, baseline, open, index, focused, armed, witness;
    ev_t events[64];
} g_wheel_input;

int game_wheel_pad(void) {
    if (!g_build_supported || g_pid <= 0 || !g_station || !g_radio) { memset(&g_wheel_input, 0, sizeof g_wheel_input); return 0; }
    if (g_wheel_input.pid != g_pid || g_wheel_input.radio != g_radio || g_wheel_input.station != g_station) {
        memset(&g_wheel_input, 0, sizeof g_wheel_input);
        g_wheel_input.pid = g_pid; g_wheel_input.radio = g_radio; g_wheel_input.station = g_station; g_wheel_input.index = -1;
    }
    ev_q q; uint32_t callback = radio_wheel_id();
    if (!callback) {
        g_wheel_input.open = g_wheel_input.focused = g_wheel_input.armed = 0;
        g_wheel_input.witness = 0;
        g_wheel_input.callback = 0;
        // One discovery attempt after binding permits a baseline before the
        // first open if the game's native listener already exists.
        if (!g_wheel_input.resolved_once) {
            g_wheel_input.resolved_once = 1;
            g_wheel_input.queue = ev_queue(&q);
            if (g_wheel_input.queue) { g_wheel_input.ring = q.ring; g_wheel_input.cap = q.cap; }
        }
        // Once resolved, one checked 32-byte queue read gives a pre-open tail
        // baseline. Do not repeatedly scan the listener table during driving.
        g_wheel_input.baseline = g_wheel_input.queue && !rd(g_wheel_input.queue, &q, sizeof q) && ev_valid(&q) &&
            q.ring == g_wheel_input.ring && q.cap == g_wheel_input.cap;
        if (g_wheel_input.baseline) g_wheel_input.tail = q.tail;
        return 0;
    }
    if (g_wheel_input.open && callback != g_wheel_input.callback)
        g_wheel_input.baseline = g_wheel_input.focused = g_wheel_input.armed = 0;
    g_wheel_input.callback = callback;
    uint64_t queue = g_wheel_input.queue;
    if (!g_wheel_input.open) queue = ev_queue(&q);
    else if (!queue || rd(queue, &q, sizeof q) || !ev_valid(&q)) queue = 0;
    g_wheel_input.open = 1;
    if (!queue) { g_wheel_input.baseline = g_wheel_input.focused = g_wheel_input.armed = 0; return 0; }
    int index = wheel_index();
    int same = g_wheel_input.baseline && queue == g_wheel_input.queue && q.ring == g_wheel_input.ring && q.cap == g_wheel_input.cap;
    if (index != g_wheel_input.index) g_wheel_input.focused = g_wheel_input.armed = 0;
    g_wheel_input.index = index;
    if (!same) {
        g_wheel_input.queue = queue; g_wheel_input.ring = q.ring; g_wheel_input.cap = q.cap; g_wheel_input.tail = q.tail;
        g_wheel_input.baseline = 1; g_wheel_input.focused = g_wheel_input.armed = g_wheel_input.witness = 0;
        return 0;
    }
    ev_t recent[64];
    if (rd(q.ring, recent, (size_t)q.cap * sizeof recent[0])) {
        g_wheel_input.baseline = g_wheel_input.focused = g_wheel_input.armed = g_wheel_input.witness = 0; return 0;
    }
    uint32_t delta = (q.tail + q.cap - g_wheel_input.tail) % q.cap;
    // A full ring lap can leave tail unchanged. Changed slots outside the
    // observed new span mean history was replaced: do not reuse old focus.
    int replaced = 0;
    if (g_wheel_input.witness) for (uint32_t i = 0; i < q.cap; ++i) {
        uint32_t distance = (i + q.cap - g_wheel_input.tail) % q.cap;
        if (distance >= delta && memcmp(&recent[i], &g_wheel_input.events[i], sizeof recent[i])) replaced = 1;
    }
    if (replaced) g_wheel_input.focused = g_wheel_input.armed = 0;
    for (uint32_t k = 0; k < delta; ++k) {
        ev_t e = recent[(g_wheel_input.tail + k) % q.cap];
        if (replaced) break;
        if (e.id == EV_SELECT && (uint32_t)e.list == EV_LIST) {
            g_wheel_input.focused = index >= 0 && e.index == (uint32_t)index;
            g_wheel_input.armed = 0;
        }
    }
    ev_q check;
    if (rd(queue, &check, sizeof check) || !ev_valid(&check) || check.ring != q.ring || check.cap != q.cap || check.tail != q.tail) {
        g_wheel_input.focused = g_wheel_input.armed = 0; return 0;
    }
    g_wheel_input.tail = q.tail;
    memcpy(g_wheel_input.events, recent, (size_t)q.cap * sizeof recent[0]);
    g_wheel_input.witness = 1;
    uint32_t held = 0;
    if (rd(PAD_HELD, &held, 4) || !g_wheel_input.focused) { g_wheel_input.armed = 0; return 0; }
    uint32_t triggers = held & (PAD_L2 | PAD_R2);
    if (!triggers) { g_wheel_input.armed = 1; return 0; }
    int armed = g_wheel_input.armed;
    g_wheel_input.armed = 0;
    if (!armed || (triggers != PAD_L2 && triggers != PAD_R2)) return 0;
    // Revalidate the current native listener, highlighted list index, target,
    // and actual held trigger before returning a transport event. No writes.
    if (radio_wheel_id() != callback || ev_queue(&check) != queue || check.ring != q.ring || check.cap != q.cap || check.tail != q.tail ||
        wheel_index() != index || !wheel_native_vault() || rd(PAD_HELD, &held, 4) || (held & (PAD_L2 | PAD_R2)) != triggers) {
        g_wheel_input.focused = 0; return 0;
    }
    return triggers == PAD_R2 ? 1 : -1;
}

// ---- checked, cooperative wheel artwork ----
// Existing lookup facts: NOTES.md items 3 and 7; the exact native key is
// audio_mix_the_vault (also asserted by FruitBasket phonekit/picture.py).
#define COVER_BUCKETS 0xE779C10ull
#define COVER_COUNTS  0xE777C00ull
#define COVER_PAGES   0xE776C00ull
#define COVER_SLOTS   0xEB6F230ull
#define COVER_VTABLE  0xA798C50ull
#define COVER_KEY     0x718dc4e912037335ull
#define COVER_BC7     0x62

struct cover_target {
    uint64_t radio, station, asset, rows, row, bucket, entry, page, object, slots, tex, keyptr, pixels;
    uint16_t index, count;
    uint32_t reserved; // initialized by cover_lookup; fills the tail without indeterminate padding
};
_Static_assert(sizeof(struct cover_target) == 13 * sizeof(uint64_t) + 2 * sizeof(uint16_t) + sizeof(uint32_t), "cover identity contains no padding");
static struct cover_target g_cover_target;
static pid_t g_cover_pid;
static int g_cover_original_valid, g_cover_owned, g_cover_disabled;
_Alignas(4096) static uint8_t g_cover_original[GAME_COVER_BYTES];
_Alignas(4096) static uint8_t g_cover_last[GAME_COVER_BYTES];
_Alignas(4096) static uint8_t g_cover_current[GAME_COVER_BYTES];

static uint64_t cover_add(uint64_t base, uint64_t offset) {
    return base && offset <= UINT64_MAX - base ? base + offset : 0;
}
static size_t cover_piece(uint64_t remote, uintptr_t local, size_t length) {
    size_t r = (size_t)(0x1000 - (remote & 0xfff));
    size_t l = (size_t)(0x1000 - (local & 0xfff));
    if (length > r) length = r;
    if (length > l) length = l;
    return length;
}
static int cover_read(uint64_t remote, void *buffer, size_t length) {
    uintptr_t local = (uintptr_t)buffer;
    if (length && (!remote || !local || length - 1 > UINT64_MAX - remote || length - 1 > UINTPTR_MAX - local)) return -1;
    while (length) {
        size_t piece = cover_piece(remote, local, length);
        if (rd(remote, (void *)local, piece)) return -1;
        length -= piece;
        if (length) { remote += piece; local += piece; }
    }
    return 0;
}
static int cover_disable(const char *reason) {
    if (!g_cover_disabled && L) L("cover: disabled for this session (%s); preserving current pixels", reason);
    g_cover_disabled = 1;
    return -1;
}

// Read-only confirmation of the explicitly selected station. A clone or a
// changed list is uncertainty, not permission to paint a different station.
static int cover_station(struct cover_target *t) {
    uint32_t n = 0; uint64_t list[256], check[256];
    if (!g_station || cover_read(RADIO_PTR, &t->radio, 8) || t->radio != g_radio ||
        cover_read(cover_add(t->radio, R_COUNT), &n, 4) || n < 141 || n > 256 ||
        cover_read(cover_add(t->radio, R_LIST), list, n * sizeof list[0])) return -1;
    unsigned matches = 0;
    for (uint32_t i = 0; i < n; ++i) {
        if (!list[i]) continue;
        uint64_t asset = 0; uint32_t hash = 0;
        if (cover_read(cover_add(list[i], ST_ASSET), &asset, 8) ||
            (asset && cover_read(cover_add(asset, AS_HASH), &hash, 4))) return -1;
        if (asset && hash == VAULT_HASH) { ++matches; t->station = list[i]; t->asset = asset; }
    }
    if (matches != 1 || t->station != g_station ||
        cover_read(cover_add(t->radio, R_LIST), check, n * sizeof check[0]) ||
        memcmp(list, check, n * sizeof list[0])) return -1;
    return 0;
}

static int wheel_native_vault(void) {
    struct cover_target t; memset(&t, 0, sizeof t);
    if (cover_station(&t)) return 0;
    uint64_t rows = 0; uint16_t count = 0; unsigned matches = 0;
    if (rd(t.radio + 8, &rows, 8) || !rows || rd(t.radio + 0x10, &count, 2) || !count || count > 64) return 0;
    for (uint16_t i = 0; i < count; ++i) {
        uint64_t row = cover_add(rows, i * 0x18ull), key = 0; uint32_t hash = 0;
        if (!row || rd(row, &hash, 4)) return 0;
        if (hash == VAULT_HASH) {
            if (rd(cover_add(row, 8), &key, 8) || key != COVER_KEY) return 0;
            ++matches;
        }
    }
    return matches == 1;
}

static int cover_texture_fields(struct cover_target *t) {
    uint8_t header[0x40]; uint64_t keyinfo[2], vt;
    uint16_t w, h;
    if (cover_read(t->tex, header, sizeof header)) return -1;
    memcpy(&vt, header, 8); memcpy(&w, header + 0x38, 2); memcpy(&h, header + 0x3a, 2);
    memcpy(&t->keyptr, header + 0x30, 8); memcpy(&t->pixels, header + 0x18, 8);
    if (vt != COVER_VTABLE || w != 256 || h != 256 || header[0x3f] != COVER_BC7 || !t->keyptr ||
        cover_read(t->keyptr, keyinfo, sizeof keyinfo) || keyinfo[1] != COVER_KEY) return -1;
    if (!t->pixels) return 0;
    return !(t->pixels & 15) && GAME_COVER_BYTES - 1 <= UINT64_MAX - t->pixels ? 1 : -1;
}

// 0 = native texture not loaded yet; -1 = invalid/read failure; 1 = exact target.
static int cover_lookup(struct cover_target *t) {
    memset(t, 0, sizeof *t);
    if (cover_station(t)) return -1;
    uint16_t rows = 0;
    if (cover_read(cover_add(t->radio, 8), &t->rows, 8) ||
        cover_read(cover_add(t->radio, 0x10), &rows, 2) || rows > 64) return -1;
    if (!rows || !t->rows) return 0;
    unsigned row_matches = 0;
    for (uint16_t i = 0; i < rows; ++i) {
        uint64_t row = cover_add(t->rows, i * 0x18ull), key = 0; uint32_t hash = 0;
        if (cover_read(row, &hash, 4)) return -1;
        if (hash != VAULT_HASH) continue;
        if (cover_read(cover_add(row, 8), &key, 8) || key != COVER_KEY) return -1;
        t->row = row; ++row_matches;
    }
    if (!row_matches) return 0;
    if (row_matches != 1) return -1;
    uint32_t b = (uint32_t)(COVER_KEY & 0xfff);
    if (cover_read(COVER_BUCKETS + b * 8ull, &t->bucket, 8) ||
        cover_read(COVER_COUNTS + b * 2ull, &t->count, 2) || t->count > 512) return -1;
    if (!t->bucket || !t->count) return 0;
    unsigned entries = 0;
    for (uint16_t i = 0; i < t->count; ++i) {
        uint64_t entry = 0;
        if (cover_read(cover_add(t->bucket, i * 8ull), &entry, 8)) return -1;
        if ((entry & ((1ull << 41) - 1)) == COVER_KEY >> 23) { t->entry = entry; ++entries; }
    }
    if (!entries) return 0;
    if (entries != 1) return -1;
    uint64_t pageptr = 0;
    if (cover_read(COVER_PAGES + ((t->entry >> 41) & 0xff) * 8, &pageptr, 8)) return -1;
    if (!pageptr) return 0;
    if (cover_read(pageptr, &t->page, 8)) return -1;
    if (!t->page) return 0;
    t->object = cover_add(t->page, (t->entry >> 49) * 8);
    if (cover_read(cover_add(t->object, 6), &t->index, 2) || cover_read(COVER_SLOTS, &t->slots, 8)) return -1;
    if (!t->slots) return 0;
    if (cover_read(cover_add(t->slots, (uint64_t)t->index << 4), &t->tex, 8)) return -1;
    return t->tex ? cover_texture_fields(t) : 0;
}

static int cover_same(const struct cover_target *a, const struct cover_target *b) {
    return !memcmp(a, b, sizeof *a);
}

// The renderer allocation is not pinned. Revalidate before each bounded write,
// and never retry a changed/failed write or repaint an image changed by another owner.
static int cover_write(const struct cover_target *target, const uint8_t *image, const uint8_t *expected) {
    size_t done = 0;
    while (done < GAME_COVER_BYTES) {
        struct cover_target now = *target;
        uint64_t tex = 0, radio = 0, key = 0; uint32_t hash = 0;
        if (!g_build_supported || g_station != target->station || g_radio != target->radio ||
            cover_read(RADIO_PTR, &radio, 8) || radio != target->radio ||
            cover_read(cover_add(target->slots, (uint64_t)target->index << 4), &tex, 8) || tex != target->tex ||
            cover_read(target->row, &hash, 4) || hash != VAULT_HASH ||
            cover_read(cover_add(target->row, 8), &key, 8) || key != COVER_KEY ||
            cover_texture_fields(&now) != 1 || !cover_same(&now, target)) return -1;
        size_t piece = cover_piece(target->pixels + done, (uintptr_t)(image + done), GAME_COVER_BYTES - done);
        if (cover_read(target->pixels + done, g_cover_current + done, piece) ||
            memcmp(g_cover_current + done, expected + done, piece) ||
            wr(target->pixels + done, image + done, piece)) return -1;
        done += piece;
    }
    return 0;
}

int game_cover_set(const uint8_t *swizzled_bc7) {
    if (!g_build_supported || g_pid <= 0 || !g_station) return g_cover_owned ? cover_disable("station/build unavailable") : 0;
    if (g_cover_pid != g_pid) {
        g_cover_pid = g_pid; g_cover_original_valid = g_cover_owned = g_cover_disabled = 0;
        memset(&g_cover_target, 0, sizeof g_cover_target);
    }
    if (g_cover_disabled) return -1;
    if (!swizzled_bc7 && !g_cover_owned) return 0;
    struct cover_target target, check;
    int found = cover_lookup(&target);
    if (found < 0) return cover_disable("target validation failed");
    if (!found) return g_cover_original_valid ? cover_disable("texture disappeared") : 0;
    if (g_cover_original_valid && !cover_same(&target, &g_cover_target)) return cover_disable("texture allocation changed");
    if (cover_read(target.pixels, g_cover_current, GAME_COVER_BYTES)) return cover_disable("snapshot read failed");
    if (!g_cover_original_valid) {
        memcpy(g_cover_original, g_cover_current, GAME_COVER_BYTES);
        // A stable first snapshot is a baseline, not proof of a stock-image owner.
        if (cover_lookup(&check) != 1 || !cover_same(&target, &check) ||
            cover_read(target.pixels, g_cover_current, GAME_COVER_BYTES) ||
            memcmp(g_cover_current, g_cover_original, GAME_COVER_BYTES)) return cover_disable("initial snapshot changed");
        g_cover_target = target; g_cover_original_valid = 1;
    }
    const uint8_t *expected = g_cover_owned ? g_cover_last : g_cover_original;
    const uint8_t *image = swizzled_bc7 ? swizzled_bc7 : g_cover_original;
    if (memcmp(g_cover_current, expected, GAME_COVER_BYTES)) return cover_disable("pixels changed by another owner");
    if (cover_lookup(&check) != 1 || !cover_same(&target, &check)) return cover_disable("target changed before write");
    if (!memcmp(g_cover_current, image, GAME_COVER_BYTES)) { if (!swizzled_bc7) g_cover_owned = 0; return 1; }
    if (cover_write(&target, image, expected)) return cover_disable("write validation or copy failed");
    if (cover_lookup(&check) != 1 || !cover_same(&target, &check) ||
        cover_read(target.pixels, g_cover_current, GAME_COVER_BYTES) ||
        memcmp(g_cover_current, image, GAME_COVER_BYTES)) return cover_disable("write verification failed");
    if (swizzled_bc7) { memcpy(g_cover_last, image, GAME_COVER_BYTES); g_cover_owned = 1; }
    else g_cover_owned = 0;
    return 1;
}

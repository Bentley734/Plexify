// Exercise the production resolver and ring commit against a guarded game-memory
// model. No game or kernel calls are made; failed reads can deliberately be partial.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../src/radio/passthru.c"

#define ROB 0x100000ull
#define OWN 0x200000ull
#define REC 0x300000ull
#define SLOTS 0x400000ull
#define POOL 0x500000ull
#define DEC 0x900000ull
#define HDR 0xA00000ull
#define STATION 0xB00000ull
static uint8_t obj[0x1100], record[0x80], pool[sizeof g_pool];
static uint8_t dec[RING + 0x500], header[0x20], station_mem[0x40];
static uint8_t pool_meta[16], slots_meta[8], obj_meta[8];
static uint64_t read_fail;
static int partial_read, writes, write_fail, pool_reads;
static uint64_t quit_on_read;
static int quit_on_write, advance_cursor, cursor_reads;
static uint64_t revoke_on_read;
static int revoke_on_write, retune_on_write;
static pthread_mutex_t gate_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t gate_cond = PTHREAD_COND_INITIALIZER;
static int gate_enabled, gate_entered, gate_release;
static atomic_int stop_returned;

struct region { uint64_t address; uint8_t *bytes; size_t size; };
static void *mapped(uint64_t address, size_t size) {
    struct region regions[] = {
        {ROB, obj, sizeof obj}, {REC, record, sizeof record},
        {POOL, pool, sizeof pool}, {DEC, dec, sizeof dec},
        {HDR, header, sizeof header}, {STATION, station_mem, sizeof station_mem},
        {POOL_VA, pool_meta, sizeof pool_meta}, {SLOTS_VA, slots_meta, sizeof slots_meta}, {OBJ_VA, obj_meta, sizeof obj_meta}
    };
    for (size_t i = 0; i < sizeof regions / sizeof *regions; ++i) {
        struct region *r = &regions[i];
        if (address >= r->address && size <= r->size && address - r->address <= r->size - size)
            return r->bytes + (size_t)(address - r->address);
    }
    return NULL;
}
int kernel_proc_copyout(pid_t pid, intptr_t address, void *out, size_t size) {
    assert(pid == 123);
    uint64_t a = (uint64_t)address;
    void *p = mapped(a, size);
    if (a == POOL) pool_reads++;
    if (!p) return -1;
    if (a == read_fail) {
        if (partial_read && size) memcpy(out, p, size / 2 + 1);
        return -1;
    }
    memcpy(out, p, size);
    if (advance_cursor && a == HDR + 4 && ++cursor_reads > 1) {
        uint32_t next = 8; memcpy(out, &next, 4);
    }
    if (a == quit_on_read) atomic_store(&g_quit, 1);
    if (a == revoke_on_read) pt_only(0);
    return 0;
}
int kernel_proc_copyin(pid_t pid, const void *in, intptr_t address, size_t size) {
    assert(pid == 123);
    uint64_t a = (uint64_t)address;
    // Every write must be entirely inside the current decoder's PCM allocation.
    uint32_t ring_size; memcpy(&ring_size, dec + 0x10c, 4);
    assert(a >= DEC + 0x200 && a <= DEC + 0x200 + ring_size);
    assert(size <= DEC + 0x200 + ring_size - a);
    assert(size > 0 && ++writes <= 2);
    if (writes == write_fail) return -1;
    if (gate_enabled) {
        pthread_mutex_lock(&gate_mutex);
        gate_entered = 1; pthread_cond_broadcast(&gate_cond);
        while (!gate_release) pthread_cond_wait(&gate_cond, &gate_mutex);
        pthread_mutex_unlock(&gate_mutex);
    }
    memcpy(mapped(a, size), in, size);
    if (writes == quit_on_write) atomic_store(&g_quit, 1);
    if (writes == revoke_on_write) pt_only(0);
    if (writes == retune_on_write) {
        uint64_t other = STATION + 8; memcpy(obj + 0xF68, &other, 8);
    }
    return 0;
}
static void put64(void *p, uint64_t v) { memcpy(p, &v, 8); }
static void put32(void *p, uint32_t v) { memcpy(p, &v, 4); }
static void put16(void *p, uint16_t v) { memcpy(p, &v, 2); }
static void setup(int channels, uint32_t offset) {
    memset(T, 0, sizeof T); memset(obj, 0, sizeof obj); memset(record, 0, sizeof record);
    memset(pool, 0, sizeof pool); memset(dec, 0xA5, sizeof dec); memset(header, 0, sizeof header);
    memset(station_mem, 0, sizeof station_mem);
    read_fail = 0; partial_read = writes = write_fail = pool_reads = 0;
    quit_on_read = 0; quit_on_write = advance_cursor = cursor_reads = 0;
    revoke_on_read = 0; revoke_on_write = retune_on_write = 0;
    gate_enabled = gate_entered = gate_release = 0;
    g_pid = 123; g_fed = g_under = g_commits = 0;
    atomic_store(&g_rd, 0); atomic_store(&g_wr, 0); atomic_store(&g_flush, 0); atomic_store(&g_paused, 0);
    atomic_store(&g_quit, 0); atomic_store(&g_active, 0); pt_only(STATION);
    put64(obj + 0xA20, OWN); put64(obj + 0xA28, REC); put64(record + 0x48, SLOTS);
    put64(obj_meta, ROB);
    put64(slots_meta, SLOTS); put64(pool_meta, POOL); put32(pool_meta + 8, 1); put32(pool_meta + 12, 0x100);
    put64(pool, PLAYER_VT); put64(pool + 0x60, DEC); put16(pool + 0x68, 0); put16(pool + 0x78, (uint16_t)channels);
    put64(dec + 0x100, DEC + 0x200); put32(dec + 0x10c, RING / (3 - channels));
    put32(dec + 0x134, 1); put64(dec + 0x138, HDR); put32(header + 4, offset);
    put64(station_mem + 0x20, OWN);
}
static void resolve_one(void) { struct pool_scan scan = {0}; resolve(ROB, 0, &scan); }
static void offset(uint32_t w) { put32(header + 4, w); }
static void invalid_initial(void) {
    setup(2, RING + 4); resolve_one(); assert(!T[0].ring);
    setup(2, 2); resolve_one(); assert(!T[0].ring);
    setup(1, 1); resolve_one(); assert(!T[0].ring);
    setup(2, 0); put32(pool_meta + 8, 4097); resolve_one(); assert(!T[0].ring && !pool_reads);
    setup(2, 0); put32(pool_meta + 12, 0x301); resolve_one(); assert(!T[0].ring && !pool_reads);
    setup(2, 0); put64(record + 0x48, SLOTS + 1); resolve_one(); assert(!T[0].ring);
}
static void failed_pool(void) {
    setup(2, 0); resolve_one(); assert(T[0].ring); // seed plausible stale cache
    memset(T, 0, sizeof T); read_fail = POOL; partial_read = 1;
    struct pool_scan scan = {0}; resolve(ROB, 0, &scan);
    assert(!T[0].ring && scan.state == -1 && pool_reads == 2);
    resolve(ROB, 0, &scan); assert(!T[0].ring && pool_reads == 2);
    setup(2, 0); scan = (struct pool_scan){0}; resolve(ROB, 0, &scan); assert(T[0].ring);
    memset(T, 0, sizeof T); put32(pool_meta + 12, 0x200);
    resolve(ROB, 0, &scan); assert(!T[0].ring && pool_reads == 1);
}
static void invalid_commit(void) {
    // This formerly passed n/alignment checks and wrote at ring + RING + 4.
    setup(2, 0); resolve_one(); T[0].lw = RING + 4; offset(8);
    commit(0, 0, STATION); assert(!writes && !T[0].ring);
    setup(2, 0); resolve_one(); offset(RING); commit(0, 0, STATION); assert(!writes && !T[0].ring);
    setup(2, 0); resolve_one(); offset(2); commit(0, 0, STATION); assert(!writes && !T[0].ring);
    setup(2, 0); resolve_one(); offset(8); read_fail = HDR + 4; partial_read = 1;
    commit(0, 0, STATION); assert(!writes && !T[0].ring);
    const uint64_t failures[] = { OBJ_VA, POOL_VA, POOL_VA + 8, POOL_VA + 12, ROB + 0xA20, ROB + 0xA28, REC + 0x48, POOL, POOL + 0x60,
        POOL + 0x68, POOL + 0x78, DEC + 0x100, DEC + 0x138, DEC + 0x10c, DEC + 0x134, HDR + 0xc };
    for (size_t i = 0; i < sizeof failures / sizeof *failures; ++i) {
        setup(2, 0); resolve_one(); offset(8); read_fail = failures[i]; partial_read = 1;
        commit(0, 0, STATION); assert(!writes && !T[0].ring);
    }
    setup(2, 0); resolve_one(); offset(8); put64(dec + 0x100, DEC + 0x204);
    commit(0, 0, STATION); assert(!writes && !T[0].ring);
    setup(2, 0); resolve_one(); offset(8); put64(record + 0x48, SLOTS + 0x870);
    commit(0, 0, STATION); assert(!writes && !T[0].ring);
    setup(2, 0); resolve_one(); offset(8); put64(obj_meta, ROB + 8);
    commit(0, 0, STATION); assert(!writes && !T[0].ring);
}
static void cache_refresh(void) {
    setup(2, 0); resolve_one(); assert(T[0].ring == DEC + 0x200);
    put64(dec + 0x100, DEC + 0x204);
    resolve_one(); assert(T[0].ring == DEC + 0x204); // same pair, new decoder ring
    put64(obj_meta, ROB + 8); resolve_one(); offset(8);
    commit(0, 0, STATION); assert(!writes && !T[0].ring);
}

static void route_handoff(void) {
    const int16_t pcm[] = {100, 120, 200, 220, 300, 320, 400, 420, 500, 520, 600, 620};
    setup(2, 0);
    put64(obj + 0xF68, STATION);
    resolve_one();
    pt_push(pcm, 6);
    offset(8);
    commit(0, 0, STATION);
    assert(writes == 1 && pt_buffered() == 4);
    assert(!memcmp(dec + 0x200, pcm, 8));

    // The game can briefly change stations while changing audio routes.
    writes = 0;
    put64(obj + 0xF68, STATION + 8);
    offset(16);
    commit(0, 0, STATION);
    assert(!writes && pt_buffered() == 4);

    // The same station returns with a fresh decoder ring.
    put64(obj + 0xF68, STATION);
    put64(dec + 0x100, DEC + 0x280);
    offset(0);
    resolve_one();
    offset(16);
    commit(0, 0, STATION);
    assert(writes == 1 && pt_buffered() == 0);
    assert(!memcmp(dec + 0x280, pcm + 4, 16));
}
static void valid_wrap_and_failure(void) {
    const int16_t pcm[] = {100, 300, -100, 300, 200, 400, -300, -100};
    setup(2, RING - 8); resolve_one(); pt_push(pcm, 4); offset(8); commit(0, 0, STATION);
    assert(writes == 2 && T[0].ring && g_commits == 1 && pt_buffered() == 0);
    assert(!memcmp(dec + 0x200 + RING - 8, pcm, 8) && !memcmp(dec + 0x200, (const uint8_t *)pcm + 8, 8));
    assert(dec[0x200 + 8] == 0xA5 && dec[0x200 + RING] == 0xA5);
    setup(1, RING / 2 - 4); resolve_one(); pt_push(pcm, 4); offset(4); commit(0, 0, STATION);
    const int16_t mono[] = {200, 100, 300, -200};
    assert(writes == 2 && !memcmp(dec + 0x200 + RING / 2 - 4, mono, 4));
    assert(!memcmp(dec + 0x200, (const uint8_t *)mono + 4, 4) && pt_buffered() == 0);
    setup(1, 0); resolve_one(); pt_push(pcm, 1); offset(2); commit(0, 0, STATION);
    assert(writes == 1 && !memcmp(dec + 0x200, mono, 2) && pt_buffered() == 0);
    for (int fail = 1; fail <= 2; ++fail) {
        setup(2, RING - 8); resolve_one(); pt_push(pcm, 4); offset(8); write_fail = fail;
        commit(0, 0, STATION); assert(writes == fail && !T[0].ring && !g_commits);
    }
    setup(2, 0); resolve_one(); offset(8); atomic_store(&g_paused, 1);
    commit(0, 0, STATION); assert(!writes && T[0].lw == 8);
}
static void stopped_commit(void) {
    const int16_t pcm[] = {100, 300, -100, 300, 200, 400, -300, -100};
    setup(2, 0); resolve_one(); pt_push(pcm, 4); offset(8);
    atomic_store(&g_quit, 1); commit(0, 0, STATION);
    assert(!writes && pt_buffered() == 4);
    setup(2, 0); resolve_one(); pt_push(pcm, 4); offset(8); quit_on_read = HDR + 0xc;
    commit(0, 0, STATION); assert(!writes && pt_buffered() == 4);
    // A stop requested while the first half of a wrapping write is in flight
    // must prevent the second SDK write from starting.
    setup(2, RING - 8); resolve_one(); pt_push(pcm, 4); offset(8); quit_on_write = 1;
    commit(0, 0, STATION); assert(writes == 1 && !g_commits);
    assert(dec[0x200] == 0xA5);
}
static void *release_inflight(void *unused) {
    (void)unused;
    for (int i = 0; !atomic_load(&g_quit) && i < 2000; ++i) usleep(1000);
    assert(atomic_load(&g_quit) && !atomic_load(&stop_returned));
    pthread_mutex_lock(&gate_mutex);
    gate_release = 1; pthread_cond_broadcast(&gate_cond);
    pthread_mutex_unlock(&gate_mutex);
    return NULL;
}
static void lifecycle(void) {
    const int16_t pcm[8] = {100, 300, -100, 300, 200, 400, -300, -100};
    setup(2, RING - 8); pt_push(pcm, 4);
    put64(obj + 0xF68, STATION); obj[0x1008] = 1;
    advance_cursor = gate_enabled = 1;
    atomic_store(&stop_returned, 0);
    assert(!pt_start(123, NULL));
    assert(pt_start(123, NULL) != 0); // no second worker may replace its handle
    pthread_mutex_lock(&gate_mutex);
    struct timespec deadline; clock_gettime(CLOCK_REALTIME, &deadline); deadline.tv_sec += 2;
    while (!gate_entered) assert(!pthread_cond_timedwait(&gate_cond, &gate_mutex, &deadline));
    pthread_mutex_unlock(&gate_mutex);
    pthread_t releaser; assert(!pthread_create(&releaser, NULL, release_inflight, NULL));
    pt_stop(); // release_inflight only permits the pending SDK call to return after this requests stop
    atomic_store(&stop_returned, 1);
    assert(!pthread_join(releaser, NULL));
    assert(writes == 1 && !g_commits && !g_running && !g_pid && !pt_active() && !T[0].ring);
    assert(dec[0x200] == 0xA5); // wrapping second write was canceled
    pt_stop(); // idempotent, no join on an invalid handle
    setup(2, 0); assert(!pt_start(123, NULL)); pt_stop();
    assert(!g_running && !g_pid && !pt_active());
    assert(pt_start(0, NULL) != 0);
}
static void explicit_binding(void) {
    const int16_t pcm[8] = {100, 300, -100, 300, 200, 400, -300, -100};
    setup(2, 0); pt_only(0); resolve_one(); pt_push(pcm, 4); offset(8);
    commit(0, 0, STATION); assert(!writes && !T[0].ring && pt_buffered() == 4);
    assert(pt_start(123, NULL) != 0 && !g_running); // no implicit any-tuned station

    setup(2, 0); resolve_one(); pt_push(pcm, 4); offset(8); put64(obj + 0xF68, STATION + 8);
    commit(0, 0, STATION); assert(!writes && pt_buffered() == 4);
    setup(2, 0); resolve_one(); pt_push(pcm, 4); offset(8); put64(station_mem + 0x20, 0);
    commit(0, 0, STATION); assert(!writes && pt_buffered() == 4); // primary alone is not ownership
    setup(2, 0); resolve_one(); pt_push(pcm, 4); offset(8); read_fail = STATION + 0x20; partial_read = 1;
    commit(0, 0, STATION); assert(!writes && pt_buffered() == 4);
    setup(2, 0); resolve_one(); pt_push(pcm, 4); offset(8); pt_only(STATION + 8);
    commit(0, 0, STATION); assert(!writes && !T[0].ring && pt_buffered() == 4);
    setup(2, 0); resolve_one(); pt_push(pcm, 4); offset(8); pt_only(0); pt_only(STATION);
    commit(0, 0, STATION); assert(!writes && !T[0].ring && pt_buffered() == 4); // revoke/rebind invalidates cache
    setup(2, 0); resolve_one(); pt_push(pcm, 4); offset(8); revoke_on_read = HDR + 0xc;
    commit(0, 0, STATION); assert(!writes && pt_buffered() == 4);
    setup(2, RING - 8); resolve_one(); pt_push(pcm, 4); offset(8); revoke_on_write = 1;
    commit(0, 0, STATION); assert(writes == 1 && !g_commits && !atomic_load(&g_only));
    assert(dec[0x200] == 0xA5); // revocation during first SDK call prevents second ring half
    setup(2, RING - 8); resolve_one(); pt_push(pcm, 4); offset(8); retune_on_write = 1;
    commit(0, 0, STATION); assert(writes == 1 && !g_commits && dec[0x200] == 0xA5);

    assert(!routed_station(0, 1, STATION, 0));
    assert(!routed_station(0, 1, STATION, STATION));
    assert(routed_station(STATION, 1, STATION, 0) == STATION);
    assert(!routed_station(STATION, 1, STATION + 8, STATION));
    assert(!routed_station(STATION, 0, STATION + 8, STATION)); // no stale parked route when another station is tuned
    assert(routed_station(STATION, 0, 0, STATION) == STATION);
    assert(!routed_station(STATION, 0, 0, 0));
    assert(!routed_station(STATION + 8, 0, 0, STATION));
    pt_stop(); assert(!atomic_load(&g_only) && !pt_active());
    assert(pt_start(123, NULL) != 0);
}
int main(void) {
    invalid_initial(); failed_pool(); invalid_commit(); cache_refresh(); route_handoff(); valid_wrap_and_failure();
    stopped_commit(); lifecycle(); explicit_binding();
    puts("passthru bounds, lifecycle and explicit binding tests passed"); return 0;
}

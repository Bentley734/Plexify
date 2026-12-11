// Guard every production game write: only station unhide/list-dirty bytes allowed.
#include <assert.h>
#include <stdarg.h>
#include "../src/radio/game.c"
#define RADIO 0x100000000ull
#define STATION 0x200000000ull
#define ASSET 0x300000000ull
#define STATION2 (STATION + 0x1000)
#define ASSET2 (ASSET + 0x1000)
static unsigned char radio_mem[0x1100], station_mem[0x400], asset_mem[16];
static unsigned char station2_mem[0x400], asset2_mem[16];
static uint64_t radio_ptr = RADIO;
static uint64_t fail_read;
static int writes, count_reads, list_reads, change_count, fail_flags, fail_list_at, change_list;
static void log_stub(const char *fmt, ...) { (void)fmt; }
static void *region(uint64_t a, size_t n) {
    if (a == RADIO_PTR && n == 8) return &radio_ptr;
    if (a >= RADIO && a - RADIO <= sizeof radio_mem && n <= sizeof radio_mem - (a - RADIO)) return radio_mem + (a - RADIO);
    if (a >= STATION && a - STATION <= sizeof station_mem && n <= sizeof station_mem - (a - STATION)) return station_mem + (a - STATION);
    if (a >= ASSET && a - ASSET <= sizeof asset_mem && n <= sizeof asset_mem - (a - ASSET)) return asset_mem + (a - ASSET);
    if (a >= STATION2 && a - STATION2 <= sizeof station2_mem && n <= sizeof station2_mem - (a - STATION2)) return station2_mem + (a - STATION2);
    if (a >= ASSET2 && a - ASSET2 <= sizeof asset2_mem && n <= sizeof asset2_mem - (a - ASSET2)) return asset2_mem + (a - ASSET2);
    return NULL;
}
int kernel_proc_copyout(pid_t pid, intptr_t address, void *out, size_t n) {
    assert(pid == 123); uint64_t a = (uint64_t)address;
    if (a == ASSET + AS_FLAGS && fail_flags) return -1;
    if (a == RADIO + R_COUNT && change_count && ++count_reads == 2) { uint32_t v = 257; memcpy(out, &v, 4); return 0; }
    if (a == RADIO + R_LIST) { list_reads++; assert(n <= 256 * 8); }
    void *p = region(a, n); if (!p) return -1;
    if (a == fail_read || (a == RADIO + R_LIST && list_reads == fail_list_at)) {
        if (n) memcpy(out, p, n / 2 + 1); // model a failed SDK read that partially filled the destination
        return -1;
    }
    if (a == RADIO + R_LIST && change_list && list_reads == 2) {
        memcpy(out, p, n); ((uint64_t *)out)[140] = STATION2; return 0;
    }
    memcpy(out, p, n); return 0;
}
int kernel_proc_copyin(pid_t pid, const void *in, intptr_t address, size_t n) {
    assert(pid == 123 && n == 1);
    uint64_t a = (uint64_t)address;
    assert(a == ASSET + AS_FLAGS || a == RADIO + R_LIST_DIRTY);
    memcpy(region(a, n), in, n); writes++; return 0;
}
int sysctl(const int *mib, unsigned int count, void *old, size_t *n, const void *value, size_t value_n) {
    (void)mib; (void)count; (void)old; (void)n; (void)value; (void)value_n; return -1;
}
int sceKernelGetAppInfo(pid_t pid, void *info) { (void)pid; (void)info; return -1; }
static void put64(void *p, uint64_t v) { memcpy(p, &v, 8); }
static void put32(void *p, uint32_t v) { memcpy(p, &v, 4); }
static void setup(void) {
    memset(radio_mem, 0, sizeof radio_mem); memset(station_mem, 0, sizeof station_mem); memset(asset_mem, 0, sizeof asset_mem);
    memset(station2_mem, 0, sizeof station2_mem); memset(asset2_mem, 0, sizeof asset2_mem);
    g_pid = 123; g_radio = g_station = 0; L = log_stub; radio_ptr = RADIO;
    writes = count_reads = list_reads = change_count = fail_flags = 0;
    fail_read = 0; fail_list_at = change_list = 0;
    put32(radio_mem + R_COUNT, 141); put64(radio_mem + R_LIST, STATION);
    put64(station_mem + ST_ASSET, ASSET); put32(asset_mem + AS_HASH, VAULT_HASH); asset_mem[AS_FLAGS] = 6;
    put64(station2_mem + ST_ASSET, ASSET2); put32(asset2_mem + AS_HASH, 0x1234);
}
static void unique_binding(void) {
    // A later clone must not be missed after the first native match.
    setup(); put64(radio_mem + R_LIST + 140 * 8, STATION2); put32(asset2_mem + AS_HASH, VAULT_HASH);
    assert(!game_station_setup() && !writes && !g_station);
    setup(); put64(radio_mem + R_LIST + 140 * 8, STATION);
    assert(!game_station_setup() && !writes); // repeated same pointer is also ambiguous
    // Position is irrelevant: a different station can precede the unique Vault.
    setup(); put64(radio_mem + R_LIST, STATION2); put64(radio_mem + R_LIST + 140 * 8, STATION);
    assert(game_station_setup() == STATION && writes == 2 && list_reads == 2);
    for (int fail = 1; fail <= 2; ++fail) {
        setup(); fail_list_at = fail; assert(!game_station_setup() && !writes && !g_station);
    }
    setup(); put64(radio_mem + R_LIST + 140 * 8, STATION2); fail_read = STATION2 + ST_ASSET;
    assert(!game_station_setup() && !writes); // unreadable later entries can conceal a duplicate
    setup(); put64(radio_mem + R_LIST + 140 * 8, STATION2); fail_read = ASSET2 + AS_HASH;
    assert(!game_station_setup() && !writes);
    setup(); change_list = 1; assert(!game_station_setup() && !writes);
    setup(); assert(game_station_setup() == STATION); writes = 0;
    put64(radio_mem + R_LIST + 140 * 8, STATION2); put32(asset2_mem + AS_HASH, VAULT_HASH);
    assert(!game_station_setup() && !writes && !g_station); // no previous-target fallback
}
int main(void) {
    setup(); assert(game_station_setup() == STATION);
    assert(writes == 2 && asset_mem[AS_FLAGS] == 2 && radio_mem[R_LIST_DIRTY] == 1);
    writes = 0; assert(game_station_setup() == STATION && !writes);
    for (int i = 0; i < 10; ++i) assert(game_wheel_pad() == 0);
    assert(!writes); // wheel inspection never injects or changes game data
    setup(); change_count = 1; assert(!game_station_setup() && !writes && !list_reads);
    setup(); put32(radio_mem + R_COUNT, 257); assert(!game_station_setup() && !writes && !list_reads);
    setup(); put32(asset_mem + AS_HASH, 1); assert(!game_station_setup() && !writes);
    setup(); fail_flags = 1; assert(!game_station_setup() && !writes);
    setup(); radio_ptr = 0; assert(!game_station_setup() && !writes);
    unique_binding();
    puts("game station write guards passed"); return 0;
}

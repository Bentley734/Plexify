// Production artwork guard tested against a bounded, mutable memory model.
// These addresses are host test fixtures, not game facts. No PS5 calls are made.
#include <assert.h>
#include <stdarg.h>
#include "../src/radio/game.c"

#define RADIO UINT64_C(0x100000000)
#define STATION UINT64_C(0x200000000)
#define ASSET UINT64_C(0x300000000)
#define ROWS UINT64_C(0x400000000)
#define BUCKET UINT64_C(0x500000000)
#define PAGEPTR UINT64_C(0x600000000)
#define OBJECT UINT64_C(0x700000000)
#define SLOTS UINT64_C(0x800000000)
#define TEXTURE UINT64_C(0x900000000)
#define KEYINFO UINT64_C(0xa00000000)
#define PIXELS UINT64_C(0x80400000ff0)
#define PIXELS2 UINT64_C(0x80400020ff0)
static uint8_t radio_mem[0x1100], station_mem[0x400], asset_mem[16], rows_mem[0x18];
static uint8_t object_mem[0x10], texture_mem[0x40], pixels_mem[GAME_COVER_BYTES + 32], pixels2_mem[GAME_COVER_BYTES + 32];
static uint64_t radio_ptr, bucket_ptr, page_ptr, object_ptr, slots_ptr, texture_ptr, entry, keyinfo[2];
static uint16_t entry_count;
_Alignas(4096) static uint8_t image_a[GAME_COVER_BYTES], image_b[GAME_COVER_BYTES], original[GAME_COVER_BYTES];
static int reads, writes, fail_write, move_on_write, mutate_first_read;
static uint64_t fail_read;
static void log_stub(const char *fmt, ...) { (void)fmt; }
static void put64(void *p, uint64_t v) { memcpy(p, &v, 8); }
static void put32(void *p, uint32_t v) { memcpy(p, &v, 4); }
static void put16(void *p, uint16_t v) { memcpy(p, &v, 2); }
static void *mapped(uint64_t a, size_t n) {
    struct region { uint64_t base; void *data; size_t size; } regions[] = {
        {RADIO_PTR, &radio_ptr, 8}, {RADIO, radio_mem, sizeof radio_mem},
        {STATION, station_mem, sizeof station_mem}, {ASSET, asset_mem, sizeof asset_mem}, {ROWS, rows_mem, sizeof rows_mem},
        {COVER_BUCKETS + (COVER_KEY & 0xfff) * 8, &bucket_ptr, 8},
        {COVER_COUNTS + (COVER_KEY & 0xfff) * 2, &entry_count, 2}, {BUCKET, &entry, 8},
        {COVER_PAGES + 8, &page_ptr, 8}, {PAGEPTR, &object_ptr, 8}, {OBJECT, object_mem, sizeof object_mem},
        {COVER_SLOTS, &slots_ptr, 8}, {SLOTS, &texture_ptr, 8}, {TEXTURE, texture_mem, sizeof texture_mem},
        {KEYINFO, keyinfo, sizeof keyinfo}, {PIXELS - 16, pixels_mem, sizeof pixels_mem}, {PIXELS2 - 16, pixels2_mem, sizeof pixels2_mem}
    };
    for (size_t i = 0; i < sizeof regions / sizeof *regions; ++i) {
        struct region *r = &regions[i];
        if (a >= r->base && n <= r->size && a - r->base <= r->size - n) return (uint8_t *)r->data + (size_t)(a - r->base);
    }
    return NULL;
}
int kernel_proc_copyout(pid_t pid, intptr_t address, void *out, size_t n) {
    assert(pid == 123 && n && n <= 4096);
    uint64_t a = (uint64_t)address;
    assert(n <= 4096 - (a & 4095) && n <= 4096 - ((uintptr_t)out & 4095));
    ++reads; void *p = mapped(a, n); if (!p) return -1;
    if (a == fail_read) { memcpy(out, p, n / 2 + 1); return -1; }
    memcpy(out, p, n);
    if (mutate_first_read && a == PIXELS) { mutate_first_read = 0; pixels_mem[16] ^= 1; }
    return 0;
}
int kernel_proc_copyin(pid_t pid, const void *in, intptr_t address, size_t n) {
    uint64_t a = (uint64_t)address;
    assert(pid == 123 && n && n <= 4096);
    assert(n <= 4096 - (a & 4095) && n <= 4096 - ((uintptr_t)in & 4095));
    assert(a >= PIXELS && a - PIXELS < GAME_COVER_BYTES && n <= GAME_COVER_BYTES - (a - PIXELS));
    ++writes;
    if (writes == fail_write) { memcpy(mapped(a, n), in, n / 2); return -1; }
    memcpy(mapped(a, n), in, n);
    if (writes == move_on_write) put64(texture_mem + 0x18, PIXELS2);
    return 0;
}
int sysctl(const int *mib, unsigned int count, void *out, size_t *n, const void *value, size_t vn) {
    (void)mib; (void)count; (void)out; (void)n; (void)value; (void)vn; return -1;
}
int sceKernelGetAppInfo(pid_t pid, void *info) { (void)pid; (void)info; return -1; }
static void setup(void) {
    memset(radio_mem, 0, sizeof radio_mem); memset(station_mem, 0, sizeof station_mem); memset(asset_mem, 0, sizeof asset_mem);
    memset(rows_mem, 0, sizeof rows_mem); memset(object_mem, 0, sizeof object_mem); memset(texture_mem, 0, sizeof texture_mem);
    memset(pixels_mem, 0xa5, sizeof pixels_mem); memset(pixels2_mem, 0xc3, sizeof pixels2_mem);
    for (size_t i = 0; i < GAME_COVER_BYTES; ++i) {
        original[i] = (uint8_t)(i * 7u + (i >> 8));
        image_a[i] = (uint8_t)(i * 19u + 31); image_b[i] = (uint8_t)(i * 23u + 57);
    }
    memcpy(pixels_mem + 16, original, GAME_COVER_BYTES);
    g_pid = 123; g_build_supported = 1; g_radio = RADIO; g_station = STATION; L = log_stub;
    g_cover_pid = 123; g_cover_original_valid = g_cover_owned = g_cover_disabled = 0;
    memset(&g_cover_target, 0, sizeof g_cover_target);
    reads = writes = fail_write = move_on_write = mutate_first_read = 0; fail_read = 0;
    radio_ptr = RADIO; bucket_ptr = BUCKET; page_ptr = PAGEPTR; object_ptr = OBJECT; slots_ptr = SLOTS; texture_ptr = TEXTURE;
    entry_count = 1; entry = (COVER_KEY >> 23) | (UINT64_C(1) << 41);
    keyinfo[0] = 5; keyinfo[1] = COVER_KEY;
    put32(radio_mem + R_COUNT, 141); put64(radio_mem + R_LIST, STATION);
    put64(radio_mem + 8, ROWS); put16(radio_mem + 0x10, 1);
    put64(station_mem + ST_ASSET, ASSET); put32(asset_mem + AS_HASH, VAULT_HASH);
    put32(rows_mem, VAULT_HASH); put64(rows_mem + 8, COVER_KEY);
    put64(texture_mem, COVER_VTABLE); put64(texture_mem + 0x18, PIXELS); put64(texture_mem + 0x30, KEYINFO);
    put16(texture_mem + 0x38, 256); put16(texture_mem + 0x3a, 256); texture_mem[0x3f] = COVER_BC7;
}
static void canaries(void) {
    for (size_t i = 0; i < 16; ++i) assert(pixels_mem[i] == 0xa5 && pixels_mem[16 + GAME_COVER_BYTES + i] == 0xa5);
    for (size_t i = 0; i < sizeof pixels2_mem; ++i) assert(pixels2_mem[i] == 0xc3);
}
static void valid_cycle(void) {
    setup(); assert(game_cover_set(NULL) == 0 && !reads && !writes);
    assert(game_cover_set(image_a) == 1 && writes > 16 && g_cover_owned);
    assert(!memcmp(pixels_mem + 16, image_a, GAME_COVER_BYTES)); canaries();
    int before = writes; assert(game_cover_set(image_a) == 1 && writes == before);
    assert(game_cover_set(image_b) == 1 && !memcmp(pixels_mem + 16, image_b, GAME_COVER_BYTES));
    assert(game_cover_set(NULL) == 1 && !g_cover_owned && !memcmp(pixels_mem + 16, original, GAME_COVER_BYTES));
    before = writes; assert(game_cover_set(NULL) == 0 && writes == before);
    assert(game_cover_set(image_a) == 1 && game_cover_set(NULL) == 1);
    assert(!memcmp(pixels_mem + 16, original, GAME_COVER_BYTES)); canaries();
}
static void absent_or_invalid(void) {
    setup(); g_build_supported = 0; assert(!game_cover_set(image_a) && !reads && !writes);
    setup(); g_station = 0; assert(!game_cover_set(image_a) && !reads && !writes);
    setup(); entry_count = 0; assert(!game_cover_set(image_a) && !writes && !g_cover_disabled);
    entry_count = 1; assert(game_cover_set(image_a) == 1);
    setup(); put64(texture_mem + 0x18, 0); assert(!game_cover_set(image_a) && !writes && !g_cover_disabled);
    setup(); put64(radio_mem + R_LIST + 140 * 8, STATION); assert(game_cover_set(image_a) == -1 && !writes);
    setup(); put64(rows_mem + 8, COVER_KEY + 1); assert(game_cover_set(image_a) == -1 && !writes);
    setup(); keyinfo[1]++; assert(game_cover_set(image_a) == -1 && !writes);
    setup(); put64(texture_mem, COVER_VTABLE + 8); assert(game_cover_set(image_a) == -1 && !writes);
    setup(); put16(texture_mem + 0x38, 128); assert(game_cover_set(image_a) == -1 && !writes);
    setup(); texture_mem[0x3f] = 0; assert(game_cover_set(image_a) == -1 && !writes);
    setup(); put64(texture_mem + 0x18, PIXELS + 1); assert(game_cover_set(image_a) == -1 && !writes);
    setup(); fail_read = TEXTURE; assert(game_cover_set(image_a) == -1 && !writes);
    setup(); fail_read = PIXELS; assert(game_cover_set(image_a) == -1 && !writes);
    setup(); mutate_first_read = 1; assert(game_cover_set(image_a) == -1 && !writes);
}
static void yield_on_change(void) {
    setup(); assert(game_cover_set(image_a) == 1); int before = writes;
    pixels_mem[16 + 56789] ^= 0x80; // interior byte missed by the former two-block sampling
    assert(game_cover_set(image_b) == -1 && writes == before);
    assert(game_cover_set(NULL) == -1 && game_cover_set(image_a) == -1 && writes == before);
    assert(pixels_mem[16 + 56789] == (uint8_t)(image_a[56789] ^ 0x80)); canaries();
    setup(); assert(game_cover_set(image_a) == 1); before = writes;
    put64(texture_mem + 0x18, PIXELS2);
    assert(game_cover_set(NULL) == -1 && writes == before); canaries();
    setup(); fail_write = 2;
    assert(game_cover_set(image_a) == -1 && writes == 2 && !g_cover_owned);
    assert(game_cover_set(NULL) == -1 && writes == 2); canaries();
    setup(); move_on_write = 1;
    assert(game_cover_set(image_a) == -1 && writes == 1);
    assert(game_cover_set(NULL) == -1 && writes == 1); canaries();
}
int main(void) {
    valid_cycle(); absent_or_invalid(); yield_on_change();
    puts("game artwork ownership, bounds and restore tests passed");
    return 0;
}

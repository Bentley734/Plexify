// Production read-only wheel controller with a synthetic native callback/listener.
// All addresses below are host fixtures. No game or console calls are made.
#include <assert.h>
#include "../src/radio/game.c"
#define RADIO UINT64_C(0x100000000)
#define STATION UINT64_C(0x200000000)
#define ASSET UINT64_C(0x300000000)
#define ROWS UINT64_C(0x400000000)
#define CBARRAY UINT64_C(0x500000000)
#define CALLBACK UINT64_C(0x500001000)
#define CONTEXT UINT64_C(0x600000000)
#define TABLE UINT64_C(0x610000000)
#define DELEGATE UINT64_C(0x620000000)
#define MANAGER UINT64_C(0x700000000)
#define GROUP UINT64_C(0x710000000)
#define RING UINT64_C(0x720000000)
static uint8_t radio_mem[0x1100], station_mem[0x400], asset_mem[16], rows_mem[0x18], callback_mem[24], context_mem[0x1900];
static uint8_t manager_mem[0x40], group_mem[0x210], flags[2];
static uint64_t radio_ptr, callback_ptr, contexts[3], table[2], delegate[4], manager_ptr;
static uint32_t held;
static ev_t events[8];
static uint64_t fail_read;
static int manager_reads;
static void put64(void *p, uint64_t v) { memcpy(p, &v, 8); }
static void put32(void *p, uint32_t v) { memcpy(p, &v, 4); }
static void put16(void *p, uint16_t v) { memcpy(p, &v, 2); }
static void *mapped(uint64_t a, size_t n) {
    struct region { uint64_t base; void *data; size_t size; } r[] = {
        {RADIO_PTR, &radio_ptr, 8}, {RADIO, radio_mem, sizeof radio_mem}, {STATION, station_mem, sizeof station_mem},
        {ASSET, asset_mem, sizeof asset_mem}, {ROWS, rows_mem, sizeof rows_mem}, {CBARRAY, &callback_ptr, 8},
        {CALLBACK, callback_mem, sizeof callback_mem}, {SCRIPT_CTX, contexts, sizeof contexts}, {CONTEXT, context_mem, sizeof context_mem},
        {TABLE, table, sizeof table}, {DELEGATE, delegate, sizeof delegate}, {TIME_FLAGS, flags, sizeof flags}, {PAD_HELD, &held, 4},
        {EV_MGR, &manager_ptr, 8}, {MANAGER, manager_mem, sizeof manager_mem}, {GROUP, group_mem, sizeof group_mem}, {RING, events, sizeof events}
    };
    for (size_t i = 0; i < sizeof r / sizeof *r; ++i)
        if (a >= r[i].base && n <= r[i].size && a - r[i].base <= r[i].size - n) return (uint8_t *)r[i].data + (size_t)(a - r[i].base);
    return NULL;
}
int kernel_proc_copyout(pid_t pid, intptr_t address, void *out, size_t n) {
    assert(pid == 123); uint64_t a = (uint64_t)address;
    if (a == EV_MGR) ++manager_reads;
    void *p = mapped(a, n); if (!p) return -1;
    if (a == fail_read) { if (n) memcpy(out, p, n / 2 + 1); return -1; }
    memcpy(out, p, n); return 0;
}
int kernel_proc_copyin(pid_t pid, const void *in, intptr_t a, size_t n) {
    (void)pid; (void)in; (void)a; (void)n;
    assert(!"wheel controls must make no game writes"); return -1;
}
int sysctl(const int *mib, unsigned int count, void *out, size_t *n, const void *value, size_t vn) {
    (void)mib; (void)count; (void)out; (void)n; (void)value; (void)vn; return -1;
}
int sceKernelGetAppInfo(pid_t pid, void *info) { (void)pid; (void)info; return -1; }
static ev_q queue(void) { ev_q q; memcpy(&q, group_mem + 0x10, sizeof q); return q; }
static void queue_set(ev_q q) { memcpy(group_mem + 0x10, &q, sizeof q); }
static void focus(unsigned index) {
    ev_q q = queue(); events[q.tail] = (ev_t){EV_SELECT, index, EV_LIST, 0, 0};
    q.tail = (q.tail + 1) % q.cap; q.head = q.tail; q.count = 0; queue_set(q);
}
static int poll(uint32_t buttons) { held = buttons; return game_wheel_pad(); }
static void setup(void) {
    memset(radio_mem, 0, sizeof radio_mem); memset(station_mem, 0, sizeof station_mem); memset(asset_mem, 0, sizeof asset_mem);
    memset(rows_mem, 0, sizeof rows_mem); memset(callback_mem, 0, sizeof callback_mem); memset(context_mem, 0, sizeof context_mem);
    memset(manager_mem, 0, sizeof manager_mem); memset(group_mem, 0, sizeof group_mem); memset(events, 0, sizeof events);
    memset(&g_wheel_input, 0, sizeof g_wheel_input);
    g_pid = 123; g_build_supported = 1; g_radio = RADIO; g_station = STATION;
    radio_ptr = RADIO; callback_ptr = CALLBACK; contexts[0] = CONTEXT; contexts[1] = contexts[2] = 0;
    table[0] = 0; table[1] = DELEGATE; delegate[0] = 0; delegate[1] = DELEGATE_VT; delegate[2] = 0; delegate[3] = WHEEL_FN;
    manager_ptr = MANAGER; held = 0; flags[0] = flags[1] = 0; fail_read = 0; manager_reads = 0;
    put32(radio_mem + R_COUNT, 141); put32(radio_mem + R_WHEEL, 2); put64(radio_mem + R_LIST, STATION);
    put64(radio_mem + R_TUNED, STATION); // tuned alone must never authorize transport
    put64(station_mem + ST_ASSET, ASSET); put32(asset_mem + AS_HASH, VAULT_HASH);
    put64(radio_mem + 8, ROWS); put16(radio_mem + 0x10, 1); put32(rows_mem, VAULT_HASH); put64(rows_mem + 8, COVER_KEY);
    put32(radio_mem + R_CALLBACKS, 1); put32(radio_mem + R_CALLBACKS + 4, 1); put64(radio_mem + R_CALLBACKS + 8, CBARRAY);
    put64(callback_mem, CB_VTABLE); put32(callback_mem + 8, 1); put32(callback_mem + 0x10, 0x80000010); put32(callback_mem + 0x14, 1);
    put64(context_mem + 0x15a8, TABLE); put32(context_mem + 0x15b0, 2); put32(context_mem + 0x15b4, 8);
    put32(manager_mem + 0x30, 1); put64(manager_mem + 0x38, GROUP);
    queue_set((ev_q){EV_LISTEN, 8, 0, 0, 0, RING});
}
static void open_vault(void) { assert(!poll(0)); flags[0] = 4; focus(0); assert(!poll(0)); }
static void press_contract(void) {
    setup(); open_vault(); assert(poll(PAD_R2) == 1);
    for (int i = 0; i < 10; ++i) assert(!poll(PAD_R2));
    assert(!poll(PAD_L2)); // no direct single-trigger handover while held
    assert(!poll(0)); assert(poll(PAD_L2) == -1); assert(!poll(PAD_L2));
    assert(!poll(0)); assert(!poll(PAD_L2 | PAD_R2)); assert(!poll(PAD_R2)); assert(!poll(PAD_L2));
    assert(!poll(0)); assert(poll(PAD_R2) == 1);
    assert(!poll(0x200)); // L3 has no binding
    assert(!poll(0)); assert(poll(PAD_L2) == -1);
    setup(); assert(!poll(PAD_R2)); flags[0] = 4; focus(0);
    assert(!poll(PAD_R2)); assert(!poll(PAD_R2)); assert(!poll(0)); assert(poll(PAD_R2) == 1);
}
static void focus_contract(void) {
    setup(); open_vault(); focus(1); assert(!poll(0)); assert(!poll(PAD_R2)); // tuned Vault, highlighted another station
    focus(0); assert(!poll(PAD_R2)); assert(!poll(0)); assert(poll(PAD_R2) == 1);
    setup(); events[7] = (ev_t){EV_SELECT, 0, EV_LIST, 0, 0}; assert(!poll(0)); flags[0] = 4;
    assert(!poll(0)); assert(!poll(PAD_R2)); // historical ring content is not a new focus
    setup(); manager_ptr = 0; assert(!poll(0)); manager_ptr = MANAGER; flags[0] = 4; focus(0);
    assert(!poll(0)); assert(!poll(PAD_R2)); // listener first discovered after initial focus: reselection required
    assert(!poll(0)); focus(0); assert(!poll(0)); assert(poll(PAD_R2) == 1);
    setup(); ev_q q = queue(); q.tail = q.head = 7; queue_set(q); open_vault(); assert(poll(PAD_R2) == 1); // ring wrap
    setup(); open_vault(); put32(callback_mem + 0x14, 2); assert(!poll(PAD_R2)); // closed/reopened between polls
    assert(!poll(0)); focus(0); assert(!poll(0)); assert(poll(PAD_R2) == 1);
    setup(); open_vault(); for (int i = 0; i < 8; ++i) focus(1);
    assert(!poll(PAD_R2)); // a full unobserved ring lap cannot retain the old Vault focus
}
static void unknown_contract(void) {
    setup(); open_vault(); delegate[3] = WHEEL_FN + 1; assert(!poll(PAD_R2)); // same callback id, foreign function
    setup(); open_vault(); put64(rows_mem + 8, COVER_KEY + 1); assert(!poll(PAD_R2)); // foreign wheel row
    setup(); open_vault(); put64(radio_mem + R_LIST + 140 * 8, STATION); assert(!poll(PAD_R2)); // ambiguous station clone
    setup(); open_vault(); fail_read = PAD_HELD; assert(!poll(PAD_R2)); fail_read = 0;
    assert(!poll(PAD_R2)); assert(!poll(0)); assert(poll(PAD_R2) == 1);
    setup(); open_vault(); fail_read = GROUP + 0x10; assert(!poll(PAD_R2)); fail_read = 0;
    assert(!poll(0)); focus(0); assert(!poll(0)); assert(poll(PAD_R2) == 1);
    setup(); assert(!poll(0)); int scans = manager_reads;
    for (int i = 0; i < 20; ++i) assert(!poll(0));
    assert(manager_reads == scans && scans == 1); // no repeated closed listener-table scan
    setup(); g_build_supported = 0; flags[0] = 4; focus(0); assert(!poll(PAD_R2) && !manager_reads);
}
int main(void) {
    press_contract(); focus_contract(); unknown_contract();
    puts("read-only native wheel press and focus guards passed"); return 0;
}

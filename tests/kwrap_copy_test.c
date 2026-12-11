// Host tests for the production serialized, page-bounded kernel copy wrappers.
// No console calls. Real SDK functions are replaced by guarded memcpy mocks.
#include <assert.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

void kwrap_enable(void);
int __wrap_kernel_copyin(const void *, intptr_t, size_t);
int __wrap_kernel_copyout(intptr_t, void *, size_t);
int __wrap_kernel_proc_copyin(pid_t, const void *, intptr_t, size_t);
int __wrap_kernel_proc_copyout(pid_t, intptr_t, void *, size_t);

#define PAGE 4096u
#define AREA (4u * 1024 * 1024)
_Alignas(PAGE) static unsigned char local[AREA], remote[AREA];
_Alignas(PAGE) static unsigned char local2[AREA], remote2[AREA];
struct call { uintptr_t src, dst; size_t n; int owner; };
static struct call calls[16384];
static int ncalls, fail_at, recursive;
static _Thread_local int owner;

static void reset(void) { ncalls = fail_at = recursive = 0; }
static int mock_copy(const void *src, void *dst, size_t n) {
    uintptr_t a = (uintptr_t)src, b = (uintptr_t)dst;
    assert(n > 0 && n <= PAGE);
    assert((a & (PAGE - 1)) + n <= PAGE);
    assert((b & (PAGE - 1)) + n <= PAGE);
    assert(ncalls < (int)(sizeof calls / sizeof calls[0]));
    calls[ncalls++] = (struct call){a, b, n, owner};
    if (ncalls == fail_at) return -73;
    memcpy(dst, src, n);
    return 0;
}
int __real_kernel_copyin(const void *u, intptr_t k, size_t n) { return mock_copy(u, (void *)k, n); }
int __real_kernel_copyout(intptr_t k, void *u, size_t n) { return mock_copy((void *)k, u, n); }
int __real_kernel_proc_copyin(pid_t p, const void *b, intptr_t a, size_t n) {
    assert(p == 123);
    // The actual SDK fallback calls the wrapped primitive recursively.
    return recursive ? __wrap_kernel_copyin(b, a, n) : mock_copy(b, (void *)a, n);
}
int __real_kernel_proc_copyout(pid_t p, intptr_t a, void *b, size_t n) {
    assert(p == 123);
    return recursive ? __wrap_kernel_copyout(a, b, n) : mock_copy((void *)a, b, n);
}
uint64_t __real_kernel_getlong(intptr_t a) { return (uint64_t)a; }
intptr_t __real_kernel_get_proc(pid_t p) { return p; }
int __real_kernel_get_vmem_protection(pid_t p, intptr_t a, size_t n) { (void)p; (void)a; (void)n; return 3; }
int __real_kernel_set_vmem_protection(pid_t p, intptr_t a, size_t n, int prot) { (void)p; (void)a; (void)n; (void)prot; return 0; }

static int copy(int kind, const void *src, void *dst, size_t n) {
    switch (kind) {
    case 0: return __wrap_kernel_copyin(src, (intptr_t)dst, n);
    case 1: return __wrap_kernel_copyout((intptr_t)src, dst, n);
    case 2: return __wrap_kernel_proc_copyin(123, src, (intptr_t)dst, n);
    default: return __wrap_kernel_proc_copyout(123, (intptr_t)src, dst, n);
    }
}
static void geometry(int kind, size_t so, size_t dest, size_t n) {
    memset(remote, 0xA5, sizeof remote); reset();
    assert(copy(kind, local + so, remote + dest, n) == 0);
    assert(!memcmp(local + so, remote + dest, n));
    for (size_t i = 0; i < dest; ++i) assert(remote[i] == 0xA5);
    for (size_t i = dest + n; i < dest + n + 128; ++i) assert(remote[i] == 0xA5);
    size_t total = 0;
    for (int i = 0; i < ncalls; ++i) {
        assert(calls[i].src == (uintptr_t)(local + so) + total);
        assert(calls[i].dst == (uintptr_t)(remote + dest) + total);
        total += calls[i].n;
    }
    assert(total == n && (n || ncalls == 0));
}
static void failures(int kind) {
    memset(remote, 0xA5, sizeof remote); reset(); fail_at = 3;
    const size_t so = 123, dest = 4090, n = 20000;
    assert(copy(kind, local + so, remote + dest, n) == -73);
    assert(ncalls == 3);
    size_t done = calls[0].n + calls[1].n;
    assert(!memcmp(local + so, remote + dest, done));
    for (size_t i = dest + done; i < dest + n + 128; ++i) assert(remote[i] == 0xA5);
    reset();
    assert(copy(kind, NULL, NULL, 0) == 0 && ncalls == 0);
    assert(copy(kind, NULL, remote, 1) == -1 && ncalls == 0);
    assert(copy(kind, local, NULL, 1) == -1 && ncalls == 0);
    assert(copy(kind, (const void *)(UINTPTR_MAX - 2), remote, 4) == -1 && ncalls == 0);
    assert(copy(kind, local, (void *)(UINTPTR_MAX - 2), 4) == -1 && ncalls == 0);
    assert(copy(kind, local, remote, SIZE_MAX) == -1 && ncalls == 0);
}

static atomic_int ready, go;
static void *worker(void *arg) {
    owner = (int)(intptr_t)arg;
    atomic_fetch_add(&ready, 1);
    while (!atomic_load(&go)) { }
    if (owner == 1) assert(!copy(2, local + 1, remote + 3001, 1024 * 1024));
    else assert(!copy(3, local2 + 97, remote2 + 3999, 1024 * 1024));
    return NULL;
}
int main(void) {
    for (size_t i = 0; i < AREA; ++i) { local[i] = (unsigned char)(i * 17 + 31); local2[i] = (unsigned char)(i * 13 + 5); }
    // The startup path runs before pthread is initialized and must also split safely.
    geometry(0, 7, 4093, 65537);
    kwrap_enable();
    const size_t lengths[] = {0, 1, 4095, 4096, 4097, 30720, 65536, 3 * 1024 * 1024 + 17};
    for (int k = 0; k < 4; ++k) {
        for (size_t i = 0; i < sizeof lengths / sizeof lengths[0]; ++i) {
            geometry(k, 0, 0, lengths[i]);
            geometry(k, 3, 4093, lengths[i]);
            geometry(k, 4095, 17, lengths[i]);
        }
        failures(k);
    }
    // Recursive SDK fallback must not deadlock or lose range checks.
    reset(); recursive = 1;
    assert(!copy(2, local + 91, remote + 4089, 30720));
    assert(!copy(3, local + 4091, remote + 5, 65536));
    reset();
    pthread_t a, b;
    assert(!pthread_create(&a, NULL, worker, (void *)(intptr_t)1));
    assert(!pthread_create(&b, NULL, worker, (void *)(intptr_t)2));
    while (atomic_load(&ready) != 2) { }
    atomic_store(&go, 1);
    assert(!pthread_join(a, NULL) && !pthread_join(b, NULL));
    assert(ncalls > 2);
    int changes = 0;
    for (int i = 1; i < ncalls; ++i) if (calls[i].owner != calls[i - 1].owner) ++changes;
    assert(changes == 1); // each entire multichunk transfer holds the mutex
    puts("PASS kernel copy guards: all four paths, both page boundaries, exact tails/canaries, zero/overflow/null, fail-fast errors, recursive fallback and concurrent serialization.");
    return 0;
}

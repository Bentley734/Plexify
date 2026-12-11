// kwrap.c (from GTA6-FM-jellyfin, same author). Copyright (C) 2026 hadobedo. GPL-3.0-or-later (see LICENSE).
// The SDK's kernel read/write primitive is process-global and not thread-safe: two threads using it at once
// left the player stuck in the kernel (state LOCK, unkillable). Every kernel_* call the player makes is routed
// through one recursive mutex (linked with -Wl,--wrap=<fn>).
//
// SDK v0.50's kernel_proc_copyin/out fallback also clamps each physical-page
// copy to the ORIGINAL total length instead of the remaining length. A transfer
// crossing a page can therefore overwrite its final tail. Confirmed in the
// shipped radio ELF's disassembly (cmp page_left,total_len; cmovae total_len).
// Keep every real call inside both address ranges' 4 KiB boundaries, which is
// conservative for the PS5's larger pages. The recursive mutex covers the whole
// transfer, including SDK fallback calls back into our kernel_copy wrappers.
// The same workaround is documented by ScriptHook VI's GPL payload/target.c.
#include <pthread.h>
#include <stdint.h>
#include <stddef.h>
#include <sys/types.h>

// libkernel_sys uses the primitive in its own start-up code, before main and before pthread is usable, so
// locking is off until main calls kwrap_enable() (the process is single-threaded until then).
static pthread_mutex_t g_km;
static volatile int g_on;
void kwrap_enable(void) {
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_km, &a);
    g_on = 1;
}
#define LOCK   int on_ = g_on; if (on_) pthread_mutex_lock(&g_km)
#define UNLOCK if (on_) pthread_mutex_unlock(&g_km)

#define COPY_PAGE ((uintptr_t)0x1000)
static int copy_range_ok(uintptr_t a, uintptr_t b, size_t n) {
    if (!n) return 1;
    return a && b && n - 1 <= UINTPTR_MAX - a && n - 1 <= UINTPTR_MAX - b;
}
static size_t copy_piece(uintptr_t a, uintptr_t b, size_t n) {
    size_t pa = (size_t)(COPY_PAGE - (a & (COPY_PAGE - 1)));
    size_t pb = (size_t)(COPY_PAGE - (b & (COPY_PAGE - 1)));
    if (n > pa) n = pa;
    if (n > pb) n = pb;
    return n;
}

int __real_kernel_copyin(const void *u, intptr_t k, size_t n);
int __real_kernel_copyout(intptr_t k, void *u, size_t n);
int __real_kernel_proc_copyin(pid_t p, const void *b, intptr_t a, size_t n);
int __real_kernel_proc_copyout(pid_t p, intptr_t a, void *b, size_t n);
uint64_t __real_kernel_getlong(intptr_t a);
intptr_t __real_kernel_get_proc(pid_t p);
int __real_kernel_get_vmem_protection(pid_t p, intptr_t a, size_t n);
int __real_kernel_set_vmem_protection(pid_t p, intptr_t a, size_t n, int prot);

int __wrap_kernel_copyin(const void *u, intptr_t k, size_t n) {
    uintptr_t src = (uintptr_t)u, dst = (uintptr_t)k;
    if (!copy_range_ok(src, dst, n)) return -1;
    LOCK; int r = 0;
    while (n) {
        size_t step = copy_piece(src, dst, n);
        r = __real_kernel_copyin((const void *)src, (intptr_t)dst, step);
        if (r) break;
        n -= step;
        if (n) { src += step; dst += step; }
    }
    UNLOCK; return r;
}
int __wrap_kernel_copyout(intptr_t k, void *u, size_t n) {
    uintptr_t src = (uintptr_t)k, dst = (uintptr_t)u;
    if (!copy_range_ok(src, dst, n)) return -1;
    LOCK; int r = 0;
    while (n) {
        size_t step = copy_piece(src, dst, n);
        r = __real_kernel_copyout((intptr_t)src, (void *)dst, step);
        if (r) break;
        n -= step;
        if (n) { src += step; dst += step; }
    }
    UNLOCK; return r;
}
int __wrap_kernel_proc_copyin(pid_t p, const void *b, intptr_t a, size_t n) {
    uintptr_t src = (uintptr_t)b, dst = (uintptr_t)a;
    if (!copy_range_ok(src, dst, n)) return -1;
    LOCK; int r = 0;
    while (n) {
        size_t step = copy_piece(src, dst, n);
        r = __real_kernel_proc_copyin(p, (const void *)src, (intptr_t)dst, step);
        if (r) break;
        n -= step;
        if (n) { src += step; dst += step; }
    }
    UNLOCK; return r;
}
int __wrap_kernel_proc_copyout(pid_t p, intptr_t a, void *b, size_t n) {
    uintptr_t src = (uintptr_t)a, dst = (uintptr_t)b;
    if (!copy_range_ok(src, dst, n)) return -1;
    LOCK; int r = 0;
    while (n) {
        size_t step = copy_piece(src, dst, n);
        r = __real_kernel_proc_copyout(p, (intptr_t)src, (void *)dst, step);
        if (r) break;
        n -= step;
        if (n) { src += step; dst += step; }
    }
    UNLOCK; return r;
}
uint64_t __wrap_kernel_getlong(intptr_t a) { LOCK; uint64_t r = __real_kernel_getlong(a); UNLOCK; return r; }
intptr_t __wrap_kernel_get_proc(pid_t p) { LOCK; intptr_t r = __real_kernel_get_proc(p); UNLOCK; return r; }
int __wrap_kernel_get_vmem_protection(pid_t p, intptr_t a, size_t n) { LOCK; int r = __real_kernel_get_vmem_protection(p, a, n); UNLOCK; return r; }
int __wrap_kernel_set_vmem_protection(pid_t p, intptr_t a, size_t n, int prot) { LOCK; int r = __real_kernel_set_vmem_protection(p, a, n, prot); UNLOCK; return r; }

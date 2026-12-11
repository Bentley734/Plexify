#ifndef FRUITYFISH_TEST_PS5_KERNEL_H
#define FRUITYFISH_TEST_PS5_KERNEL_H
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>
int kernel_proc_copyout(pid_t pid, intptr_t address, void *out, size_t size);
int kernel_proc_copyin(pid_t pid, const void *in, intptr_t address, size_t size);
#endif

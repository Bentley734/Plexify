#ifndef FRUITYFISH_TEST_USER_H
#define FRUITYFISH_TEST_USER_H
#include <sys/types.h>
#include <sys/time.h>
struct kinfo_proc { int ki_structsize; pid_t ki_pid; char ki_comm[32]; struct timeval ki_start; };
#endif

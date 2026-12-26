#pragma once
#ifdef __cplusplus
#include <direct.h>
#include <io.h>
#include <process.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>
#include <cstdint>
#include <cstring>
#ifndef SIGCONT
#define SIGCONT 18
#define SIGSTOP 19
#define SIGKILL 9
#endif
inline int kill(int, int) { return -1; }  // only used on Linux
inline time_t timegm(struct tm* t) { return _mkgmtime(t); }
#ifndef localtime_r
inline struct tm* localtime_r(const time_t* t, struct tm* o) { return localtime_s(o, t) == 0 ? o : nullptr; }
#endif
struct cpu_set_t {};
#define CPU_ZERO(s) ((void)(s))
#define CPU_SET(c, s) ((void)(c), (void)(s))
#define PRIO_PROCESS 0
inline int sched_setaffinity(int, size_t, const cpu_set_t*) { return -1; }
inline int getpriority(int, int) { return 0; }
inline int setpriority(int, int, int) { return -1; }
#endif

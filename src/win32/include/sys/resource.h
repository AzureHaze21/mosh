/* Windows shim for <sys/resource.h>: no core dumps to disable. */
#pragma once
typedef unsigned long rlim_t;
struct rlimit
{
  rlim_t rlim_cur, rlim_max;
};
#define RLIMIT_CORE 4
static inline int getrlimit( int, struct rlimit* r )
{
  r->rlim_cur = r->rlim_max = 0;
  return 0;
}
static inline int setrlimit( int, const struct rlimit* )
{
  return 0;
}

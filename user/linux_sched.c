// The preliminary LA musl exports these scheduling calls as ENOSYS stubs.
// Let the loaded libc's syscall() translate kernel errors into thread-local errno.
#define _GNU_SOURCE
#include <sched.h>
#include <unistd.h>
#include "kernel/syscall.h"

int
sched_getscheduler(pid_t pid)
{
  return syscall(LINUX_SYS_sched_getscheduler, (long)pid);
}

int
sched_getparam(pid_t pid, struct sched_param *param)
{
  return syscall(LINUX_SYS_sched_getparam, (long)pid, param);
}

int
sched_setscheduler(pid_t pid, int policy, const struct sched_param *param)
{
  return syscall(LINUX_SYS_sched_setscheduler, (long)pid, (long)policy, param);
}

int
sched_setparam(pid_t pid, const struct sched_param *param)
{
  return syscall(LINUX_SYS_sched_setparam, (long)pid, param);
}

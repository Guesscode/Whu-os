#ifndef WHU_LINUX_SYSTEM_H
#define WHU_LINUX_SYSTEM_H

#include "types.h"
#include "linux_gids.h"
#include "linux_uids.h"
struct file;
struct file_iovec;

#define LINUX_UTS_SYSNAME "Linux"
#define LINUX_UTS_RELEASE "5.10.0"
#define LINUX_UTS_VERSION "xv6 Linux ABI"

struct linux_process_info {
  int pid, ppid, pgid, sid, tgid;
  struct linux_gids gids;
  struct linux_uids uids;
  uint num_threads;
  char state, name[16];
  uint64 user_ticks, system_ticks, child_user_ticks, child_system_ticks;
  uint64 start_clock, vm_bytes, resident_pages, locked_pages;
};
int linux_process_info(int, struct linux_process_info *);
int linux_process_next(int);
int linux_task_info(int tgid, int tid, struct linux_process_info *);
int linux_task_snapshot(int tgid, int *tids);
int linux_fd_snapshot(int tgid, uchar *published);
void linux_load_tick(uint);
uint linux_system_processes(uint64 loads[3]);
uint linux_cached_pages(void);

enum { PROC_ROOT=1, PROC_PID, PROC_STAT, PROC_MEMINFO, PROC_MOUNTS,
       PROC_SELF, PROC_EXE, PROC_SYS, PROC_SYS_KERNEL, PROC_PID_MAX, PROC_STATUS,
       PROC_TASKS, PROC_TASK, PROC_TASK_STAT, PROC_TASK_COMM, PROC_COMM,
       PROC_SCHED_RR_MS, PROC_SYS_FS, PROC_PIPE_MAX_SIZE, PROC_SHMMAX, PROC_SHMMNI, PROC_SHMALL,
       PROC_FDS, PROC_MAPS, PROC_CONFIG, PROC_CPUINFO, PROC_SEM_LIMITS,
       PROC_SYSVIPC, PROC_SYSVSEM, PROC_MSGMNI, PROC_SYSVMSG, PROC_VERSION, PROC_SYSVSHM,
       PROC_KIND_END };
// Proc file contents are bounded per-open snapshots. SELF is a dynamic link;
// EXE follows the current task's pinned object, never its displayed pathname.
int linux_proc_lookup(const char*, int*, int*);
int linux_proc_is_dir(int kind);
int linux_proc_writable(int kind);
int linux_proc_exe_get(int, struct file**);
int linux_proc_exe_copy(struct file*, int);
int linux_proc_readlink(int, int, char*, uint);
int linux_proc_open(struct file*, int, int);
void linux_proc_close(struct file*);
int linux_proc_read(struct file*, uint64, int);
int linux_proc_write(struct file*, struct file_iovec **, int count, int total, long position);
int linux_proc_getdents(struct file*, uint64, uint64);
int linux_proc_stat(struct file*, uint64*, uint*, uint64*);
uint64 sys_linux_sysinfo(void);
uint64 sys_linux_syslog(void);
uint64 sys_linux_prlimit64(void);
uint64 sys_linux_getrandom(void);
// Shared bounded reader for syscall278 and the read-only random device.
int linux_random_read(int user, uint64 address, int count);
int kernel_log_read(uint64, int);
int kernel_log_size(void);
int linux_mounts_text(char *, uint);
#endif

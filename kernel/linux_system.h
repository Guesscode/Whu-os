#ifndef WHU_LINUX_SYSTEM_H
#define WHU_LINUX_SYSTEM_H

#include "types.h"
#include "linux_gids.h"
#include "linux_uids.h"
struct file;
struct file_iovec;
struct linux_dac_cred;

#define LINUX_UTS_SYSNAME "Linux"
#define LINUX_UTS_RELEASE "5.10.0"
#define LINUX_UTS_VERSION "xv6 Linux ABI"

struct linux_process_info {
  int pid, ppid, pgid, sid, tgid;
  int priority, nice;
  struct linux_gids gids;
  struct linux_uids uids;
  uint num_threads;
  char state, name[16];
  uint64 user_ticks, system_ticks, child_user_ticks, child_system_ticks;
  uint64 stat_user, stat_system, stat_child_user, stat_child_system;
  uint64 start_clock, vm_bytes, resident_pages, locked_pages;
};
int linux_process_info(int, struct linux_process_info *);
int linux_process_next(int);
int linux_task_info(int tgid, int tid, struct linux_process_info *);
int linux_task_snapshot(int tgid, int *tids);
int proc_timerslack(int tid, uint64 *cookie, uint64 *value, int write);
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
       PROC_FD, PROC_SYS_FS_INOTIFY, PROC_INOTIFY_QUEUE_LIMIT,
       PROC_SYS_KERNEL_RANDOM, PROC_RANDOM_ENTROPY_AVAIL, PROC_PAGEMAP,
       PROC_AIO_MAX_NR, PROC_TIMERSLACK, PROC_SMAPS, PROC_PRINTK,
       PROC_SYS_FS_MQUEUE, PROC_MQUEUE_LIMIT, PROC_FDINFO_DIR, PROC_FDINFO,
       PROC_MSG_NEXT_ID, PROC_SHM_NEXT_ID,
       PROC_NS_DIR, PROC_NS_USER, PROC_NS_PID, PROC_NS_UTS,
       SYSFS_ROOT, SYSFS_BLOCK, SYSFS_DISK, SYSFS_TEST_PARTITION, SYSFS_TEST_STAT,
       PROC_KIND_END };
static inline int
linux_sysfs_path(const char *path)
{
  return path[0] == '/' && path[1] == 's' && path[2] == 'y' && path[3] == 's' &&
         (!path[4] || path[4] == '/');
}

static inline int
linux_virtual_path(const char *path)
{
  if (path[0] != '/') return 0;
  if (path[1] == 'p')
    return path[2] == 'r' && path[3] == 'o' && path[4] == 'c' &&
           (!path[5] || path[5] == '/');
  return linux_sysfs_path(path);
}

static inline int
linux_sysfs_kind(int kind)
{
  return (uint)(kind - SYSFS_ROOT) <= SYSFS_TEST_STAT - SYSFS_ROOT;
}

static inline int
linux_proc_namespace(int kind)
{
  return (uint)(kind - PROC_NS_USER) <= PROC_NS_UTS - PROC_NS_USER;
}
// Proc file contents are bounded per-open snapshots. SELF is a dynamic link;
// EXE follows the current task's pinned object, never its displayed pathname.
int linux_proc_lookup(const char*, int*, int*);
struct linux_proc_fd_ref {
  struct file *file;
  int pid, fd;
  int ext4_missing; // final component only, valid under namespace lock
};
int linux_proc_lookup_fdref(const char *, int *, int *, struct linux_proc_fd_ref *);
struct file *linux_proc_fd_get(int, int);
int linux_resolve_at_fdref(int, const char *, char *, int, uint,
                           const struct linux_dac_cred *, struct linux_proc_fd_ref *);
int linux_proc_is_dir(int kind);
int linux_proc_writable(int kind);
int linux_proc_exe_get(int, struct file**);
int linux_proc_exe_copy(struct file*, int);
int linux_proc_file_readlink(struct file*, char*, uint);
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
int kernel_log_console(int action, int level);
void kernel_log_levels(uint levels[4], int count);
int linux_mounts_text(char *, uint);

// File I/O returns this internal result after a limit check. The syscall
// publishes SIGXFSZ only once, after dropping the filesystem locks.
#define LINUX_EFSIZE_LIMIT 515
uint64 linux_fsize_current(void);
long linux_fsize_result(long);

static inline int
linux_fsize_write_count(uint64 limit, uint64 position, uint count)
{
  if (!count || limit == ~0UL) return count;
  if (position >= limit) return -LINUX_EFSIZE_LIMIT;
  uint64 remaining = limit - position;
  return count > remaining ? remaining : count;
}

static inline int
linux_fsize_grow(uint64 limit, uint64 current, uint64 requested)
{
  return requested > current && requested > limit ? -LINUX_EFSIZE_LIMIT : 0;
}
#endif

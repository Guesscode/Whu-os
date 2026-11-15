#ifndef WHU_LINUX_SYSTEM_H
#define WHU_LINUX_SYSTEM_H

#include "types.h"
struct file;

struct linux_process_info {
  int pid, ppid;
  char state, name[16];
  uint64 user_ticks, system_ticks, child_user_ticks, child_system_ticks;
  uint64 start_clock, vm_bytes, resident_pages;
};
int linux_process_info(int, struct linux_process_info *);
int linux_process_next(int);
void linux_load_tick(uint);
uint linux_system_processes(uint64 loads[3]);
uint linux_cached_pages(void);

// Virtual proc entries: 1=root, 2=PID directory, 3=PID stat, 4=meminfo,
// 5=mounts. Contents are bounded per-open snapshots of the real data source.
int linux_proc_lookup(const char*, int*, int*);
int linux_proc_open(struct file*, int, int);
int linux_proc_read(struct file*, uint64, int);
int linux_proc_getdents(struct file*, uint64, uint64);
int linux_proc_stat(struct file*, uint64*, uint*, uint64*);
uint64 sys_linux_sysinfo(void);
uint64 sys_linux_syslog(void);
uint64 sys_linux_prlimit64(void);
uint64 sys_linux_getrandom(void);
int kernel_log_read(uint64, int);
int kernel_log_size(void);
int linux_mounts_text(char *, uint);
#endif

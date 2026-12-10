#ifndef WHU_LINUX_PERF_H
#define WHU_LINUX_PERF_H

struct proc;
struct file;
struct file_iovec;
struct linux_perf_event;

uint64 sys_linux_perf_event_open(void);
struct proc *proc_perf_target(int tid, int *error);
int linux_perf_detach_locked(struct proc *p);
void linux_perf_close(struct linux_perf_event *event);
int linux_perf_poll(struct linux_perf_event *event);
int linux_perf_ioctl(struct linux_perf_event *event, uint request, uint64 arg);
long linux_perf_read(struct linux_perf_event *event, struct file_iovec **pages, int count, int bytes);

#endif

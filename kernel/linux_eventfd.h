#ifndef WHU_LINUX_EVENTFD_H
#define WHU_LINUX_EVENTFD_H

struct file;
struct file_iovec;
struct linux_eventfd;

uint64 sys_linux_eventfd2(void);
void linux_eventfd_close(struct linux_eventfd *);
int linux_eventfd_poll(struct linux_eventfd *);
long linux_eventfd_vector(struct file *, struct file_iovec **, int, int, int);

#endif

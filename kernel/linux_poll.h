#ifndef WHU_LINUX_POLL_H
#define WHU_LINUX_POLL_H

#include "types.h"

// Linux asm-generic poll bits, shared by ppoll and backend readiness probes.
#define LINUX_POLLIN     0x001
#define LINUX_POLLPRI    0x002
#define LINUX_POLLOUT    0x004
#define LINUX_POLLERR    0x008
#define LINUX_POLLHUP    0x010
#define LINUX_POLLNVAL   0x020
#define LINUX_POLLRDNORM 0x040
#define LINUX_POLLRDBAND 0x080
#define LINUX_POLLWRNORM 0x100
#define LINUX_POLLWRBAND 0x200
#define LINUX_POLLRDHUP  0x2000

struct file;

// Snapshot all ready bits; the caller applies the requested event mask.
// The backend holds its own readiness lock and does not sleep for I/O.
int filepoll(struct file *);
uint64 sys_linux_ppoll(void);
uint64 sys_linux_pselect6(void);

#endif

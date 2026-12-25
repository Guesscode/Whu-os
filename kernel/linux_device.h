#ifndef WHU_LINUX_DEVICE_H
#define WHU_LINUX_DEVICE_H

#include "types.h"

// Native device numbers; console/tty retain the existing major 1, minor 0.
#define LINUX_DEVICE_NULL 2
#define LINUX_DEVICE_RTC 3
#define LINUX_DEVICE_ZERO 5
#define LINUX_DEVICE_URANDOM 6
#define LINUX_RTC_RD_TIME 0x80247009U
#define LINUX_RTC_SET_TIME 0x4024700aU

// Call once during device initialization, before publishing device nodes.
void linux_device_init(void);
struct proc;
int linux_device_user_ready(struct proc *, int);

// Convert a Linux-encoded character rdev to a supported native slot or errno.
int linux_device_from_rdev(uint rdev);

// access is Linux O_ACCMODE (0/1/2); generic flag validation stays in open /
// F_SETFL. The caller passes the actual inode major/minor, never a path guess.
int linux_device_check(int major, int minor, int access, uint flags);
int linux_device_poll(int major, int minor);

// Linux ioctl cmd is 32 bits, including when RV sign-extends its raw register.
// A validated fd is required. Unknown requests return ENOTTY without touching
// user_address. RTC requests use the nine-int Linux rtc_time layout.
int linux_device_ioctl(int major, int minor, uint request, uint64 user_address);

#endif

#ifndef WHU_LWEXT4_ERRNO_H
#define WHU_LWEXT4_ERRNO_H

#define WHU_LWEXT4_EBUSY 16
#define WHU_LWEXT4_ETXTBSY 26

/* Convert one positive errno from pinned lwext4 to the Linux negative errno
 * convention used by WHU syscall consumers. Unknown library errors are EIO. */
int whu_lwext4_to_linux_errno(int library_error);

#endif

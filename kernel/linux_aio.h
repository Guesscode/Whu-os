#ifndef WHU_LINUX_AIO_H
#define WHU_LINUX_AIO_H

#include "types.h"

struct mm_context;
void linux_aio_release_mm(struct mm_context *);
uint linux_aio_max_events(void);
uint64 sys_linux_io_setup(void);
uint64 sys_linux_io_destroy(void);
uint64 sys_linux_io_submit(void);
uint64 sys_linux_io_cancel(void);
uint64 sys_linux_io_getevents(void);

#endif

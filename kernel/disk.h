#ifndef WHU_DISK_H
#define WHU_DISK_H

#include "types.h"

// Auxiliary disk role, independent of its platform transport index. The
// official test disk belongs to virtio_ro and is not accessible through here.
#define DISK_WHOLE  0U
#define DISK_NATIVE 1U
#define DISK_FAT    2U
#define DISK_SECTOR_SIZE 512U

// Call once in a sleepable process context before the native fs reads its
// superblock. Accepts two bounded, non-overlapping MBR primary partitions:
// p1 type 0x7f (native), p2 type 0x0e (FAT16 LBA); no extended/GPT partitions.
int disk_partitions_init(void);
int disk_capacity(uint minor, uint64 *bytes);
// Returns 0/1 for a valid disk slice, or a negative errno.
int disk_readonly(uint minor);
// Kernel byte buffers; unaligned offsets/lengths are supported. Returns 0 on
// a complete transfer or a negative errno. On error reads may contain a prefix
// and writes may already have reached earlier sectors; there is no rollback.
// The owner serializes sector read-modify-write against native buffer I/O.
int disk_read(uint minor, uint64 offset, void *data, uint length);
int disk_write(uint minor, uint64 offset, const void *data, uint length);
// Flush the device's volatile write cache, or return -95 if unavailable.
int disk_flush(uint minor);

#endif

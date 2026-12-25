#ifndef WHU_DISK_H
#define WHU_DISK_H

#include "types.h"

// Auxiliary disk role, independent of its platform transport index. The
// official test disk belongs to virtio_ro and is not accessible through here.
#define DISK_WHOLE  0U
#define DISK_NATIVE 1U
#define DISK_FAT    2U
#define DISK_EXT4   3U
#define DISK_TEST   4U
#define DISK_SECTOR_SIZE 512U

// Call once in a sleepable process context before the native fs reads its
// superblock. Accepts bounded, non-overlapping MBR primary partitions:
// p1 native, p2 FAT16, optional p3 ext4 and optional p4 test volume.
int disk_partitions_init(void);
int disk_capacity(uint minor, uint64 *bytes);
struct disk_io_stats {
  uint64 requests, sectors, ticks;
};
int disk_test_stats(struct disk_io_stats *reads, struct disk_io_stats *writes);
// Returns 0/1 for a valid disk slice, or a negative errno.
int disk_readonly(uint minor);
int disk_set_readonly(uint minor, int readonly);
int disk_get_readahead(uint minor, uint64 *sectors);
int disk_set_readahead(uint minor, uint64 sectors);
// Kernel byte buffers; unaligned offsets/lengths are supported. Returns 0 on
// a complete transfer or a negative errno. On error reads may contain a prefix
// and writes may already have reached earlier sectors; there is no rollback.
// The owner serializes sector read-modify-write against native buffer I/O.
int disk_read(uint minor, uint64 offset, void *data, uint length);
// Mounted ext4 callers may retain aligned page reads for a later demand read.
int disk_prefetch_read(uint minor, uint64 offset, void *data, uint length);
int disk_write(uint minor, uint64 offset, const void *data, uint length);
// A mapped page may match a completed write before the next sync.
// Changed bytes retain synchronous submission.
int disk_mapped_write(uint minor, uint64 offset, const void *data, uint length);
// Optional buffered writes on a mounted p3. Media errors may arrive during
// pressure drain or sync. Other write callers retain synchronous submission.
// Returns true only when the leased slice has an active writeback window.
int disk_enable_writeback(uint minor);
int disk_buffered_write(uint minor, uint64 offset, const void *data, uint length);
// A filesystem lease excludes raw writes, including descriptors opened before
// mount. Claim/release and raw-write permission share the device IO lock.
int disk_claim(uint minor, int writable);
void disk_release(uint minor);
int disk_raw_write(uint minor, uint64 offset, const void *data, uint length);
// Flush the device's volatile write cache, or return -95 if unavailable.
int disk_flush(uint minor);
int disk_waiting(void);

#endif

#ifndef WHU_LWEXT4_ADMISSION_H
#define WHU_LWEXT4_ADMISSION_H

#include <stdbool.h>
#include <stdint.h>
#include <ext4_types.h>

/* Returns 0 for a supported writable feature profile.
 * Returns a positive ext4 errno on malformed, dirty, or unverified images. */
int whu_lwext4_admit_writable(const struct ext4_sblock *sb,
                             uint64_t device_bytes, bool allow_ext_attr,
                             uint32_t *block_size_out);

#endif

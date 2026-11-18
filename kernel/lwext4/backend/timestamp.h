#ifndef WHU_LWEXT4_TIMESTAMP_H
#define WHU_LWEXT4_TIMESTAMP_H

#include <stdint.h>

/* Decode ext4's i_*time + i_*time_extra pair into seconds and nanoseconds. */
int whu_lwext4_decode_ext4_timestamp(uint32_t seconds_low,
                                     uint32_t extra_le,
                                     uint64_t *seconds,
                                     uint32_t *nanoseconds);

#endif

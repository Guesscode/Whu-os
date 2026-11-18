#include "timestamp.h"
#include <ext4_errno.h>
#include <ext4_misc.h>

int
whu_lwext4_decode_ext4_timestamp(uint32_t seconds_low, uint32_t extra_le,
                                 uint64_t *seconds, uint32_t *nanoseconds)
{
  uint32_t extra, nsec;
  if (!seconds || !nanoseconds) return EINVAL;
  extra = to_le32(extra_le);
  nsec = extra & 0x3fffffffU;
  if (nsec >= 1000000000U) return EIO;
  *seconds = ((uint64_t)(extra >> 30) << 32) | seconds_low;
  *nanoseconds = nsec;
  return EOK;
}

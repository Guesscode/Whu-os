#include "timestamp.h"
#include <ext4_errno.h>
#include <ext4_misc.h>

int
whu_lwext4_decode_ext4_timestamp(uint32_t seconds_low, uint32_t extra_le,
                                 int64_t *seconds, uint32_t *nanoseconds)
{
  uint32_t extra, nsec;
  if (!seconds || !nanoseconds) return EINVAL;
  extra = to_le32(extra_le);
  nsec = extra >> 2;
  if (nsec >= 1000000000U) return EIO;
  *seconds = (int32_t)seconds_low + ((int64_t)(extra & 3U) << 32);
  *nanoseconds = nsec;
  return EOK;
}

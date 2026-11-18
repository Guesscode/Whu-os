#include "errno.h"
#include <ext4_errno.h>

int
whu_lwext4_to_linux_errno(int error)
{
  switch (error) {
  case 0: return 0;
  case EPERM: return -1;
  case ENOENT: return -2;
  case EIO: return -5;
  case ENXIO: return -6;
  case E2BIG: return -7;
  case ENOMEM: return -12;
  case EACCES: return -13;
  case EFAULT: return -14;
  case EEXIST: return -17;
  case WHU_LWEXT4_EBUSY: return -16;
  case ENODEV: return -19;
  case ENOTDIR: return -20;
  case EISDIR: return -21;
  case EINVAL: return -22;
  case EFBIG: return -27;
  case ENOSPC: return -28;
  case EROFS: return -30;
  case EMLINK: return -31;
  case ERANGE: return -34;
  case ENOTEMPTY: return -39;
  case WHU_LWEXT4_ETXTBSY: return -26;
  case ENODATA: return -61;
  case ENOTSUP: return -95;
  default: return -5;
  }
}

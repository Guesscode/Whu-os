/* Only the format macros consumed by this pinned source, for LP64. */
#ifndef WHU_LWEXT4_INTTYPES_H
#define WHU_LWEXT4_INTTYPES_H
#include <stdint.h>
_Static_assert(sizeof(long) == 8 && sizeof(int) == 4, "lwext4 port requires LP64");
#define PRId32 "d"
#define PRIu16 "u"
#define PRIu32 "u"
#define PRIx32 "x"
#define PRId64 "ld"
#define PRIu64 "lu"
#endif

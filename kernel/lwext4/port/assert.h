#ifndef WHU_LWEXT4_ASSERT_H
#define WHU_LWEXT4_ASSERT_H
_Noreturn void whu_lwext4_assert_fail(const char *, const char *, unsigned);
#define assert(expr) ((expr) ? (void)0 : whu_lwext4_assert_fail(#expr, __FILE__, __LINE__))
#endif

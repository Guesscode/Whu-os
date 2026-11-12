// Linux ABI checks for bounded writable names; no libc or test-image aliases.
#include "syscall_arch.h"
typedef unsigned long word;

#if defined(__loongarch__)
__asm__(".global _start\n_start:\n b names_entry\n");
#else
__asm__(".global _start\n_start:\n tail names_entry\n");
#endif

static long
call4(word number, word x0, word x1, word x2, word x3)
{
  register word a0 asm(UREG("a0")) = x0, a1 asm(UREG("a1")) = x1;
  register word a2 asm(UREG("a2")) = x2, a3 asm(UREG("a3")) = x3;
  register word a7 asm(UREG("a7")) = number;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3), "r"(a7)
               : "memory");
  return a0;
}

static void
print(const char *s)
{
  word n = 0;
  while (s[n]) n++;
  call4(64, 1, (word)s, n, 0);
}

static void __attribute__((noreturn))
finish(int status)
{
  call4(93, status, 0, 0, 0);
  for (;;) {}
}

static void
check(int ok, const char *what)
{
  if (!ok) {
    print("linux_names: FAIL "); print(what); print("\n");
    finish(1);
  }
}

static long
openat(int dirfd, const char *name, int flags)
{
  return call4(56, dirfd, (word)name, flags, 0600);
}

static void
closefd(long fd)
{
  check(call4(57, fd, 0, 0, 0) == 0, "close");
}

static int
equal(const char *a, const char *b)
{
  while (*a && *a == *b) { a++; b++; }
  return *a == *b;
}

static void
read_marker(int dirfd, const char *name, char expected)
{
  char c = 0;
  long fd = openat(dirfd, name, 0);
  check(fd >= 0, "reopen full name");
  check(call4(63, fd, (word)&c, 1, 0) == 1 && c == expected, "distinct contents");
  closefd(fd);
}

struct linux_dirent64 {
  word ino;
  long off;
  unsigned short reclen;
  unsigned char type;
  char name[];
};

void __attribute__((noreturn))
names_entry(void)
{
  enum { AT_FDCWD = -100, LIMIT = 62, CREATE_EXCL_RDWR = 0xc2 };
  char first[LIMIT + 1], second[LIMIT + 1], longer[LIMIT + 2], absolute[128];
  const char *directory = "/names_test";
  for (int i = 0; i < LIMIT; i++) first[i] = second[i] = longer[i] = 'a';
  first[LIMIT] = second[LIMIT] = 0;
  second[LIMIT - 1] = 'b';
  longer[LIMIT] = 'x'; longer[LIMIT + 1] = 0;
  check(call4(34, AT_FDCWD, (word)directory, 0700, 0) == 0, "mkdirat");
  long dirfd = openat(AT_FDCWD, directory, 0x10000);
  check(dirfd >= 0, "directory fd");
  long firstfd = openat(dirfd, first, CREATE_EXCL_RDWR);
  check(firstfd >= 0, "62-byte name");
  check(call4(64, firstfd, (word)"A", 1, 0) == 1, "write first");
  check(openat(firstfd, "child", CREATE_EXCL_RDWR) == -20, "non-directory fd");
  closefd(firstfd);
  long secondfd = openat(dirfd, second, CREATE_EXCL_RDWR);
  check(secondfd >= 0, "distinct final byte");
  check(call4(64, secondfd, (word)"B", 1, 0) == 1, "write second");
  closefd(secondfd);
  long basicfd = openat(dirfd, "test_openat.txt", CREATE_EXCL_RDWR);
  check(basicfd >= 0, "15-byte name");
  closefd(basicfd);

  check(openat(dirfd, first, CREATE_EXCL_RDWR) == -17, "O_EXCL");
  check(openat(dirfd, longer, CREATE_EXCL_RDWR) == -36, "63-byte name rejected");
  check(call4(35, dirfd, (word)longer, 0, 0) == -36, "overlong unlink rejected");
  check(openat(-1, first, CREATE_EXCL_RDWR) == -9, "invalid dirfd");
  read_marker(dirfd, first, 'A');
  read_marker(dirfd, second, 'B');

  int prefix = 0;
  while (directory[prefix]) { absolute[prefix] = directory[prefix]; prefix++; }
  absolute[prefix++] = '/';
  for (int i = 0; i <= LIMIT; i++) absolute[prefix + i] = first[i];
  read_marker(-1, absolute, 'A'); // An absolute name ignores dirfd.
  read_marker(AT_FDCWD, absolute + 1, 'A');

  word storage[128];
  int seen_first = 0, seen_second = 0, seen_basic = 0;
  for (;;) {
    long n = call4(61, dirfd, (word)storage, sizeof(storage), 0);
    check(n >= 0 && n <= sizeof(storage), "getdents64");
    if (!n) break;
    for (long off = 0; off < n;) {
      struct linux_dirent64 *d = (void *)((char *)storage + off);
      check(n - off >= 24 && d->reclen >= 24 && !(d->reclen & 7) &&
            d->reclen <= n - off, "directory record bounds");
      int terminated = 0;
      for (int j = 0; j < d->reclen - 19; j++)
        if (!d->name[j]) { terminated = 1; break; }
      check(terminated, "directory name termination");
      seen_first += equal(d->name, first);
      seen_second += equal(d->name, second);
      seen_basic += equal(d->name, "test_openat.txt");
      off += d->reclen;
    }
  }
  check(seen_first == 1 && seen_second == 1 && seen_basic == 1, "complete names");
  check(call4(35, dirfd, (word)first, 0, 0) == 0, "unlink first");
  check(call4(35, dirfd, (word)second, 0, 0) == 0, "unlink second");
  check(call4(35, dirfd, (word)"test_openat.txt", 0, 0) == 0, "unlink basic");
  closefd(dirfd);
  check(call4(35, AT_FDCWD, (word)directory, 0x200, 0) == 0, "rmdir");
  print("linux_names: PASS names/openat/getdents64\n");
  finish(0);
}

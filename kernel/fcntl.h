#define O_RDONLY 0x000
#define O_WRONLY 0x001
#define O_RDWR   0x002
#define O_CREATE 0x200
#define O_TRUNC  0x400

// asm-generic Linux open flags; native xv6 values above remain unchanged.
#define LINUX_O_LARGEFILE 0x08000
#define LINUX_O_CLOEXEC   0x80000
#define LINUX_O_APPEND    0x00400
#define LINUX_O_TRUNC     0x00200
#define LINUX_O_NONBLOCK  0x00800
#define LINUX_O_DIRECT    0x04000
#define LINUX_O_NOATIME   0x40000
#define LINUX_O_PATH      0x200000

#define LINUX_RESOLVE_NO_XDEV       0x01
#define LINUX_RESOLVE_NO_MAGICLINKS 0x02
#define LINUX_RESOLVE_NO_SYMLINKS   0x04
#define LINUX_RESOLVE_BENEATH       0x08
#define LINUX_RESOLVE_IN_ROOT       0x10
#define LINUX_RESOLVE_CACHED        0x20

#define LINUX_AT_FDCWD (-100)
#define LINUX_AT_SYMLINK_NOFOLLOW 0x100
#define LINUX_AT_EMPTY_PATH 0x1000

#define LINUX_F_GETLK      5
#define LINUX_F_SETLK      6
#define LINUX_F_SETLKW     7
#define LINUX_F_OFD_GETLK  36
#define LINUX_F_OFD_SETLK  37
#define LINUX_F_OFD_SETLKW 38
#define LINUX_F_SETPIPE_SZ 1031
#define LINUX_F_GETPIPE_SZ 1032
#define LINUX_PIPE_MAX_SIZE (1024 * 1024)

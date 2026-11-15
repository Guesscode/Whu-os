#define O_RDONLY 0x000
#define O_WRONLY 0x001
#define O_RDWR   0x002
#define O_CREATE 0x200
#define O_TRUNC  0x400

// asm-generic Linux open flags; native xv6 values above remain unchanged.
#define LINUX_O_LARGEFILE 0x08000
#define LINUX_O_CLOEXEC   0x80000
#define LINUX_O_APPEND    0x00400
#define LINUX_O_NONBLOCK  0x00800

#define LINUX_PID_MAX (4 * 1024 * 1024) // Exclusive Linux LP64 PID limit.
#define NPROC       512               // maximum number of tasks
#ifndef NCPU
#define NCPU        8                 // profile may override the CPU capacity
#endif
#define NOFILE      256               // open file descriptors per process
#define NFILE       512               // open file descriptions per system
#define NINODE      50                // maximum number of active i-nodes
#define NDEV        10                // maximum major device number
#define ROOTDEV     1                 // device number of file system root disk
#define MAXARG      32                // max exec arguments
#define MAXOPBLOCKS 10                // max # of blocks any FS op writes
#define LOGBLOCKS   (MAXOPBLOCKS * 3) // max data blocks in on-disk log
#define NBUF        (MAXOPBLOCKS * 3) // size of disk block cache
#define FSSIZE      2000              // size of file system in blocks
#define MAXPATH     128               // maximum file path name
#define USERSTACK   1                 // user stack pages

#define LINUX_USERSTACK 128            // 512 KiB: libcbench has 260 KiB stack frames

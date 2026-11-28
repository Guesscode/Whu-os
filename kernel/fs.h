// On-disk file system format.
// Both the kernel and user programs use this header file.

#define ROOTINO 1    // root i-number
#define BSIZE   1024 // block size

// Disk layout:
// [ boot block | super block | log | inode blocks |
//                                          free bit map | data blocks]
//
// mkfs computes the super block and builds an initial file system. The
// super block describes the disk layout:
struct superblock {
  uint magic;      // Must be FSMAGIC
  uint size;       // Size of file system image (blocks)
  uint nblocks;    // Number of data blocks
  uint ninodes;    // Number of inodes.
  uint nlog;       // Number of log blocks
  uint logstart;   // Block number of first log block
  uint inodestart; // Block number of first inode block
  uint bmapstart;  // Block number of first free map block
};

// v2 enlarged directory entries; v3 persists mode and nanosecond timestamps.
// Old inode layouts must never be interpreted as the current format.
#define FSMAGIC_V1 0x10203040
#define FSMAGIC_V2 0x10203041
#define FSMAGIC    0x10203042

#define INODE_TIME_ATIME 1
#define INODE_TIME_MTIME 2
#define INODE_TIME_CTIME 4

#define NDIRECT   12
#define NINDIRECT (BSIZE / sizeof(uint))
#define MAXFILE   (NDIRECT + NINDIRECT)
#define NLINK_MAX 32767 // nlink is a short; refuse links past its maximum

// On-disk inode structure
struct dinode {
  short type;              // File type
  short major;             // Major device number (T_DEVICE only)
  short minor;             // Minor device number (T_DEVICE only)
  short nlink;             // Number of links to inode in file system
  ushort mode;             // Permission bits; file type remains separate
  ushort time_valid;       // INODE_TIME_*: zero epoch may be a valid timestamp
  uint size;               // Size of file (bytes)
  uint64 atime, mtime, ctime; // Signed seconds stored as their 64-bit bit pattern
  uint atime_ns, mtime_ns, ctime_ns;
  uint addrs[NDIRECT + 1]; // Data block addresses
  uint uid, gid;           // First two reserved words in earlier v3 images (root:root).
  uint reserved[4];
};
_Static_assert(sizeof(struct dinode) == 128, "native v3 inode format");
_Static_assert(BSIZE % sizeof(struct dinode) == 0, "whole inodes per block");
_Static_assert(__builtin_offsetof(struct dinode, mode) == 8, "inode mode offset");
_Static_assert(__builtin_offsetof(struct dinode, size) == 12, "inode size offset");
_Static_assert(__builtin_offsetof(struct dinode, atime) == 16, "inode time offset");
_Static_assert(__builtin_offsetof(struct dinode, atime_ns) == 40, "inode ns offset");
_Static_assert(__builtin_offsetof(struct dinode, addrs) == 52, "inode blocks offset");
_Static_assert(__builtin_offsetof(struct dinode, uid) == 104, "inode uid offset");
_Static_assert(__builtin_offsetof(struct dinode, gid) == 108, "inode gid offset");

// Inodes per block.
#define IPB (BSIZE / sizeof(struct dinode))

// Block containing inode i
#define IBLOCK(i, sb) ((i) / IPB + sb.inodestart)

// Bitmap bits per block
#define BPB (BSIZE * 8)

// Block of free map containing bit for block b
#define BBLOCK(b, sb) ((b) / BPB + sb.bmapstart)

// Directory is a file containing a sequence of dirent structures.
#define DIRSIZ 62

// The name field may have DIRSIZ characters and not end in a NUL
// character.
struct dirent {
  ushort inum;
  char name[DIRSIZ] __attribute__((nonstring));
};
_Static_assert(sizeof(struct dirent) == 64, "native directory entry format");

struct native_space {
  uint64 blocks, free_blocks, inodes, free_inodes;
};

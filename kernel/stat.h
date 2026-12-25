#define T_DIR    1 // Directory
#define T_FILE   2 // File
#define T_DEVICE 3 // Device
#define T_SYMLINK 4 // Linux namespace symbolic link stored on the native disk
#define T_BLOCK 5 // Real block-device node (major/minor selects a disk slice)
#define T_FIFO  6 // Linux named pipe
#define T_SOCKET 7 // UNIX pathname socket inode

struct stat {
  int dev;     // File system's disk device
  uint ino;    // Inode number
  short type;  // Type of file
  short nlink; // Number of links to file
  uint64 size; // Size of file in bytes
};

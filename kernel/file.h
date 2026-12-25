#include "param.h"
#include "ext4_ro.h"
#include "fat16.h"
#include "ext4_rw.h"
struct linux_mount;
struct linux_memfd;
struct task_group;

#define EXT4_UNLINKED_PARENT_GONE (~0U)

struct file {
  enum { FD_NONE, FD_PIPE, FD_INODE, FD_DEVICE, FD_EXT4, FD_PROC, FD_FAT, FD_EXT4_RW,
         FD_SOCKET, FD_EPOLL, FD_TIMERFD, FD_EVENTFD, FD_PIDFD, FD_MEMFD, FD_INOTIFY, FD_SIGNALFD, FD_FSCONTEXT, FD_PERF, FD_MOUNT, FD_MQUEUE } type;
  int ref; // reference count
  uint64 generation; // current lifetime of the file table slot
  union {
    struct linux_fscontext *fscontext;
    struct ext4_rw_mount *mount_object;
  };
  struct linux_epoll *epoll;
  char readable;
  char writable;
  char path_only; // Immutable after the file is published in a descriptor slot.
  uint status_flags; // Atomic snapshot; ftable.lock serializes F_SETFL updates.
  uint ofd_record_count; // Linux OFD byte-range and flock records; record lock table.
  struct linux_timerfd *timerfd;
  struct linux_perf_event *perf;
  union {
    struct linux_eventfd *eventfd;
    struct linux_mqueue *mqueue;
  };
  uint64 signalfd_mask; // Shared by dup/fork, interpreted against the reader's pending signals.
  struct linux_memfd *memfd;
  struct linux_inotify *inotify;
  struct task_group *pidfd_group;
  struct linux_socket *socket; // FD_SOCKET; owned by the open description
  struct pipe *pipe; // FD_PIPE
  uint synthetic_gid; // Inode group of a socket or unnamed pipe.
  uint64 fifo_hup_generation; // Last writer seen by an unpaired nonblocking FIFO open.
  struct inode *ip;  // Native inode, including native devices and named pipes.
  int special_kind, special_pid; // FD_PROC
  int proc_link_fd;              // A proc fd link names a live descriptor slot.
  uint proc_link_mode;
  uint ext4_unlinked_parent; // Zero for an attached dentry.
  char *special_data;
  uint special_size;
  struct linux_mount *mount;
  struct fat16_node fat_node;
  struct ext4_rw_handle *rw_handle;
  struct ext4_rw_mount *rw_mount;
  struct ext4_rw_stat rw_stat;
  uint64 off;        // Shared open-description position; nonnegative signed off_t.
  short major;       // FD_DEVICE
  struct ext4_ro_volume ext4_volume;
  struct ext4_ro_inode ext4_inode;
  int ext4_dir_valid;
  struct sleeplock ext4_lock; // serializes inode/ext4 offset, seek and vector I/O
  char linux_path[MAXPATH];   // canonical path for Linux directory descriptors
};

// Bounded kernel snapshot of user iovecs; four pages cover Linux IOV_MAX.
#define FILE_IOV_MAX 1024
#define FILE_IOV_PER_PAGE 256
struct file_iovec {
  uint64 base, len;
};

static inline struct file_iovec *
file_iov_at(struct file_iovec **pages, int index)
{
  return &pages[index / FILE_IOV_PER_PAGE][index % FILE_IOV_PER_PAGE];
}

#define major(dev)  ((dev) >> 16 & 0xFFFF)
#define minor(dev)  ((dev) & 0xFFFF)
#define mkdev(m, n) ((uint)((m) << 16 | (n)))

// in-memory copy of an inode
struct inode {
  uint dev;              // Device number
  uint inum;             // Inode number
  int ref;               // Reference count
  struct sleeplock lock; // protects everything below here
  int valid;             // inode has been read from disk?
  uint mmap_refs;        // VMA and sync-cache references; inode sleeplock

  short type; // copy of disk inode
  short major;
  short minor;
  short nlink;
  ushort mode, time_valid;
  uint uid, gid;
  uint size;
  uint64 atime, mtime, ctime;
  uint atime_ns, mtime_ns, ctime_ns;
  uint addrs[NDIRECT + 1];
};

static inline int
file_device_minor(const struct file *f)
{
  // Ext4-backed character devices pin their inode through rw_handle.
  return f->ip ? f->ip->minor : 0;
}

// map major device number to device functions.
struct devsw {
  int (*read)(int, uint64, int);
  int (*write)(int, uint64, int);
};

extern struct devsw devsw[];

uint64 file_generation(struct file *);
struct file *filedup_live(struct file *, uint64);
int pipepoll_sequence(struct file *, uint64 *);

#define CONSOLE 1

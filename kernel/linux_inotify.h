#ifndef WHU_LINUX_INOTIFY_H
#define WHU_LINUX_INOTIFY_H
#include "types.h"

struct file;
struct linux_inotify;

enum { LINUX_INOTIFY_MAX_QUEUED_EVENTS = 512 };

enum {
  LINUX_IN_ACCESS = 0x001, LINUX_IN_MODIFY = 0x002, LINUX_IN_ATTRIB = 0x004,
  LINUX_IN_CLOSE_WRITE = 0x008, LINUX_IN_CLOSE_NOWRITE = 0x010,
  LINUX_IN_OPEN = 0x020, LINUX_IN_MOVED_FROM = 0x040, LINUX_IN_MOVED_TO = 0x080,
  LINUX_IN_CREATE = 0x100, LINUX_IN_DELETE = 0x200, LINUX_IN_DELETE_SELF = 0x400,
  LINUX_IN_MOVE_SELF = 0x800, LINUX_IN_UNMOUNT = 0x2000, LINUX_IN_Q_OVERFLOW = 0x4000,
  LINUX_IN_IGNORED = 0x8000, LINUX_IN_ONLYDIR = 0x01000000,
  LINUX_IN_DONT_FOLLOW = 0x02000000, LINUX_IN_EXCL_UNLINK = 0x04000000,
  LINUX_IN_MASK_CREATE = 0x10000000, LINUX_IN_MASK_ADD = 0x20000000,
  LINUX_IN_ISDIR = 0x40000000, LINUX_IN_ONESHOT = 0x80000000,
};

void linux_inotify_init(void);
uint64 sys_linux_inotify_init1(void);
uint64 sys_linux_inotify_add_watch(void);
uint64 sys_linux_inotify_rm_watch(void);
void linux_inotify_close(struct linux_inotify *);
int linux_inotify_poll(struct linux_inotify *);
int linux_inotify_unread(struct linux_inotify *);
long linux_inotify_read(struct file *, uint64, int);

int linux_inotify_active(void);
int linux_inotify_watch(struct linux_inotify *, uint64, uint, uint, uint);
struct linux_inotify_watch_info {
  uint wd, inode, device, mask;
};
// Copy the currently installed watches to a caller-owned page.
uint linux_inotify_snapshot(struct linux_inotify *, struct linux_inotify_watch_info *);
void linux_inotify_event(uint64, uint, uint, uint, const char *);
void linux_inotify_unlinked_event(uint64, uint, uint, const char *);
void linux_inotify_forget(uint64, uint, uint);
uint linux_inotify_cookie(void);
#endif

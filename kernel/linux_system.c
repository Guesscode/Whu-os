#include "types.h"
#include "arch.h"
#include "defs.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "fcntl.h"
#include "proc.h"
#include "page.h"
#include "boot/boot.h"
#include "linux_system.h"
#include "linux_aio.h"
#include "linux_inotify.h"
#include "linux_itimer.h"
#include "virtio_ro.h"
#include "disk.h"
#include "linux_mount.h"
#include "linux_shm.h"
#include "linux_sem.h"
#include "linux_msg.h"
#include "linux_mqueue.h"
#include "linux_signal.h"
#include "memlayout.h"
#include "mm.h"

uint64 sys_linux_sync(void)
{
  int result=linux_mmap_sync_all();
  log_sync();
  int rc=ext4_rw_sync_all();if(!result)result=rc;
  // FAT has no delayed metadata cache. The common device flush also covers
  // its completed writes and the native journal's completed transactions.
  rc=linux_block_sync(DISK_FAT);if(rc==-19)rc=disk_flush(DISK_NATIVE);
  if(!result)result=rc;
  return result;
}

uint64
sys_linux_syncfs(void)
{
  int fd;
  argint(0, &fd);
  struct file *f = proc_fdget(myproc(), fd);
  if (!f) return -9;

  int result = 0;
  if (f->rw_mount) {
    result = ext4_rw_sync_volume(f);
  } else if (f->type == FD_FAT) {
    result = filesync(f);
  } else if (f->ip) {
    result = linux_mmap_sync_all();
    log_sync();
    int flush = disk_flush(DISK_NATIVE);
    if (!result) result = flush;
  }
  // Read-only filesystems, pipefs, procfs and other virtual files have
  // no writes to flush. The descriptor pins the selected backing mount.
  fileclose(f);
  return result;
}

struct text_buffer {
  char *data;
  uint used;
  int error;
};

static void
text_char(struct text_buffer *b, char c)
{
  if (b->used + 1 >= PGSIZE) { b->error = -75; return; }
  b->data[b->used++] = c;
  b->data[b->used] = 0;
}

static void
text_string(struct text_buffer *b, const char *s)
{
  while (*s && !b->error) text_char(b, *s++);
}

static void
text_number(struct text_buffer *b, uint64 value)
{
  char reverse[20];
  int n = 0;
  do { reverse[n++] = '0' + value % 10; value /= 10; } while (value);
  while (n && !b->error) text_char(b, reverse[--n]);
}

static uint64
proc_ino(int kind, int pid)
{
  if (kind == PROC_NS_DIR) return ((uint64)(uint)pid << 8) | 52;
  // The namespace objects have boot-long identities shared by all tasks.
  if (linux_proc_namespace(kind)) return 0xf0000000U + kind - PROC_NS_USER;
  if (kind == PROC_PID || kind == PROC_STAT || kind == PROC_EXE)
    return ((uint64)(uint)pid << 8) | (kind == PROC_PID ? 16 : kind == PROC_STAT ? 17 : 18);
  if (kind == PROC_STATUS) return ((uint64)(uint)pid << 8) | 19;
  if (kind == PROC_MAPS) return ((uint64)(uint)pid << 8) | 26;
  if (kind == PROC_TIMERSLACK) return ((uint64)(uint)pid << 8) | 44;
  if (kind == PROC_SMAPS) return ((uint64)(uint)pid << 8) | 45;
  if (kind == PROC_PAGEMAP) return ((uint64)(uint)pid << 8) | 46;
  if (kind >= PROC_TASKS && kind <= PROC_COMM)
    return ((uint64)(uint)pid << 8) | (20 + kind - PROC_TASKS);
  if (kind == PROC_FDS) return ((uint64)(uint)pid << 8) | 25;
  if (kind == PROC_FDINFO_DIR) return ((uint64)(uint)pid << 8) | 48;
  if (kind == PROC_FDINFO) return (1UL << 39) | (uint)pid;
  if (kind == PROC_CONFIG) return 27;
  if (kind == PROC_CPUINFO) return 28;
  if (kind == PROC_VERSION) return 40;
  if (kind == PROC_SYSVSHM) return 41;
  if (kind == PROC_SYS_FS_INOTIFY) return 42;
  if (kind == PROC_INOTIFY_QUEUE_LIMIT) return 43;
  if (kind == PROC_SYS_KERNEL_RANDOM) return 44;
  if (kind == PROC_RANDOM_ENTROPY_AVAIL) return 45;
  if (kind == PROC_AIO_MAX_NR) return 47;
  if (kind == PROC_PRINTK) return 46;
  if (kind == PROC_MSG_NEXT_ID) return 48;
  if (kind == PROC_SHM_NEXT_ID) return 49;
  if (kind == PROC_SYS_FS_MQUEUE) return 50;
  if (kind == PROC_MQUEUE_LIMIT) return 51;
  if (kind == PROC_SELF) return 4;
  if (kind >= PROC_SYS) return kind - 3;
  return kind == PROC_ROOT ? 1 : kind == PROC_MEMINFO ? 2 : 3;
}

static uint64
proc_fd_ino(int pid, int fd)
{
  return ((uint64)(uint)pid << 16) | ((uint64)(uint)fd << 8) | 24;
}

static int
component(const char *start, int n, const char *word)
{
  return strlen(word) == n && !strncmp(start, word, n);
}

static const struct {
  const char *name;
  int kind;
  uint64 value;
} shm_limits[] = {
  {"shmmax", PROC_SHMMAX, 0},
  {"shmmni", PROC_SHMMNI, LINUX_SHM_SLOTS},
  {"shmall", PROC_SHMALL, LINUX_SHM_MAX_PAGES},
};

static int
proc_numeric_id(const char *start, int n)
{
  uint value=0;
  if (!n || start[0] == '0') return 0;
  for (int i=0;i<n;i++) {
    int digit=start[i]-'0';
    if (digit<0 || digit>9 || value>((uint)(LINUX_PID_MAX - 1)-digit)/10) return 0;
    value=value*10+digit;
  }
  return value;
}

static int
proc_fd_number(const char *name, int len)
{
  if (!len || (len > 1 && name[0] == '0')) return -1;
  int fd = 0;
  for (int i = 0; i < len; i++) {
    int digit = name[i] - '0';
    if (digit < 0 || digit > 9) return -1;
    fd = fd * 10 + digit;
    if (fd >= NOFILE) return -1;
  }
  return fd;
}

static int
proc_task_lookup(const char *path, int tgid, int *kind, int *pid)
{
  while (*path=='/') path++;
  if (!*path) {
    if (linux_task_info(tgid,tgid,0)) return -2;
    *kind=PROC_TASKS;*pid=tgid;return 0;
  }
  const char *name=path;
  while (*path && *path!='/') path++;
  int tid=proc_numeric_id(name,path-name);
  if (!tid || linux_task_info(tgid,tid,0)) return -2;
  while (*path=='/') path++;
  if (!*path) { *kind=PROC_TASK;*pid=tid;return 0; }
  name=path;
  while (*path && *path!='/') path++;
  int entry = component(name, path - name, "stat") ? PROC_TASK_STAT :
              component(name, path - name, "comm") ? PROC_TASK_COMM :
              component(name, path - name, "timerslack_ns") ? PROC_TIMERSLACK : 0;
  if (!entry) return -2;
  if (*path) return -20;
  *kind = entry;
  *pid = tid;
  return 0;
}

static int
proc_sys_lookup(const char *path,int *kind,int *pid)
{
  while (*path=='/') path++;
  *pid=0;
  if (!*path) { *kind=PROC_SYS; return 0; }
  const char *name=path;
  while (*path && *path!='/') path++;
  int subtree=component(name,path-name,"kernel") ? PROC_SYS_KERNEL :
              component(name,path-name,"fs") ? PROC_SYS_FS : 0;
  if (!subtree) return -2;
  while (*path=='/') path++;
  if (!*path) { *kind=subtree; return 0; }
  name=path;
  while (*path && *path!='/') path++;
  if (subtree == PROC_SYS_FS) {
    int child = component(name, path - name, "inotify") ? PROC_SYS_FS_INOTIFY :
                component(name, path - name, "mqueue") ? PROC_SYS_FS_MQUEUE : 0;
    if (child) {
      while (*path == '/') path++;
      subtree = child;
      if (!*path) { *kind = subtree; return 0; }
      name = path;
      while (*path && *path != '/') path++;
    }
  }
  if (subtree == PROC_SYS_KERNEL && component(name, path - name, "random")) {
    while (*path == '/') path++;
    if (!*path) { *kind = PROC_SYS_KERNEL_RANDOM; return 0; }
    name = path;
    while (*path && *path != '/') path++;
    if (!component(name, path - name, "entropy_avail")) return -2;
    if (*path) return -20;
    *kind = PROC_RANDOM_ENTROPY_AVAIL;
    return 0;
  }
  int entry = 0;
  if (subtree == PROC_SYS_KERNEL) {
    entry = component(name, path - name, "pid_max") ? PROC_PID_MAX :
            component(name, path - name, "sched_rr_timeslice_ms") ? PROC_SCHED_RR_MS :
            component(name, path - name, "sem") ? PROC_SEM_LIMITS :
            component(name, path - name, "msg_next_id") ? PROC_MSG_NEXT_ID :
            component(name, path - name, "shm_next_id") ? PROC_SHM_NEXT_ID :
            component(name, path - name, "msgmni") ? PROC_MSGMNI :
            component(name, path - name, "printk") ? PROC_PRINTK : 0;
    for (uint i = 0; !entry && i < sizeof(shm_limits) / sizeof(shm_limits[0]); i++)
      if (component(name, path - name, shm_limits[i].name)) entry = shm_limits[i].kind;
  } else if (subtree == PROC_SYS_FS) {
    entry = component(name, path - name, "pipe-max-size") ? PROC_PIPE_MAX_SIZE :
            component(name, path - name, "aio-max-nr") ? PROC_AIO_MAX_NR : 0;
  } else if (subtree == PROC_SYS_FS_MQUEUE) {
    entry = component(name, path - name, "queues_max") ? PROC_MQUEUE_LIMIT : 0;
  } else {
    entry = component(name, path - name, "max_queued_events") ? PROC_INOTIFY_QUEUE_LIMIT : 0;
  }
  if (!entry) return -2;
  if (*path) return -20;
  *kind = entry;
  return 0;
}

static const char *const sysfs_block_tree[] = {"block", "vda", "vda4", "stat"};
_Static_assert(NELEM(sysfs_block_tree) == SYSFS_TEST_STAT - SYSFS_ROOT, "sysfs block tree");

static int
sysfs_lookup(const char *path, int *kind, int *pid)
{
  for (uint depth = 0;; depth++) {
    while (*path == '/') path++;
    if (!*path) {
      *kind = SYSFS_ROOT + depth;
      *pid = 0;
      return 0;
    }
    if (depth == NELEM(sysfs_block_tree)) return -20;
    const char *part = path;
    while (*path && *path != '/') path++;
    if (!component(part, path - part, sysfs_block_tree[depth])) return -2;
    if (depth == SYSFS_DISK - SYSFS_ROOT) {
      uint64 bytes;
      if (disk_capacity(DISK_TEST, &bytes)) return -2;
    }
  }
}

int
linux_proc_is_dir(int kind)
{
  return kind==PROC_ROOT || kind==PROC_PID || kind==PROC_SYS ||
         kind==PROC_SYS_KERNEL || kind==PROC_SYS_FS || kind==PROC_SYS_FS_INOTIFY ||
         kind==PROC_SYS_KERNEL_RANDOM || kind==PROC_SYS_FS_MQUEUE ||
         kind==PROC_TASKS || kind==PROC_TASK || kind==PROC_FDS || kind==PROC_SYSVIPC ||
         kind==PROC_FDINFO_DIR || kind==PROC_NS_DIR || (linux_sysfs_kind(kind) && kind != SYSFS_TEST_STAT);
}

int
linux_proc_writable(int kind)
{
  return kind == PROC_MSGMNI || kind == PROC_SHMMAX || kind == PROC_PIPE_MAX_SIZE ||
         kind == PROC_TIMERSLACK || kind == PROC_PRINTK || kind == PROC_MQUEUE_LIMIT ||
         kind == PROC_MSG_NEXT_ID || kind == PROC_SHM_NEXT_ID;
}

static int
proc_lookup(const char *path, int *kind, int *pid, int *fd)
{
  if (!path || !kind || !pid) return -22;
  if (linux_sysfs_path(path)) return sysfs_lookup(path + 4, kind, pid);
  if (strncmp(path, "/proc", 5) || (path[5] && path[5] != '/')) return -2;
  const char *p = path + 5;
  while (*p == '/') p++;
  if (!*p) { *kind = PROC_ROOT; *pid = 0; return 0; }
  const char *name = p;
  while (*p && *p != '/') p++;
  int n = p - name;
  if (component(name,n,"sys")) return proc_sys_lookup(p,kind,pid);
  if (component(name, n, "sysvipc")) {
    while (*p == '/') p++;
    *pid = 0;
    if (!*p) { *kind = PROC_SYSVIPC; return 0; }
    name = p;
    while (*p && *p != '/') p++;
    int entry = component(name, p - name, "sem") ? PROC_SYSVSEM :
                component(name, p - name, "msg") ? PROC_SYSVMSG :
                component(name, p - name, "shm") ? PROC_SYSVSHM : 0;
    if (!entry) return -2;
    if (*p) return -20;
    *kind = entry;
    return 0;
  }
  int special = component(name, n, "meminfo") ? PROC_MEMINFO :
                component(name, n, "mounts") ? PROC_MOUNTS :
                component(name, n, "config.gz") ? PROC_CONFIG :
                component(name, n, "cpuinfo") ? PROC_CPUINFO :
                component(name, n, "version") ? PROC_VERSION : 0;
  if (special) {
    if (*p) return -20;
    *kind = special; *pid = 0;
    return 0;
  }
  int self = component(name, n, "self");
  int number = self ? proc_tgid(myproc()) : proc_numeric_id(name,n);
  if (!number) return -2;
  struct linux_process_info info;
  if (linux_process_info(number, &info) < 0) return -2;
  while (*p == '/') p++;
  if (!*p) { *kind = self ? PROC_SELF : PROC_PID; *pid = number; return 0; }
  name = p;
  while (*p && *p != '/') p++;
  if (component(name,p-name,"task")) return proc_task_lookup(p,number,kind,pid);
  if (component(name, p - name, "fdinfo")) {
    if (number != proc_tgid(myproc())) return -95;
    while (*p == '/') p++;
    if (!*p) { *kind = PROC_FDINFO_DIR; *pid = number; return 0; }
    name = p;
    while (*p && *p != '/') p++;
    int descriptor = proc_fd_number(name, p - name);
    if (descriptor < 0) return -2;
    if (*p) return -20;
    struct file *file = proc_fdget_any(myproc(), descriptor);
    if (!file) return -2;
    fileclose(file);
    _Static_assert((uint64)LINUX_PID_MAX * NOFILE <= 0x7fffffffUL, "fdinfo inode index");
    *kind = PROC_FDINFO;
    *pid = number * NOFILE + descriptor;
    return 0;
  }
  if (component(name, p - name, "ns")) {
    if (number != proc_tgid(myproc())) return -13;
    while (*p == '/') p++;
    name = p;
    while (*p && *p != '/') p++;
    int entry = !*name ? PROC_NS_DIR :
                component(name, p - name, "user") ? PROC_NS_USER :
                component(name, p - name, "pid") ? PROC_NS_PID :
                component(name, p - name, "uts") ? PROC_NS_UTS : 0;
    if (!entry) return -2;
    if (*p) return -20;
    *kind = entry;
    *pid = number;
    return 0;
  }
  if (component(name,p-name,"fd")) {
    while (*p=='/') p++;
    if (number != proc_tgid(myproc())) return -95;
    if (*p) {
      if (!fd) return -2;
      name = p;
      while (*p && *p != '/') p++;
      *fd = proc_fd_number(name, p - name);
      if (*fd < 0) return -2;
      if (*p) return -20;
      *kind = PROC_FD; *pid = number;
      return 0;
    }
    *kind=PROC_FDS;*pid=number;return 0;
  }
  int entry = component(name, p - name, "stat") ? PROC_STAT :
              component(name, p - name, "status") ? PROC_STATUS :
              component(name, p - name, "comm") ? PROC_COMM :
              component(name, p - name, "maps") ? PROC_MAPS :
              component(name, p - name, "pagemap") ? PROC_PAGEMAP :
              component(name, p - name, "timerslack_ns") ? PROC_TIMERSLACK :
              component(name, p - name, "smaps") ? PROC_SMAPS :
              component(name, p - name, "exe") ? PROC_EXE : 0;
  if (!entry) return -2;
  if (*p) return -20;
  if (entry == PROC_PAGEMAP && number != proc_tgid(myproc())) return -13;
  if (entry == PROC_EXE && number != proc_tgid(myproc())) return -95;
  if (entry == PROC_EXE && !myproc()->exe_file) return -2;
  *kind = entry; *pid = number;
  return 0;
}

int
linux_proc_lookup(const char *path, int *kind, int *pid)
{
  return proc_lookup(path, kind, pid, 0);
}

int
linux_proc_lookup_fdref(const char *path, int *kind, int *pid,
                       struct linux_proc_fd_ref *ref)
{
  int rc = proc_lookup(path, kind, pid, &ref->fd);
  if (rc || *kind != PROC_FD) return rc;
  ref->pid = *pid;
  ref->file = linux_proc_fd_get(*pid, ref->fd);
  return ref->file ? 0 : -2;
}

// Self-only lookup uses the current task's executable pin. A group peer
// cannot replace this attachment before the current task reaches a safe point;
// no proc spinlock is held over a final fileclose.
int
linux_proc_exe_get(int pid, struct file **out)
{
  struct proc *p = myproc();
  if (pid != proc_tgid(p)) return -95;
  if (!p->exe_file) return -2;
  *out = filedup(p->exe_file);
  return 0;
}

// Fill either an allocated open-file description or a metadata-only handle.
// A real open has its own offset; dup of the executable pin would share it.
int
linux_proc_exe_copy(struct file *out, int pid)
{
  struct file *source;
  int rc = linux_proc_exe_get(pid, &source);
  if (rc) return rc;
  out->type = source->type;
  if (source->type == FD_INODE) out->ip = idup(source->ip);
  else if (source->type == FD_EXT4) {
    out->ext4_volume = source->ext4_volume;
    out->ext4_inode = source->ext4_inode;
  } else if(source->type==FD_EXT4_RW) {
    out->rw_handle=source->rw_handle;out->rw_mount=source->rw_mount;out->rw_stat=source->rw_stat;
    ext4_rw_get(out);
  } else { fileclose(source); return -95; }
  out->readable = 1; out->writable = 0; out->off = 0;
  if (filegetpath(source, out->linux_path)) out->linux_path[0] = 0;
  fileclose(source);
  return 0;
}

// The namespace lock stabilizes the stored name and its current inode.
int
linux_proc_file_readlink(struct file *file, char *out, uint capacity)
{
  char target[MAXPATH + 11];
  if (filegetpath(file, target)) return -95;
  int deleted = 0;
  if (file->ip) {
    begin_op();
    struct inode *named = namei(target);
    deleted = named != file->ip;
    if (named) iput(named);
    end_op();
  } else if (file->rw_mount) {
    struct file named = {0};
    int rc = ext4_rw_metadata(target, &named);
    if (!rc) {
      deleted = named.rw_mount != file->rw_mount ||
                named.rw_stat.ino != file->rw_stat.ino;
      ext4_rw_put(&named);
    } else if (rc == -2 || rc == -20 || rc == 1) {
      deleted = 1;
    } else {
      return rc;
    }
  }
  uint length = strlen(target);
  if (deleted) {
    memmove(target + length, " (deleted)", 10);
    length += 10;
  }
  if (length > capacity) length = capacity;
  memmove(out, target, length);
  return length;
}

int
linux_proc_readlink(int kind, int pid, char *out, uint capacity)
{
  if (linux_proc_namespace(kind)) {
    static const char *const names[] = {"user:[", "pid:[", "uts:["};
    char buffer[24];
    struct text_buffer b = {buffer, 0, 0};
    text_string(&b, names[kind - PROC_NS_USER]);
    text_number(&b, proc_ino(kind, 0));
    text_char(&b, ']');
    uint n = b.used < capacity ? b.used : capacity;
    memmove(out, buffer, n);
    return n;
  }
  if (kind == PROC_EXE) {
    struct file *source;
    int rc = linux_proc_exe_get(pid, &source);
    if (rc) return rc;
    rc = linux_proc_file_readlink(source, out, capacity);
    fileclose(source);
    return rc;
  }
  if (kind != PROC_SELF) return -22;
  char reverse[12];
  uint length = 0, value = proc_tgid(myproc());
  do { reverse[length++] = '0' + value % 10; value /= 10; } while (value);
  uint count = length < capacity ? length : capacity;
  for (uint i = 0; i < count; i++) out[i] = reverse[length - i - 1];
  return count;
}

struct proc_dirent {
  uint64 ino;
  long off;
  ushort reclen;
  uchar type;
  char name[24];
};
_Static_assert(__builtin_offsetof(struct proc_dirent, name) == 19,
               "Linux dirent64 name offset");

static void
dirent_make(struct proc_dirent *entry, uint offset, uint64 ino, uchar type, const char *name)
{
  uint n = strlen(name);
  if (n >= sizeof(entry->name)) panic("proc dirent name");
  memset(entry, 0, sizeof(*entry));
  entry->ino = ino;
  entry->reclen = (19 + n + 1 + 7) & ~7U;
  entry->off = offset + entry->reclen;
  entry->type = type;
  memmove(entry->name, name, n);
}

static int
dirent_add(char *data, uint *used, uint64 ino, uchar type, const char *name)
{
  struct proc_dirent entry;
  dirent_make(&entry, *used, ino, type, name);
  if (entry.reclen > PGSIZE - *used) return -75;
  memmove(data + *used, &entry, entry.reclen);
  *used += entry.reclen;
  return 0;
}

static int
proc_pid_directory(char *data, int pid)
{
  uint used = 0;
  int rc = dirent_add(data, &used, proc_ino(PROC_PID, pid), 4, ".");
  if (!rc) rc = dirent_add(data, &used, 1, 4, "..");
  if (!rc) rc = dirent_add(data, &used, proc_ino(PROC_STAT, pid), 8, "stat");
  if (!rc) rc = dirent_add(data, &used, proc_ino(PROC_STATUS, pid), 8, "status");
  if (!rc) rc = dirent_add(data, &used, proc_ino(PROC_COMM, pid), 8, "comm");
  if (!rc) rc = dirent_add(data, &used, proc_ino(PROC_MAPS, pid), 8, "maps");
  if (!rc && pid == proc_tgid(myproc()))
    rc = dirent_add(data, &used, proc_ino(PROC_PAGEMAP, pid), 8, "pagemap");
  if (!rc) rc = dirent_add(data, &used, proc_ino(PROC_TIMERSLACK, pid), 8, "timerslack_ns");
  if (!rc) rc = dirent_add(data, &used, proc_ino(PROC_SMAPS, pid), 8, "smaps");
  if (!rc && pid == proc_tgid(myproc()) && myproc()->exe_file)
    rc = dirent_add(data, &used, proc_ino(PROC_EXE, pid), 10, "exe");
  if (!rc && pid == proc_tgid(myproc()))
    rc = dirent_add(data, &used, proc_ino(PROC_FDS, pid), 4, "fd");
  if (!rc && pid == proc_tgid(myproc()))
    rc = dirent_add(data, &used, proc_ino(PROC_FDINFO_DIR, pid), 4, "fdinfo");
  if (!rc && pid == proc_tgid(myproc()))
    rc = dirent_add(data, &used, proc_ino(PROC_NS_DIR, pid), 4, "ns");
  if (!rc && linux_task_info(pid,pid,0)==0)
    rc = dirent_add(data, &used, proc_ino(PROC_TASKS, pid), 4, "task");
  return rc ? rc : (int)used;
}

static int
proc_ns_directory(char *data, int pid)
{
  uint used = 0;
  int rc = dirent_add(data, &used, proc_ino(PROC_NS_DIR, pid), 4, ".");
  if (!rc) rc = dirent_add(data, &used, proc_ino(PROC_PID, pid), 4, "..");
  if (!rc) rc = dirent_add(data, &used, proc_ino(PROC_NS_USER, pid), 10, "user");
  if (!rc) rc = dirent_add(data, &used, proc_ino(PROC_NS_PID, pid), 10, "pid");
  if (!rc) rc = dirent_add(data, &used, proc_ino(PROC_NS_UTS, pid), 10, "uts");
  return rc ? rc : (int)used;
}

static int
proc_task_directory(char *data, const struct linux_process_info *info)
{
  uint used=0;
  int rc=dirent_add(data,&used,proc_ino(PROC_TASK,info->pid),4,".");
  if (!rc) rc=dirent_add(data,&used,proc_ino(PROC_TASKS,info->tgid),4,"..");
  if (!rc) rc=dirent_add(data,&used,proc_ino(PROC_TASK_STAT,info->pid),8,"stat");
  if (!rc) rc = dirent_add(data, &used, proc_ino(PROC_TASK_COMM, info->pid), 8, "comm");
  if (!rc) rc = dirent_add(data, &used, proc_ino(PROC_TIMERSLACK, info->pid), 8, "timerslack_ns");
  return rc ? rc : (int)used;
}

static int
proc_sys_directory(char *data,int kind)
{
  uint used=0;
  int sys=kind==PROC_SYS;
  int parent=sys || kind==PROC_SYSVIPC ? PROC_ROOT : PROC_SYS;
  if (kind == PROC_SYS_FS_INOTIFY || kind == PROC_SYS_FS_MQUEUE) parent = PROC_SYS_FS;
  if (kind == PROC_SYS_KERNEL_RANDOM) parent = PROC_SYS_KERNEL;
  int rc=dirent_add(data,&used,proc_ino(kind,0),4,".");
  if (!rc) rc=dirent_add(data,&used,proc_ino(parent,0),4,"..");
  if (!rc && kind==PROC_SYSVIPC)
    rc=dirent_add(data,&used,proc_ino(PROC_SYSVSEM,0),8,"sem");
  if (!rc && kind==PROC_SYSVIPC)
    rc=dirent_add(data,&used,proc_ino(PROC_SYSVMSG,0),8,"msg");
  if (!rc && kind==PROC_SYSVIPC)
    rc=dirent_add(data,&used,proc_ino(PROC_SYSVSHM,0),8,"shm");
  if (!rc && sys) rc=dirent_add(data,&used,proc_ino(PROC_SYS_KERNEL,0),4,"kernel");
  if (!rc && sys) rc=dirent_add(data,&used,proc_ino(PROC_SYS_FS,0),4,"fs");
  if (!rc && kind==PROC_SYS_KERNEL) rc=dirent_add(data,&used,proc_ino(PROC_PID_MAX,0),8,"pid_max");
  if (!rc && kind==PROC_SYS_FS) rc=dirent_add(data,&used,proc_ino(PROC_PIPE_MAX_SIZE,0),8,"pipe-max-size");
  if (!rc && kind == PROC_SYS_FS)
    rc = dirent_add(data, &used, proc_ino(PROC_AIO_MAX_NR, 0), 8, "aio-max-nr");
  if (!rc && kind == PROC_SYS_FS)
    rc = dirent_add(data, &used, proc_ino(PROC_SYS_FS_INOTIFY, 0), 4, "inotify");
  if (!rc && kind == PROC_SYS_FS)
    rc = dirent_add(data, &used, proc_ino(PROC_SYS_FS_MQUEUE, 0), 4, "mqueue");
  if (!rc && kind == PROC_SYS_FS_INOTIFY)
    rc = dirent_add(data, &used, proc_ino(PROC_INOTIFY_QUEUE_LIMIT, 0), 8, "max_queued_events");
  if (!rc && kind == PROC_SYS_FS_MQUEUE)
    rc = dirent_add(data, &used, proc_ino(PROC_MQUEUE_LIMIT, 0), 8, "queues_max");
  if (!rc && kind == PROC_SYS_KERNEL)
    rc = dirent_add(data, &used, proc_ino(PROC_SYS_KERNEL_RANDOM, 0), 4, "random");
  if (!rc && kind == PROC_SYS_KERNEL_RANDOM)
    rc = dirent_add(data, &used, proc_ino(PROC_RANDOM_ENTROPY_AVAIL, 0), 8, "entropy_avail");
  if (!rc && kind == PROC_SYS_KERNEL)
    rc = dirent_add(data, &used, proc_ino(PROC_SEM_LIMITS, 0), 8, "sem");
  if (!rc && kind == PROC_SYS_KERNEL)
    rc = dirent_add(data, &used, proc_ino(PROC_MSGMNI, 0), 8, "msgmni");
  if (!rc && kind == PROC_SYS_KERNEL)
    rc = dirent_add(data, &used, proc_ino(PROC_PRINTK, 0), 8, "printk");
  if (!rc && kind == PROC_SYS_KERNEL)
    rc = dirent_add(data, &used, proc_ino(PROC_MSG_NEXT_ID, 0), 8, "msg_next_id");
  if (!rc && kind == PROC_SYS_KERNEL)
    rc = dirent_add(data, &used, proc_ino(PROC_SHM_NEXT_ID, 0), 8, "shm_next_id");
  if (!rc && kind == PROC_SYS_KERNEL)
    rc = dirent_add(data, &used, proc_ino(PROC_SCHED_RR_MS, 0), 8, "sched_rr_timeslice_ms");
  for (uint i = 0; !rc && kind == PROC_SYS_KERNEL && i < sizeof(shm_limits) / sizeof(shm_limits[0]); i++)
    rc = dirent_add(data, &used, proc_ino(shm_limits[i].kind, 0), 8, shm_limits[i].name);
  return rc ? rc : (int)used;
}

static int
sysfs_directory(char *data, int kind)
{
  uint used = 0;
  int parent = kind == SYSFS_ROOT ? SYSFS_ROOT : kind - 1;
  int rc = dirent_add(data, &used, proc_ino(kind, 0), 4, ".");
  if (!rc) rc = dirent_add(data, &used, proc_ino(parent, 0), 4, "..");
  if (rc) return rc;
  uint64 bytes;
  if (kind == SYSFS_DISK && disk_capacity(DISK_TEST, &bytes)) return used;
  int type = kind == SYSFS_TEST_PARTITION ? 8 : 4;
  const char *name = sysfs_block_tree[kind - SYSFS_ROOT];
  rc = dirent_add(data, &used, proc_ino(kind + 1, 0), type, name);
  return rc ? rc : (int)used;
}

static int
sysfs_test_stat(char *data)
{
  struct disk_io_stats read, write;
  int rc = disk_test_stats(&read, &write);
  if (rc) return rc;
  uint64 read_ms = clock_ticks_to_ns(read.ticks) / 1000000UL;
  uint64 write_ms = clock_ticks_to_ns(write.ticks) / 1000000UL;
  uint64 busy_ms = clock_ticks_to_ns(read.ticks + write.ticks) / 1000000UL;
  // The auxiliary device serializes transfers, so time weighted by queue
  // depth equals busy time. Partitions do not report device flush requests.
  uint64 fields[] = {read.requests, 0, read.sectors, read_ms,
                     write.requests, 0, write.sectors, write_ms,
                     0, busy_ms, busy_ms, 0, 0, 0, 0, 0, 0};
  struct text_buffer b = {data, 0, 0};
  for (uint i = 0; i < NELEM(fields); i++) {
    if (i) text_char(&b, ' ');
    text_number(&b, fields[i]);
  }
  text_char(&b, '\n');
  return b.error ? b.error : (int)b.used;
}

static const struct {
  int kind;
  uchar type;
  const char *name;
} proc_root_entries[] = {
  {PROC_ROOT, 4, "."}, {PROC_ROOT, 4, ".."}, {PROC_MEMINFO, 8, "meminfo"},
  {PROC_MOUNTS, 8, "mounts"}, {PROC_SELF, 10, "self"}, {PROC_SYS, 4, "sys"},
  {PROC_CONFIG, 8, "config.gz"},
  {PROC_CPUINFO, 8, "cpuinfo"},
  {PROC_SYSVIPC, 4, "sysvipc"},
  {PROC_VERSION, 8, "version"},
};

struct proc_directory_snapshot {
  int tgid; // Zero for the /proc root, otherwise the task group's ID.
  uint count;
  int pids[NPROC];
};
_Static_assert(sizeof(struct proc_directory_snapshot) <= PGSIZE, "proc snapshot fits one page");

static void
proc_decimal_name(char name[11], uint value)
{
  char reverse[10];
  uint digits=0;
  do { reverse[digits++]='0'+value%10;value/=10; } while (value);
  for (uint i=0;i<digits;i++) name[i]=reverse[digits-i-1];
  name[digits]=0;
}

static uint
proc_directory_fixed_count(const struct proc_directory_snapshot *snapshot)
{
  return snapshot->tgid ? 2 : NELEM(proc_root_entries);
}

static void
proc_indexed_dirent(const struct proc_directory_snapshot *snapshot, uint index,
                    uint offset, struct proc_dirent *entry)
{
  uint fixed=proc_directory_fixed_count(snapshot);
  if (index < fixed) {
    if (snapshot->tgid) {
      int kind=index ? PROC_PID : PROC_TASKS;
      dirent_make(entry,offset,proc_ino(kind,snapshot->tgid),4,index ? ".." : ".");
    } else {
      dirent_make(entry, offset, proc_ino(proc_root_entries[index].kind, 0),
                  proc_root_entries[index].type, proc_root_entries[index].name);
    }
    return;
  }
  int pid = snapshot->pids[index - fixed];
  char name[11];
  proc_decimal_name(name, pid);
  int kind=snapshot->tgid ? PROC_TASK : PROC_PID;
  dirent_make(entry, offset, proc_ino(kind, pid), 4, name);
}

// Retain the observed PIDs per open. Serialized dirents can exceed one page
// at the task limit, so build them on demand with the original byte cookies.
static int
proc_indexed_directory(struct proc_directory_snapshot *snapshot, int tgid)
{
  snapshot->tgid=tgid;
  if (tgid) {
    int count=linux_task_snapshot(tgid,snapshot->pids);
    if (count<0) return count;
    snapshot->count=count;
  } else {
    int after = 0;
    while (snapshot->count < NPROC) {
      int next = linux_process_next(after);
      if (!next) break;
      if (next <= after) return -5;
      snapshot->pids[snapshot->count++] = next;
      after = next;
    }
  }
  struct proc_dirent entry;
  uint size = 0;
  uint entries=proc_directory_fixed_count(snapshot)+snapshot->count;
  for (uint i = 0; i < entries; i++) {
    proc_indexed_dirent(snapshot, i, size, &entry);
    size = entry.off;
  }
  return size;
}

static int
proc_stat_text(char *data, const struct linux_process_info *p)
{
  struct text_buffer b = {data, 0, 0};
  text_number(&b, p->pid);
  text_string(&b, " (");
  text_string(&b, p->name);
  text_string(&b, ") ");
  text_char(&b, p->state);
  // Record ends at field 24. No controlling tty or fault accounting;
  // process group/session identities come from the actual task group.
  uint64 fields[21] = {0}; // fields 4 through 24
  fields[0] = p->ppid;
  fields[1] = p->pgid;
  fields[2] = p->sid;
  fields[16] = p->num_threads;
  uint64 hz = clock_frequency();
  if (!hz) return -5;
  // Linux USER_HZ is 100. Convert only after summing the hardware intervals.
  fields[10] = p->stat_user;
  fields[11] = p->stat_system;
  fields[12] = p->stat_child_user;
  fields[13] = p->stat_child_system;
  fields[18] = p->start_clock;
  const uint indices[] = {10, 11, 12, 13, 18};
  for (uint i = 0; i < NELEM(indices); i++) {
    uint64 time = fields[indices[i]];
    uint64 fraction = clock_ticks_to_ns(time % hz) / 10000000;
    if (time / hz > (~(uint64)0 - fraction) / 100) return -75;
    fields[indices[i]] = time / hz * 100 + fraction;
  }
  fields[19] = p->vm_bytes;
  fields[20] = p->resident_pages;
  for (int i = 0; i < 21; i++) {
    text_char(&b, ' ');
    if (i == 4) text_string(&b, "-1"); // tpgid: no controlling terminal
    else if (i == 14 || i == 15) {
      int value = i == 14 ? p->priority : p->nice;
      if (value < 0) text_char(&b, '-');
      text_number(&b, value < 0 ? -value : value);
    } else text_number(&b, fields[i]);
  }
  text_char(&b, '\n');
  return b.error ? b.error : (int)b.used;
}

static void
meminfo_line(struct text_buffer *b, const char *name, uint64 pages)
{
  text_string(b, name);
  text_string(b, ": ");
  text_number(b, pages * (PGSIZE / 1024));
  text_string(b, " kB\n");
}

static void
proc_status_number(struct text_buffer *b, const char *label, uint64 value)
{
  text_string(b, label);
  text_number(b, value);
  text_char(b, '\n');
}

static int
proc_status_text(char *data, const struct linux_process_info *p)
{
  struct text_buffer b = {data, 0, 0};
  const char *state = p->state == 'R' ? "R (running)" :
                      p->state == 'S' ? "S (sleeping)" :
                      p->state == 'T' ? "T (stopped)" : "Z (zombie)";
  text_string(&b, "Name:\t");
  text_string(&b, p->name);
  text_string(&b, "\nState:\t");
  text_string(&b, state);
  text_char(&b, '\n');
  proc_status_number(&b, "Tgid:\t", p->pid);
  proc_status_number(&b, "Pid:\t", p->pid);
  proc_status_number(&b, "PPid:\t", p->ppid);
  text_string(&b, "Uid:");
  const uint uid[] = {p->uids.real, p->uids.effective, p->uids.saved, p->uids.filesystem};
  for (uint i = 0; i < NELEM(uid); i++) {
    text_char(&b, '\t');
    text_number(&b, uid[i]);
  }
  text_string(&b, "\nGid:");
  const uint gid[] = {p->gids.real, p->gids.effective, p->gids.saved, p->gids.filesystem};
  for (uint i = 0; i < NELEM(gid); i++) {
    text_char(&b, '\t');
    text_number(&b, gid[i]);
  }
  text_char(&b, '\n');
  proc_status_number(&b, "Threads:\t", p->num_threads);
  meminfo_line(&b, "VmLck", p->locked_pages);
  return b.error ? b.error : (int)b.used;
}

static int
proc_cpuinfo(char *data)
{
  struct text_buffer b = {data, 0, 0};
  uint64 online = __atomic_load_n(&boot_online_mask, __ATOMIC_ACQUIRE);
  for (uint i = 0; i < boot_info.cpu_count; i++) {
    uint64 id = boot_info.resources.cpu[i].hwid;
    if (!(online & (1UL << id))) continue;
    proc_status_number(&b, "processor\t: ", id);
#if defined(__riscv)
    proc_status_number(&b, "hart\t\t: ", id);
    text_string(&b, "mmu\t\t: sv39\n");
#elif defined(__loongarch__)
    proc_status_number(&b, "global_id\t\t: ", id);
    text_string(&b, "ISA\t\t\t: loongarch64\n");
#endif
    text_char(&b, '\n');
  }
  return b.error ? b.error : (int)b.used;
}

static int
proc_meminfo(char *data)
{
  struct page_stats memory;
  page_get_stats(&memory);
  struct text_buffer b = {data, 0, 0};
  meminfo_line(&b, "MemTotal", memory.managed_pages);
  meminfo_line(&b, "MemFree", memory.free_pages);
  // The shared file pages currently have live references, not a reclaim list.
  meminfo_line(&b, "MemAvailable", memory.free_pages);
  meminfo_line(&b, "Buffers", virtio_ro_cache_pages());
  meminfo_line(&b, "Cached", linux_cached_pages());
  meminfo_line(&b, "SwapCached", 0);
  meminfo_line(&b, "SwapTotal", 0);
  meminfo_line(&b, "SwapFree", 0);
  meminfo_line(&b, "Shmem", 0);
  meminfo_line(&b, "SReclaimable", 0);
  return b.error ? b.error : (int)b.used;
}

struct proc_text_page {
  struct proc_text_page *next;
  char bytes[PGSIZE - sizeof(struct proc_text_page *)];
};

struct proc_text_snapshot {
  struct proc_text_page *first, *last;
  uint size;
};

static void
proc_text_free(struct proc_text_page *page)
{
  while (page) {
    struct proc_text_page *next = page->next;
    kfree(page);
    page = next;
  }
}

static int
proc_text_append(struct proc_text_snapshot *maps, const struct text_buffer *line)
{
  if (line->error) return line->error;
  uint copied = 0;
  while (copied < line->used) {
    uint offset = maps->size % sizeof(maps->first->bytes);
    if (!offset) {
      struct proc_text_page *page = kalloc();
      if (!page) return -12;
      page->next = 0;
      if (maps->last) maps->last->next = page;
      else maps->first = page;
      maps->last = page;
    }
    uint count = sizeof(maps->first->bytes) - offset;
    if (count > line->used - copied) count = line->used - copied;
    memmove(maps->last->bytes + offset, line->data + copied, count);
    maps->size += count;
    copied += count;
  }
  return 0;
}

static void
text_hex(struct text_buffer *b, uint64 value, uint width)
{
  const char digits[] = "0123456789abcdef";
  char reverse[16];
  uint used = 0;
  do { reverse[used++] = digits[value & 15]; value >>= 4; } while (value);
  while (width > used) { text_char(b, '0'); width--; }
  while (used) text_char(b, reverse[--used]);
}

static void
proc_smaps_stats(struct text_buffer *line, struct mm_context *mm,
                 uint64 start, uint64 end)
{
  uint64 rss = 0, locked = 0;
  const uint64 stride = 64 * PGSIZE;
  for (uint64 first = start; first < end; first += stride) {
    uint64 last = end - first < stride ? end : first + stride;
    mm_pt_lock(mm);
    for (uint64 address = first; address < last; address += PGSIZE) {
      pte_t *pte = walk(mm->root, address, 0);
      if (!pte || !(*pte & PTE_V) || !pte_is_leaf(*pte) ||
          (!pte_is_user(*pte) && !(*pte & PTE_NONE)))
        continue;
      rss++;
      locked += linux_mlock_overlap(mm, address, address + PGSIZE);
    }
    mm_pt_unlock(mm);
  }
  meminfo_line(line, "Size", (end - start) / PGSIZE);
  meminfo_line(line, "KernelPageSize", 1);
  meminfo_line(line, "MMUPageSize", 1);
  meminfo_line(line, "Rss", rss);
  // The VM tracks locked virtual pages. Its physical references also cover
  // owners and kernel pins, so they cannot be used as Linux PSS map counts.
  meminfo_line(line, "Locked", locked);
}

static int
proc_maps_line(struct proc_text_snapshot *maps, char *data, uint64 start,
               uint64 end, uint prot, int shared, uint64 offset,
               struct file *file, const char *label, struct mm_context *smaps)
{
  uint64 ino = 0;
  uint dev = 0;
  char path[MAXPATH];
  if (file) {
    if (file->type == FD_INODE) { dev = file->ip->dev; ino = file->ip->inum; }
    else if (file->type == FD_EXT4) { dev = 2; ino = file->ext4_inode.number; }
    else if (file->type == FD_EXT4_RW) { dev = ext4_rw_file_dev(file); ino = file->rw_stat.ino; }
    if (!filegetpath(file, path)) label = path;
  }
  struct text_buffer b = {data, 0, 0};
  text_hex(&b, start, 0);
  text_char(&b, '-');
  text_hex(&b, end, 0);
  text_char(&b, ' ');
  text_char(&b, prot & 1 ? 'r' : '-');
  text_char(&b, prot & 2 ? 'w' : '-');
  text_char(&b, prot & 4 ? 'x' : '-');
  text_char(&b, shared ? 's' : 'p');
  text_char(&b, ' ');
  text_hex(&b, offset, 8);
  text_char(&b, ' ');
  // Match the device encoding exported by stat.
  text_hex(&b, dev >> 8 & 0xfff, 2);
  text_char(&b, ':');
  text_hex(&b, (dev & 255) | (dev >> 12 & 0xfff00), 2);
  text_char(&b, ' ');
  text_number(&b, ino);
  if (label) {
    text_char(&b, ' ');
    for (; *label && !b.error; label++) {
      if (*label == '\n') text_string(&b, "\\012");
      else text_char(&b, *label);
    }
  }
  text_char(&b, '\n');
  if (smaps) proc_smaps_stats(&b, smaps, start, end);
  return proc_text_append(maps, &b);
}

static int
proc_maps_pt(struct proc_text_snapshot *maps, char *data, struct mm_context *mm,
             uint64 start, uint64 limit, const char *label, int detailed)
{
  uint prot;
  uint64 end;
  while ((end = vm_next_user_range(mm, &start, limit, &prot))) {
    int error = proc_maps_line(maps, data, start, end, prot, 0, 0, 0, label,
                               detailed ? mm : 0);
    if (error) return error;
    start = end;
  }
  return 0;
}

static int
proc_maps_open(struct proc_text_snapshot *maps, char *data, int pid, int detailed)
{
  struct proc *p = myproc();
  // The caller may observe its own thread group's mappings. Other groups
  // require Linux ptrace access checks, which this proc implementation lacks.
  if (pid != proc_tgid(p)) return -13;
  struct mm_context *mm = p->mm;
  mm_vm_lock(mm);
  uint64 stack = mm->linux_stack_min;
  // Linux mm->sz can include high mmap intervals, emitted separately below.
  uint64 image_end = PGROUNDUP(p->syscall_abi == ABI_LINUX ? mm->linux_brk : mm->sz);
  if (stack) image_end = stack;
  int error = proc_maps_pt(maps, data, mm, 0, image_end, 0, detailed);
  if (!error && stack)
    error = proc_maps_pt(maps, data, mm, stack, mm->linux_brk_min, "[stack]", detailed);
  if (!error && stack)
    error = proc_maps_pt(maps, data, mm, mm->linux_brk_min,
                         PGROUNDUP(mm->linux_brk), "[heap]", detailed);
  for (uint i = 0; !error && i < mm->vma.count; i++) {
    struct linux_vma *vma = linux_vma_at(&mm->vma, i);
    error = proc_maps_line(maps, data, vma->start, vma->end, vma->prot,
                           (vma->flags & 3) == LINUX_MAP_SHARED,
                           vma->file ? vma->offset : 0, vma->file, 0,
                           detailed ? mm : 0);
  }
  if (!error)
    error = proc_maps_pt(maps, data, mm, SIGTRAMP, SIGTRAMP + PGSIZE, "[vdso]", detailed);
  mm_vm_unlock(mm);
  return error;
}

static int
proc_fdinfo_open(struct proc_text_snapshot *snapshot, char *data, int identity)
{
  struct proc *p = myproc();
  int close_on_exec;
  if (identity / NOFILE != proc_tgid(p)) return -2;
  struct file *file = proc_fdget_cloexec(p, identity % NOFILE, &close_on_exec);
  if (!file) return -2;
  struct text_buffer line = {data, 0, 0};
  text_string(&line, "pos:\t");
  text_number(&line, __atomic_load_n(&file->off, __ATOMIC_RELAXED));
  text_string(&line, "\nflags:\t0");
  uint flags = filegetflags(file) | (close_on_exec ? LINUX_O_CLOEXEC : 0);
  char octal[12];
  uint digits = 0;
  do {
    octal[digits++] = '0' + (flags & 7);
    flags >>= 3;
  } while (flags);
  while (digits) text_char(&line, octal[--digits]);
  text_char(&line, '\n');
  int rc = proc_text_append(snapshot, &line);
  struct linux_inotify_watch_info *watches = 0;
  if (!rc && file->type == FD_INOTIFY) {
    watches = (void *)kalloc();
    if (!watches) rc = -12;
  }
  uint count = watches ? linux_inotify_snapshot(file->inotify, watches) : 0;
  fileclose(file);
  for (uint i = 0; i < count && !rc; i++) {
    line = (struct text_buffer){data, 0, 0};
    text_string(&line, "inotify wd:");
    text_hex(&line, watches[i].wd, 0);
    text_string(&line, " ino:");
    text_hex(&line, watches[i].inode, 0);
    text_string(&line, " sdev:");
    text_hex(&line, watches[i].device, 0);
    text_string(&line, " mask:");
    text_hex(&line, watches[i].mask, 0);
    text_string(&line, " ignored_mask:0\n");
    rc = proc_text_append(snapshot, &line);
  }
  if (watches) kfree(watches);
  return rc;
}

static int
proc_is_paged_text(int kind)
{
  return kind == PROC_MAPS || kind == PROC_SMAPS || kind == PROC_SYSVSEM ||
         kind == PROC_SYSVMSG || kind == PROC_SYSVSHM || kind == PROC_FDINFO;
}

static void
proc_ipc_identity(struct text_buffer *line, int key, uint id, uint mode)
{
  if (key < 0) text_char(line, '-');
  text_number(line, key < 0 ? -(long)key : key);
  text_char(line, '\t');
  text_number(line, id);
  text_char(line, '\t');
  char octal[11];
  uint digits = 0;
  do {
    octal[digits++] = '0' + (mode & 7);
    mode >>= 3;
  } while (mode);
  while (digits && !line->error) text_char(line, octal[--digits]);
}

static int
proc_sysvshm_open(struct proc_text_snapshot *snapshot, char *data)
{
  struct text_buffer line = {data, 0, 0};
  text_string(&line, "key\tshmid\tperms\tsize\tcpid\tlpid\tnattch\tuid\tgid\tcuid\tcgid\t"
                     "atime\tdtime\tctime\trss\tswap\n");
  int error = proc_text_append(snapshot, &line);
  for (uint slot = 0; !error && slot < LINUX_SHM_SLOTS; slot++) {
    struct linux_shm_proc_info segment;
    if (!linux_shm_proc_info(slot, &segment)) continue;
    line.used = 0;
    proc_ipc_identity(&line, segment.key, segment.id, segment.mode);
    // The guest allocates all shared pages eagerly and does not swap.
    const uint64 values[] = {segment.size, segment.cpid, segment.lpid, segment.nattch,
                             segment.uid, segment.gid, segment.cuid, segment.cgid,
                             segment.atime, segment.dtime, segment.ctime, segment.rss, 0};
    for (uint i = 0; i < NELEM(values); i++) {
      text_char(&line, '\t');
      text_number(&line, values[i]);
    }
    text_char(&line, '\n');
    error = proc_text_append(snapshot, &line);
  }
  return error;
}

static int
proc_sysvmsg_open(struct proc_text_snapshot *snapshot, char *data)
{
  struct text_buffer line = {data, 0, 0};
  text_string(&line, "key\tmsqid\tperms\tcbytes\tqnum\tlspid\tlrpid\tuid\tgid\tcuid\tcgid\tstime\trtime\tctime\n");
  int error = proc_text_append(snapshot, &line);
  for (uint slot = 0; !error && slot < LINUX_MSG_SLOTS; slot++) {
    struct linux_msg_proc_info q;
    if (!linux_msg_proc_info(slot, &q)) continue;
    line.used = 0;
    proc_ipc_identity(&line, q.key, q.id, q.mode & 0777);
    const uint64 values[] = {q.bytes, q.count, q.sender, q.receiver, q.uid, q.gid,
                             q.cuid, q.cgid, q.sent, q.received, q.changed};
    for (uint i = 0; i < NELEM(values); i++) {
      text_char(&line, '\t');
      text_number(&line, values[i]);
    }
    text_char(&line, '\n');
    error = proc_text_append(snapshot, &line);
  }
  return error;
}

static int
proc_sysvsem_open(struct proc_text_snapshot *snapshot, char *data)
{
  struct text_buffer line = {data, 0, 0};
  text_string(&line, "key\tsemid\tperms\tnsems\tuid\tgid\tcuid\tcgid\totime\tctime\n");
  int error = proc_text_append(snapshot, &line);
  uint limits[4];
  linux_sem_limits(limits);
  for (uint slot = 0; !error && slot < limits[3]; slot++) {
    struct linux_sem_proc_info set;
    if (!linux_sem_proc_info(slot, &set)) continue;
    line.used = 0;
    proc_ipc_identity(&line, set.key, set.id, set.mode & 0777);
    const uint64 values[] = {set.count, set.uid, set.gid, set.cuid, set.cgid, set.operation, set.changed};
    for (uint i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
      text_char(&line, '\t');
      text_number(&line, values[i]);
    }
    text_char(&line, '\n');
    error = proc_text_append(snapshot, &line);
  }
  return error;
}

static int
proc_sem_limits(char *data)
{
  struct text_buffer b = {data, 0, 0};
  uint limits[4];
  linux_sem_limits(limits);
  for (uint i = 0; i < 4; i++) {
    if (i) text_char(&b, '\t');
    text_number(&b, limits[i]);
  }
  text_char(&b, '\n');
  return b.error ? b.error : (int)b.used;
}

static uint
proc_limit_text(char *data, int kind)
{
  struct text_buffer b = {data, 0, 0};
  if (kind == PROC_PRINTK) {
    uint levels[4];
    kernel_log_levels(levels, 0);
    for (uint i = 0; i < sizeof(levels) / sizeof(levels[0]); i++) {
      if (i) text_char(&b, '\t');
      text_number(&b, levels[i]);
    }
  } else if (kind == PROC_MSG_NEXT_ID || kind == PROC_SHM_NEXT_ID) {
    int value = kind == PROC_MSG_NEXT_ID ? linux_msg_next_id() : linux_shm_next_id();
    if (value < 0) text_char(&b, '-');
    text_number(&b, value < 0 ? -value : value);
  } else {
    uint64 value = kind == PROC_PIPE_MAX_SIZE ? pipe_get_max_size() :
                   kind == PROC_SHMMAX ? linux_shm_max_bytes() :
                   kind == PROC_MQUEUE_LIMIT ? linux_mqueue_limit() : linux_msg_queue_limit();
    text_number(&b, value);
  }
  text_char(&b, '\n');
  return b.used;
}

// Deterministic gzip of eventfd, Linux AIO and SysV checkpoint settings.
static const uchar proc_config[] = {
  0x1f, 0x8b, 0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x03,
  0x53, 0x56, 0x08, 0xf7, 0x08, 0xd5, 0xf5, 0x0f, 0x56, 0xf0,
  0xc9, 0xcc, 0x2b, 0xad, 0x50, 0x70, 0x74, 0xf2, 0x54, 0x48,
  0x2a, 0xcd, 0xcc, 0x49, 0x51, 0x48, 0xce, 0xcf, 0x4b, 0xcb,
  0x4c, 0x2f, 0x2d, 0x4a, 0x2c, 0xc9, 0xcc, 0xcf, 0xe3, 0x72,
  0xf6, 0xf7, 0x73, 0xf3, 0x74, 0x8f, 0x77, 0x0d, 0x73, 0xf5,
  0x0b, 0x71, 0x73, 0xb1, 0xad, 0x84, 0x09, 0x38, 0x7a, 0xfa,
  0x23, 0x38, 0xce, 0x1e, 0xae, 0xce, 0xde, 0x01, 0xfe, 0x9e,
  0x7e, 0x21, 0xf1, 0x41, 0xae, 0xc1, 0x21, 0xfe, 0x41, 0xae,
  0x40, 0x39, 0x00, 0xc4, 0xce, 0xac, 0x41, 0x61, 0x00, 0x00,
  0x00,
};

struct proc_timerslack_file {
  uint64 cookie;
  char line[22];
};

int
linux_proc_open(struct file *f, int kind, int pid)
{
  if (!f || f->type==FD_PROC || f->special_data || kind<PROC_ROOT || kind>=PROC_KIND_END ||
      kind==PROC_SELF || kind==PROC_EXE) return -22;
  if (linux_proc_namespace(kind)) {
    f->type = FD_PROC;
    f->special_kind = kind;
    f->special_pid = 0;
    f->readable = 1;
    return 0;
  }
  if ((kind == PROC_STAT && pid == proc_tgid(myproc())) ||
      (kind == PROC_TASK_STAT && pid == proc_tid(myproc())))
    proc_stat_track();
  struct linux_process_info info;
  if ((kind == PROC_STAT || kind == PROC_STATUS || kind == PROC_COMM) &&
      linux_process_info(pid, &info) < 0) return -2;
  if ((kind == PROC_TASK || kind == PROC_TASK_STAT || kind == PROC_TASK_COMM) &&
      linux_task_info(0, pid, &info) < 0) return -2;
  int live = kind == PROC_FDS || kind == PROC_FDINFO_DIR;
  int snapshot = !live && kind != PROC_PAGEMAP;
  char *data = snapshot ? kalloc() : 0;
  if (snapshot && !data) return -12;
  if (data) memset(data, 0, PGSIZE);
  int n;
  int indexed=kind == PROC_ROOT || kind == PROC_TASKS;
  if (proc_is_paged_text(kind)) {
    struct proc_text_snapshot maps = {0};
    int error;
    if (kind == PROC_MAPS || kind == PROC_SMAPS)
      error = proc_maps_open(&maps, data, pid, kind == PROC_SMAPS);
    else if (kind == PROC_FDINFO) error = proc_fdinfo_open(&maps, data, pid);
    else if (kind == PROC_SYSVSEM) error = proc_sysvsem_open(&maps, data);
    else if (kind == PROC_SYSVSHM) error = proc_sysvshm_open(&maps, data);
    else error = proc_sysvmsg_open(&maps, data);
    kfree(data);
    if (error) { proc_text_free(maps.first); return error; }
    data = (void *)maps.first;
    n = maps.size;
  } else if (indexed) n = proc_indexed_directory((void *)data,kind == PROC_TASKS ? pid : 0);
  else if (live) n = NOFILE + 2;
  else if (kind == PROC_PAGEMAP) {
    struct proc *p = myproc();
    if (pid != proc_tgid(p)) return -13;
    mm_get(p->mm);
    data = (void *)p->mm;
    n = 0;
  }
  else if (kind == PROC_PID) n = proc_pid_directory(data, pid);
  else if (kind == PROC_NS_DIR) n = proc_ns_directory(data, pid);
  else if (kind == PROC_TASK) n = proc_task_directory(data,&info);
  else if (kind == PROC_STAT || kind == PROC_TASK_STAT) n = proc_stat_text(data, &info);
  else if (kind == PROC_STATUS) n = proc_status_text(data, &info);
  else if (kind == PROC_COMM || kind == PROC_TASK_COMM) {
    struct text_buffer b = {data, 0, 0};
    text_string(&b, info.name);
    text_char(&b, '\n');
    n = b.error ? b.error : (int)b.used;
  }
  else if (kind == PROC_MEMINFO) n = proc_meminfo(data);
  else if (kind == PROC_CPUINFO) n = proc_cpuinfo(data);
  else if (kind == PROC_VERSION) {
    static const char version[] = LINUX_UTS_SYSNAME " version " LINUX_UTS_RELEASE
                                  " (" LINUX_UTS_VERSION ") " ARCH_NAME "\n";
    n = sizeof(version) - 1;
    memmove(data, version, n);
  }
  else if (kind == PROC_SEM_LIMITS) n = proc_sem_limits(data);
  else if (kind == PROC_TIMERSLACK) {
    struct proc_timerslack_file *snapshot = (void *)data;
    uint64 value = 0;
    n = proc_timerslack(pid, &snapshot->cookie, &value, 0);
  }
  else if (linux_proc_writable(kind)) n = proc_limit_text(data, kind);
  else if (kind == PROC_MOUNTS) n = linux_mounts_text(data, PGSIZE);
  else if (kind == PROC_CONFIG) {
    memmove(data, proc_config, sizeof(proc_config));
    n = sizeof(proc_config);
  }
  else if (linux_sysfs_kind(kind))
    n = kind == SYSFS_TEST_STAT ? sysfs_test_stat(data) : sysfs_directory(data, kind);
  else if (linux_proc_is_dir(kind)) n = proc_sys_directory(data,kind);
  else {
    struct text_buffer b={data,0,0};
    uint64 value = kind == PROC_SCHED_RR_MS ? proc_sched_quantum_ns() / 1000000UL :
                   kind == PROC_INOTIFY_QUEUE_LIMIT ? LINUX_INOTIFY_MAX_QUEUED_EVENTS : LINUX_PID_MAX;
    if (kind == PROC_RANDOM_ENTROPY_AVAIL) value = user_random_entropy_bits();
    if (kind == PROC_AIO_MAX_NR) value = linux_aio_max_events();
    for (uint i = 0; i < sizeof(shm_limits) / sizeof(shm_limits[0]); i++)
      if (kind == shm_limits[i].kind) value = shm_limits[i].value;
    text_number(&b, value);
    text_char(&b,'\n');
    n=b.error ? b.error : (int)b.used;
  }
  if (n < 0 || (!proc_is_paged_text(kind) && !indexed && n > PGSIZE)) {
    if (data) kfree(data);
    return n < 0 ? n : -75;
  }
  // A process directory can be used as a legacy pidfd. Attach its identity
  // when the OFD opens, so a later signal never resolves a stale path again.
  if (kind == PROC_PID && !(f->pidfd_group = linux_pidfd_get_group(pid))) {
    kfree(data);
    return -2;
  }
  f->type = FD_PROC;
  f->readable = 1;
  f->writable = 0;
  f->off = 0;
  f->special_kind = kind;
  f->special_pid = pid;
  f->special_data = data;
  f->special_size = n;
  return 0;
}

void
linux_proc_close(struct file *f)
{
  if (proc_is_paged_text(f->special_kind)) proc_text_free((void *)f->special_data);
  else if (f->special_kind == PROC_PAGEMAP) {
    if (f->special_data) mm_put((void *)f->special_data);
  } else if (f->special_data) kfree(f->special_data);
}

// Export resident page status for the pinned address space. PFNs and
// global page accounting are unavailable through this proc ABI.
static int
proc_pagemap_read(struct file *f, uint64 address, int count)
{
  struct mm_context *mm = (void *)f->special_data;
  const uint64 length = (TF_BANK_BASE / PGSIZE) * sizeof(uint64);
  uint64 entries[16];
  if ((f->off | (uint)count) % sizeof(uint64)) return -22;
  if (f->off >= length) return 0;
  if (address > ~0UL - (uint)count) return -14;
  if ((uint)count > length - f->off) count = length - f->off;
  struct mm_context *reader = myproc()->mm;
  int done = 0;
  while (done < count) {
    uint n = (count - done) / sizeof(uint64);
    if (n > sizeof(entries) / sizeof(entries[0])) n = sizeof(entries) / sizeof(entries[0]);
    uint64 va = (f->off / sizeof(uint64)) * PGSIZE;
    mm_pt_lock(mm);
    if (!__atomic_load_n(&mm->live, __ATOMIC_ACQUIRE)) {
      mm_pt_unlock(mm);
      break;
    }
    for (uint i = 0; i < n; i++, va += PGSIZE) {
      pte_t *pte = walk(mm->root, va, 0);
      pte_t entry = pte ? *pte : 0;
      entries[i] = ((entry & PTE_V) && pte_is_leaf(entry) &&
                    (pte_is_user(entry) || (entry & PTE_NONE))) ? 1UL << 63 : 0;
    }
    mm_pt_unlock(mm);
    uint bytes = n * sizeof(uint64);
    if (copyout(reader->root, reader->sz, address + done, (char *)entries, bytes))
      return done ? done : -14;
    f->off += bytes;
    done += bytes;
  }
  return done;
}

// The file layer owns the shared offset lock. Copy at user-page boundaries so
// a later unmapped page cannot erase the successfully transferred prefix.
int
linux_proc_read(struct file *f, uint64 address, int count)
{
  if (linux_proc_is_dir(f->special_kind)) return -21;
  if (linux_proc_namespace(f->special_kind)) return -22;
  if (count < 0) return -22;
  if (!count) return 0;
  if (f->special_kind == PROC_PAGEMAP) return proc_pagemap_read(f, address, count);
  const char *data = f->special_data;
  if (f->special_kind == PROC_TIMERSLACK) {
    struct proc_timerslack_file *snapshot = (void *)f->special_data;
    uint64 value;
    int error = proc_timerslack(f->special_pid, &snapshot->cookie, &value, 0);
    if (error) return error;
    if (!f->off) {
      struct text_buffer line = {snapshot->line, 0, 0};
      text_number(&line, value);
      text_char(&line, '\n');
      f->special_size = line.used;
    }
    data = snapshot->line;
  } else if (linux_proc_writable(f->special_kind)) {
    // Numeric sysctl files return EOF at a nonzero read position.
    if (f->off) return 0;
    f->special_size = proc_limit_text(f->special_data, f->special_kind);
  }
  if (f->off >= f->special_size) return 0;
  if (address > ~(uint64)0 - (uint)count) return -14;
  if ((uint)count > f->special_size - f->off) count = f->special_size - f->off;
  const struct proc_text_page *page = 0;
  uint offset = f->off;
  if (proc_is_paged_text(f->special_kind)) {
    page = (const void *)f->special_data;
    while (offset >= sizeof(page->bytes)) {
      offset -= sizeof(page->bytes);
      page = page->next;
    }
  }
  int done = 0;
  while (done < count) {
    int n = PGSIZE - (address + done) % PGSIZE;
    if (n > count - done) n = count - done;
    const char *source = page ? page->bytes : data;
    if (page && (uint)n > sizeof(page->bytes) - offset) n = sizeof(page->bytes) - offset;
    if (copyout(myproc()->mm->root, myproc()->mm->sz, address + done,
                 (char *)source + offset, n) < 0) return done ? done : -14;
    f->off += n;
    done += n;
    offset += n;
    if (page && offset == sizeof(page->bytes)) { offset = 0; page = page->next; }
  }
  return done;
}

static int
proc_space(char c)
{
  return c == ' ' || (c >= '\t' && c <= '\r');
}

static int
proc_printk_write(const char *p, int length)
{
  const char *end = p + length;
  uint levels[4];
  int count = 0;
  while (p < end) {
    if (proc_space(*p)) { p++; continue; }
    if (count == sizeof(levels) / sizeof(levels[0]) || *p < '0' || *p > '8')
      return -22;
    levels[count++] = *p++ - '0';
    if (p < end && !proc_space(*p)) return -22;
  }
  if (!count) return -22;
  kernel_log_levels(levels, count);
  return length;
}

static int
proc_limit_write(int kind, const char *data, int length)
{
  const char *p = data, *end = data + length;
  while (p < end && proc_space(*p)) p++;
  int negative = p < end && *p == '-';
  if (negative) p++;
  uint base = 10;
  if (p < end && *p == '0') {
    base = 8;
    if (end - p >= 2 && (p[1] == 'x' || p[1] == 'X')) { base = 16; p += 2; }
  }
  const char *digits = p;
  uint64 maximum = kind == PROC_SHMMAX ? LINUX_SHM_MAX_BYTES : LINUX_MSG_SLOTS;
  if (kind == PROC_PIPE_MAX_SIZE) maximum = LINUX_PIPE_MAX_SIZE;
  if (kind == PROC_MQUEUE_LIMIT) maximum = LINUX_MQ_SLOTS;
  int ipc_next_id = kind == PROC_MSG_NEXT_ID || kind == PROC_SHM_NEXT_ID;
  if (ipc_next_id) maximum = 0x7fffffff;
  uint64 value = 0;
  while (p < end && !proc_space(*p)) {
    uint digit = *p >= 'a' && *p <= 'f' ? *p - 'a' + 10 :
                 *p >= 'A' && *p <= 'F' ? *p - 'A' + 10 :
                 *p >= '0' && *p <= '9' ? (uint)(*p - '0') : ~0U;
    if (digit >= base || digit > maximum || value > (maximum - digit) / base) return -22;
    value = value * base + digit;
    p++;
  }
  if (p == digits || (negative && (ipc_next_id ? value != 1 : value || kind != PROC_MSGMNI)))
    return -22;
  while (p < end && proc_space(*p)) p++;
  int error;
  switch (kind) {
  case PROC_MSG_NEXT_ID: linux_msg_set_next_id(negative ? -1 : (int)value); error = 0; break;
  case PROC_SHM_NEXT_ID: linux_shm_set_next_id(negative ? -1 : (int)value); error = 0; break;
  case PROC_SHMMAX: error = linux_shm_set_max_bytes(value); break;
  case PROC_PIPE_MAX_SIZE: error = pipe_set_max_size(value); break;
  case PROC_MQUEUE_LIMIT: error = linux_mqueue_set_limit(value); break;
  default: error = linux_msg_set_queue_limit(value); break;
  }
  return error ? error : (int)(p - data);
}

static int
proc_timerslack_write(struct file *f, const char *data, int length)
{
  int end = length - (data[length - 1] == '\n');
  int i = data[0] == '+' ? 1 : 0;
  if (i >= end) return -22;
  uint64 value = 0;
  for (; i < end; i++) {
    int digit = data[i] - '0';
    if (digit < 0 || digit > 9) return -22;
    if (value > (~0UL - digit) / 10) return -34;
    value = value * 10 + digit;
  }
  struct proc_timerslack_file *snapshot = (void *)f->special_data;
  int error = proc_timerslack(f->special_pid, &snapshot->cookie, &value, 1);
  return error ? error : length;
}

int
linux_proc_write(struct file *f, struct file_iovec **pages, int count, int total, long position)
{
  if (!linux_proc_writable(f->special_kind)) return -30;
  // These global sysctls have owner-write mode. A previously opened FD
  // does not carry permission to change them after lowering the euid.
  int timerslack = f->special_kind == PROC_TIMERSLACK;
  if (!timerslack && myproc()->uids.effective) return -1;
  if ((f->special_kind == PROC_MSG_NEXT_ID || f->special_kind == PROC_SHM_NEXT_ID) &&
      !(myproc()->caps.effective & LINUX_CAP_SYS_ADMIN)) return -1;
  if (!total) return 0;
  if (timerslack && total > 22)
    return -22;
  char *data = kalloc();
  if (!data) return -12;
  struct proc *p = myproc();
  int limit = total < PGSIZE - 1 ? total : PGSIZE - 1;
  int copied = 0, result = -14;
  for (int i = 0; i < count && copied < limit; i++) {
    struct file_iovec *v = file_iov_at(pages, i);
    uint n = v->len < (uint)(limit - copied) ? v->len : limit - copied;
    if (n && copyin(p->mm->root, p->mm->sz, data + copied, v->base, n) < 0) goto done;
    copied += n;
  }
  if (copied != limit) goto done;
  if (acquiresleep_interruptible(&f->ext4_lock) < 0) {
    result = -LINUX_ERESTARTSYS;
    goto done;
  }
  uint64 start = position < 0 ? f->off : (uint64)position;
  if (start > 0x7fffffffffffffffUL - total) result = -22;
  else if (timerslack) result = proc_timerslack_write(f, data, limit);
  else if (start) result = total; // Strict integer sysctl writes ignore nonzero offsets.
  else if (f->special_kind == PROC_PRINTK) result = proc_printk_write(data, limit);
  else result = proc_limit_write(f->special_kind, data, limit);
  if (result > 0 && position < 0) f->off += result;
  releasesleep(&f->ext4_lock);
done:
  kfree(data);
  return result;
}

static int
proc_indexed_getdents(struct file *f, uint64 address, uint64 count)
{
  const struct proc_directory_snapshot *snapshot = (const void *)f->special_data;
  struct proc *p = myproc();
  uint offset = 0, done = 0;
  uint entries=proc_directory_fixed_count(snapshot)+snapshot->count;
  for (uint i = 0; i < entries; i++) {
    struct proc_dirent entry;
    proc_indexed_dirent(snapshot, i, offset, &entry);
    if (offset < f->off) {
      if (entry.off > f->off) return -22;
    } else {
      if (entry.reclen > count - done) return done ? done : -22;
      if (copyout(p->mm->root, p->mm->sz, address + done,
                  (char *)&entry, entry.reclen) < 0) return done ? done : -14;
      f->off = entry.off;
      done += entry.reclen;
    }
    offset = entry.off;
  }
  return done;
}

static int
proc_fd_getdents(struct file *f, uint64 address, uint64 count)
{
  uchar published[NOFILE];
  int available=linux_fd_snapshot(f->special_pid,published);
  if (available<0) return available;
  struct proc *p=myproc();
  uint done=0;
  // Offsets are descriptor indices with two slots for dot entries. Closing a
  // descriptor cannot shift the cookies of later descriptors.
  for (uint cookie=f->off;cookie<NOFILE+2;cookie++) {
    struct proc_dirent entry;
    if (cookie<2) {
      int kind = cookie ? PROC_PID : f->special_kind;
      dirent_make(&entry,0,proc_ino(kind,f->special_pid),4,cookie ? ".." : ".");
    } else {
      uint fd=cookie-2;
      if (!published[fd]) { f->off=cookie+1;continue; }
      char name[11];
      proc_decimal_name(name,fd);
      if (f->special_kind == PROC_FDINFO_DIR)
        dirent_make(&entry, 0, proc_ino(PROC_FDINFO, f->special_pid * NOFILE + fd), 8, name);
      else
        dirent_make(&entry, 0, proc_fd_ino(f->special_pid, fd), 10, name);
    }
    entry.off=cookie+1;
    if (entry.reclen>count-done) return done ? done : -22;
    if (copyout(p->mm->root,p->mm->sz,address+done,(char *)&entry,entry.reclen)<0)
      return done ? done : -14;
    f->off=entry.off;
    done+=entry.reclen;
  }
  return done;
}

int
linux_proc_getdents(struct file *f, uint64 address, uint64 count)
{
  if (!linux_proc_is_dir(f->special_kind)) return -20;
  if (count > 0x7ffff000UL) count = 0x7ffff000UL;
  if (address > ~(uint64)0 - count) return -14;
  if (f->off >= f->special_size) return 0;
  if (f->special_kind == PROC_FDS || f->special_kind == PROC_FDINFO_DIR)
    return proc_fd_getdents(f,address,count);
  if (f->special_kind == PROC_ROOT || f->special_kind == PROC_TASKS)
    return proc_indexed_getdents(f,address,count);
  uint scan = 0;
  while (scan < f->off) {
    ushort size;
    memmove(&size, f->special_data + scan + 16, sizeof(size));
    if (size < 24 || size > f->special_size - scan) return -5;
    scan += size;
  }
  if (scan != f->off) return -22;
  uint done = 0;
  while (f->off < f->special_size) {
    ushort size;
    memmove(&size, f->special_data + f->off + 16, sizeof(size));
    if (size < 24 || size > f->special_size - f->off) return done ? done : -5;
    if (size > count - done) return done ? done : -22;
    if (copyout(myproc()->mm->root, myproc()->mm->sz, address + done,
                 f->special_data + f->off, size) < 0) return done ? done : -14;
    f->off += size;
    done += size;
  }
  return done;
}

int
linux_proc_stat(struct file *f, uint64 *ino, uint *mode, uint64 *size)
{
  if (!f || !ino || !mode || !size ||
      f->special_kind < PROC_ROOT || f->special_kind >= PROC_KIND_END) return -22;
  if (f->special_kind == PROC_FD) {
    *ino = proc_fd_ino(f->special_pid, f->proc_link_fd);
    *mode = f->proc_link_mode;
    *size = 64;
    return 0;
  }
  if (f->special_kind == PROC_SELF || f->special_kind == PROC_EXE ||
      (linux_proc_namespace(f->special_kind) && f->special_pid)) {
    char target[MAXPATH + 11];
    int n = linux_proc_readlink(f->special_kind, f->special_pid, target, sizeof(target));
    if (n < 0) return n;
    *ino = proc_ino(f->special_kind, f->special_pid);
    *mode = 0120777; *size = n;
    return 0;
  }
  int directory = linux_proc_is_dir(f->special_kind);
  *ino = proc_ino(f->special_kind, f->special_pid);
  if (f->special_kind == PROC_FDS || f->special_kind == PROC_FDINFO_DIR) {
    int n=linux_fd_snapshot(f->special_pid,0);
    if (n<0) return n;
    *mode=0040500;*size=n;return 0;
  }
  int writable = linux_proc_writable(f->special_kind);
  *mode = directory ? 0040555 : f->special_kind == PROC_TIMERSLACK ? 0100666 :
          f->special_kind == PROC_FDINFO ? 0100400 :
          writable ? 0100644 : 0100444;
  *size = directory || writable || proc_is_paged_text(f->special_kind) ||
          f->special_kind == PROC_INOTIFY_QUEUE_LIMIT ||
          f->special_kind == PROC_RANDOM_ENTROPY_AVAIL ? 0 : f->special_size;
  if (f->special_kind == SYSFS_TEST_STAT) *size = PGSIZE;
  return 0;
}

struct linux_sysinfo {
  long uptime;
  uint64 loads[3];
  uint64 totalram, freeram, sharedram, bufferram, totalswap, freeswap;
  ushort procs, pad;
  uint pad2;
  uint64 totalhigh, freehigh;
  uint mem_unit, tail_pad;
};
_Static_assert(sizeof(struct linux_sysinfo) == 112 &&
               __builtin_offsetof(struct linux_sysinfo, procs) == 80 &&
               __builtin_offsetof(struct linux_sysinfo, mem_unit) == 104,
               "Linux LP64 sysinfo ABI");

uint64
sys_linux_sysinfo(void)
{
  uint64 address;
  argaddr(0, &address);
  struct linux_sysinfo info;
  memset(&info, 0, sizeof(info));
  uint64 now = r_time(), hz = clock_frequency();
  if (!hz) return -5;
  uint64 seconds = now / hz + (now % hz != 0); // Linux rounds uptime upward
  if (seconds > 0x7fffffffffffffffUL) return -75;
  info.uptime = seconds;
  struct page_stats memory;
  page_get_stats(&memory);
  info.totalram = memory.managed_pages;
  info.freeram = memory.free_pages;
  info.bufferram = virtio_ro_cache_pages();
  info.mem_unit = PGSIZE;
  uint processes = linux_system_processes(info.loads);
  if (processes > 0xffff) return -75;
  info.procs = processes;
  if (copyout(myproc()->mm->root, myproc()->mm->sz, address,
                (char *)&info, sizeof(info)) < 0) return -14;
  return 0;
}

uint64
sys_linux_syslog(void)
{
  enum { CLOSE = 0, OPEN = 1, READ = 2, READ_ALL = 3, READ_CLEAR = 4,
         CONSOLE_OFF = 6, CONSOLE_ON = 7, CONSOLE_LEVEL = 8, SIZE_BUFFER = 10 };
  int action, length;
  uint64 address;
  argint(0, &action); argaddr(1, &address); argint(2, &length);
  if (action != READ_ALL && action != SIZE_BUFFER &&
      !(myproc()->caps.effective & LINUX_CAP_SYSLOG))
    return -1;
  if (action < CLOSE || action > SIZE_BUFFER) return -22;
  if (action == SIZE_BUFFER) return kernel_log_size();
  if (action == OPEN || action == CLOSE) return 0;
  if (action == CONSOLE_LEVEL && (length < 1 || length > 8)) return -22;
  if (action >= CONSOLE_OFF && action <= CONSOLE_LEVEL)
    return kernel_log_console(action, length);
  if (action == READ || action == READ_ALL || action == READ_CLEAR) {
    if (!address || length < 0) return -22;
    if (!length) return 0;
    if (address >= MAXVA || (uint)length > MAXVA - address) return -14;
    if (action == READ_ALL) return kernel_log_read(address, length);
  }
  return -95;
}

uint64
linux_fsize_current(void)
{
  struct proc *p = myproc();
  if (p->syscall_abi != ABI_LINUX) return ~0UL;
  return __atomic_load_n(&p->group->limits.fsize.current, __ATOMIC_RELAXED);
}

long
linux_fsize_result(long result)
{
  if (result != -LINUX_EFSIZE_LIMIT) return result;

  struct proc *p = myproc();
  acquire(&p->lock);
  const struct linux_signal_info info = {.sender = proc_tgid(p), .uid = p->uids.real};
  linux_signal_thread_post_locked(p, LINUX_SIGXFSZ, &info);
  release(&p->lock);
  return -27;
}

enum linux_resource {
  RLIMIT_CPU, RLIMIT_FSIZE, RLIMIT_DATA, RLIMIT_STACK, RLIMIT_CORE, RLIMIT_RSS,
  RLIMIT_NPROC, RLIMIT_NOFILE, RLIMIT_MEMLOCK, RLIMIT_AS, RLIMIT_LOCKS,
  RLIMIT_SIGPENDING, RLIMIT_MSGQUEUE, RLIMIT_NICE, RLIMIT_RTPRIO, RLIMIT_RTTIME,
  RLIMIT_COUNT
};
_Static_assert(sizeof(struct linux_rlimit64) == 16 &&
               __builtin_offsetof(struct linux_rlimit64, maximum) == 8,
               "Linux rlimit64 ABI");
_Static_assert(USERSTACK <= LINUX_USERSTACK, "private stack within Linux cap");

static int
linux_rlimit(uint resource, uint64 newaddr, uint64 oldaddr)
{
  struct proc *p = myproc();
  struct linux_rlimit64 limit, next, *slot = 0;
  // A missing per-process cap is distinct from the machine's RAM, file
  // backend or task-table capacity. Reject setters we cannot enforce.
  switch (resource) {
  case RLIMIT_CPU: slot = &p->group->limits.cpu; break;
  case RLIMIT_DATA: case RLIMIT_AS: case RLIMIT_RTTIME:
    if (newaddr) return -95;
    limit = (struct linux_rlimit64){~0UL, ~0UL};
    break;
  case RLIMIT_SIGPENDING: slot = &p->group->limits.sigpending; break;
  case RLIMIT_MSGQUEUE:
    // POSIX MQ is unavailable.
    limit = (struct linux_rlimit64){0, 0};
    break;
  case RLIMIT_FSIZE: slot = &p->group->limits.fsize; break;
  case RLIMIT_CORE: slot = &p->group->limits.core; break;
  case RLIMIT_STACK: slot = &p->group->limits.stack; break;
  case RLIMIT_RSS: slot = &p->group->limits.rss; break;
  case RLIMIT_NPROC: slot = &p->group->limits.nproc; break;
  case RLIMIT_LOCKS: slot = &p->group->limits.locks; break;
  case RLIMIT_NICE: slot = &p->group->limits.nice; break;
  case RLIMIT_RTPRIO: slot = &p->group->limits.rtprio; break;
  case RLIMIT_MEMLOCK: slot = &p->group->limits.memlock; break;
  case RLIMIT_NOFILE: break; // Descriptor-table limits use files->lock below.
  default: return -22;
  }
  if (resource != RLIMIT_NOFILE) {
    if (newaddr) {
      if (copyin(p->mm->root, p->mm->sz, (char *)&next, newaddr, sizeof(next)) < 0)
        return -14;
      if (next.current > next.maximum) return -22;
    }
    if (slot) {
      // A p3 MAP_SHARED output may need disk I/O before taking wait_lock.
      if (oldaddr) linux_mmap_prepare_user(p, oldaddr, sizeof(limit), 2);
      proc_signal_lock();
      limit = *slot;
    }
    // Snapshot, old-value output and publication are atomic against setters
    // in the same thread group. A failed copyout leaves the limit unchanged.
    int error = 0;
    // The core slot retains its existing policy. Raising the hard limit of
    // a resource with privilege checks requires CAP_SYS_RESOURCE.
    int may_raise_hard = resource == RLIMIT_CORE ||
        ((resource == RLIMIT_FSIZE || resource == RLIMIT_STACK || resource == RLIMIT_MEMLOCK ||
          resource == RLIMIT_RTPRIO || resource == RLIMIT_NICE || resource == RLIMIT_SIGPENDING ||
          resource == RLIMIT_CPU) &&
         (p->caps.effective & LINUX_CAP_SYS_RESOURCE));
    if (newaddr && next.maximum > limit.maximum && !may_raise_hard)
      error = -1;
    if (!error && oldaddr && copyout(p->mm->root, p->mm->sz, oldaddr,
                                    (char *)&limit, sizeof(limit)) < 0) error = -14;
    if (slot) {
      if (!error && newaddr) {
        if (resource == RLIMIT_FSIZE || resource == RLIMIT_SIGPENDING) {
          slot->maximum = next.maximum;
          // I/O and signal enqueue can sample these values without wait_lock.
          __atomic_store_n(&slot->current, next.current, __ATOMIC_RELAXED);
        } else {
          *slot = next;
          if (resource == RLIMIT_CPU) linux_itimer_publish_cpu_locked(p->group);
        }
      }
      proc_signal_unlock();
    }
    return error;
  }
  acquire(&p->files->lock);
  limit = (struct linux_rlimit64){p->files->nofile_cur, p->files->nofile_max};
  release(&p->files->lock);
  struct linux_rlimit64 requested;
  if (newaddr) {
    // Snapshot before output, including aliased input/output buffers. Validate
    // and copy the old value before committing; EFAULT never changes limits.
    if (copyin(p->mm->root, p->mm->sz, (char *)&requested, newaddr,
               sizeof(requested)) < 0) return -14;
    if (requested.current > requested.maximum) return -22;
    // No CAP_SYS_RESOURCE support: a lowered hard limit cannot be raised.
    if (requested.maximum > NOFILE || requested.maximum > limit.maximum) return -1;
  }
  if (oldaddr && copyout(p->mm->root, p->mm->sz, oldaddr,
                         (char *)&limit, sizeof(limit)) < 0) return -14;
  if (newaddr) {
    acquire(&p->files->lock);
    if (requested.maximum > p->files->nofile_max) {
      release(&p->files->lock);
      return -1;
    }
    p->files->nofile_cur = requested.current;
    p->files->nofile_max = requested.maximum;
    release(&p->files->lock);
  }
  return 0;
}

uint64
sys_linux_prlimit64(void)
{
  int pid, resource;
  uint64 newaddr, oldaddr;
  argint(0, &pid);
  argint(1, &resource);
  argaddr(2, &newaddr);
  argaddr(3, &oldaddr);
  if ((uint)resource >= RLIMIT_COUNT || pid < 0) return -22;
  if (pid && pid != proc_tgid(myproc())) return -95;
  return linux_rlimit(resource, newaddr, oldaddr);
}

#if defined(__riscv)
// The RV64 rlimit ABI uses two unsigned longs, as in rlimit64.
uint64
sys_linux_getrlimit(void)
{
  int resource;
  uint64 address;
  argint(0, &resource);
  argaddr(1, &address);
  if ((uint)resource >= RLIMIT_COUNT) return -22;
  if (!address) return -14;
  return linux_rlimit(resource, 0, address);
}

uint64
sys_linux_setrlimit(void)
{
  int resource;
  uint64 address;
  argint(0, &resource);
  argaddr(1, &address);
  if (!address) return -14;
  if ((uint)resource >= RLIMIT_COUNT) return -22;
  return linux_rlimit(resource, address, 0);
}
#endif

int
linux_random_read(int user, uint64 address, int count)
{
  if (count <= 0) return count < 0 ? -22 : 0;
  uint n = count > 256 ? 256 : (uint)count;
  uchar bytes[256];
  int rc = user_random(bytes, n);
  uint done = 0;
  while (!rc && done < n) {
    uint size = PGSIZE - (address + done) % PGSIZE;
    if (size > n - done) size = n - done;
    if (address + done < address ||
        either_copyout(user, address + done, bytes + done, size) < 0) break;
    done += size;
  }
  // All allocated blocks are consumed, including on a failed copy.
  for (uint i = 0; i < sizeof(bytes); i++) ((volatile uchar *)bytes)[i] = 0;
  return rc ? rc : done ? (int)done : -14;
}

uint64
sys_linux_getrandom(void)
{
  uint64 address, length;
  int raw_flags;
  argaddr(0, &address); argaddr(1, &length); argint(2, &raw_flags);
  uint flags = (uint)raw_flags;
  if (flags & ~7U) return -22;
  if (flags & 6U) return -95;
  int rc = linux_random_read(1, address, length > 256 ? 256 : (int)length);
  return rc == -11 && !(flags & 1U) ? -5 : rc;
}

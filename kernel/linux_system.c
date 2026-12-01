#include "types.h"
#include "arch.h"
#include "defs.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "proc.h"
#include "page.h"
#include "boot/boot.h"
#include "linux_system.h"
#include "virtio_ro.h"
#include "disk.h"
#include "linux_mount.h"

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
  if (kind == PROC_PID || kind == PROC_STAT || kind == PROC_EXE)
    return ((uint64)(uint)pid << 8) | (kind == PROC_PID ? 16 : kind == PROC_STAT ? 17 : 18);
  if (kind == PROC_STATUS) return ((uint64)(uint)pid << 8) | 19;
  if (kind == PROC_SELF) return 4;
  if (kind >= PROC_SYS) return kind - 3;
  return kind == PROC_ROOT ? 1 : kind == PROC_MEMINFO ? 2 : 3;
}

static int
component(const char *start, int n, const char *word)
{
  return strlen(word) == n && !strncmp(start, word, n);
}

static int
proc_sys_lookup(const char *path,int *kind,int *pid)
{
  while (*path=='/') path++;
  *pid=0;
  if (!*path) { *kind=PROC_SYS; return 0; }
  const char *name=path;
  while (*path && *path!='/') path++;
  if (!component(name,path-name,"kernel")) return -2;
  while (*path=='/') path++;
  if (!*path) { *kind=PROC_SYS_KERNEL; return 0; }
  name=path;
  while (*path && *path!='/') path++;
  if (!component(name,path-name,"pid_max")) return -2;
  if (*path) return -20;
  *kind=PROC_PID_MAX;
  return 0;
}

int
linux_proc_is_dir(int kind)
{
  return kind==PROC_ROOT || kind==PROC_PID || kind==PROC_SYS || kind==PROC_SYS_KERNEL;
}

int
linux_proc_lookup(const char *path, int *kind, int *pid)
{
  if (!path || !kind || !pid) return -22;
  if (strncmp(path, "/proc", 5) || (path[5] && path[5] != '/')) return -2;
  const char *p = path + 5;
  while (*p == '/') p++;
  if (!*p) { *kind = PROC_ROOT; *pid = 0; return 0; }
  const char *name = p;
  while (*p && *p != '/') p++;
  int n = p - name;
  if (component(name,n,"sys")) return proc_sys_lookup(p,kind,pid);
  int special = component(name, n, "meminfo") ? PROC_MEMINFO :
                component(name, n, "mounts") ? PROC_MOUNTS : 0;
  if (special) {
    if (*p) return -20;
    *kind = special; *pid = 0;
    return 0;
  }
  int self = component(name, n, "self");
  uint number = self ? proc_tgid(myproc()) : 0;
  if (!self) {
    if (!n || name[0] == '0') return -2;
    for (int i = 0; i < n; i++) {
      if (name[i] < '0' || name[i] > '9' ||
          number > ((uint)LINUX_PID_MAX - (name[i] - '0')) / 10) return -2;
      number = number * 10 + name[i] - '0';
    }
  }
  struct linux_process_info info;
  if (linux_process_info(number, &info) < 0) return -2;
  while (*p == '/') p++;
  if (!*p) { *kind = self ? PROC_SELF : PROC_PID; *pid = number; return 0; }
  name = p;
  while (*p && *p != '/') p++;
  int entry = component(name, p - name, "stat") ? PROC_STAT :
              component(name, p - name, "status") ? PROC_STATUS :
              component(name, p - name, "exe") ? PROC_EXE : 0;
  if (!entry) return -2;
  if (*p) return -20;
  if (entry == PROC_EXE && number != proc_tgid(myproc())) return -95;
  if (entry == PROC_EXE && !myproc()->exe_file) return -2;
  *kind = entry; *pid = number;
  return 0;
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
    out->rw_handle=source->rw_handle;out->rw_stat=source->rw_stat;
    ext4_rw_get(out);
  } else { fileclose(source); return -95; }
  out->readable = 1; out->writable = 0; out->off = 0;
  if (filegetpath(source, out->linux_path)) out->linux_path[0] = 0;
  fileclose(source);
  return 0;
}

// Namespace-serialized caller. The string describes the pinned object; it is
// never reopened to follow the magic link. Missing/replaced native names get
// Linux's deleted suffix even if another hard link still names the inode.
int
linux_proc_readlink(int kind, int pid, char *out, uint capacity)
{
  char target[MAXPATH + 11];
  uint length = 0;
  if (kind == PROC_SELF) {
    char reverse[12]; int n = 0; uint value = proc_tgid(myproc());
    do { reverse[n++] = '0' + value % 10; value /= 10; } while (value);
    while (n) target[length++] = reverse[--n];
  } else if (kind == PROC_EXE) {
    struct file *source;
    int rc = linux_proc_exe_get(pid, &source);
    if (rc) return rc;
    if (filegetpath(source, target)) { fileclose(source); return -95; }
    length = strlen(target);
    if (source->type == FD_INODE) {
      begin_op();
      struct inode *named = namei(target);
      int deleted = named != source->ip;
      if (named) iput(named);
      end_op();
      if (deleted) {
        memmove(target + length, " (deleted)", 10);
        length += 10;
      }
    } else if(source->type==FD_EXT4_RW) {
      struct ext4_rw_stat st;rc=ext4_rw_stat(source,&st);
      if(rc){fileclose(source);return rc;}
      if(!st.nlink){memmove(target+length," (deleted)",10);length+=10;}
    }
    fileclose(source);
  } else return -22;
  if (length > capacity) length = capacity;
  memmove(out, target, length);
  return length;
}

struct proc_dirent {
  uint64 ino;
  long off;
  ushort reclen;
  uchar type;
  char name[16];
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
  if (!rc && pid == proc_tgid(myproc()) && myproc()->exe_file)
    rc = dirent_add(data, &used, proc_ino(PROC_EXE, pid), 10, "exe");
  return rc ? rc : (int)used;
}

static int
proc_sys_directory(char *data,int kind)
{
  uint used=0;
  int sys=kind==PROC_SYS;
  int parent=sys ? PROC_ROOT : PROC_SYS;
  int child=sys ? PROC_SYS_KERNEL : PROC_PID_MAX;
  int rc=dirent_add(data,&used,proc_ino(kind,0),4,".");
  if (!rc) rc=dirent_add(data,&used,proc_ino(parent,0),4,"..");
  if (!rc) rc=dirent_add(data,&used,proc_ino(child,0),sys?4:8,sys?"kernel":"pid_max");
  return rc ? rc : (int)used;
}

static const struct {
  int kind;
  uchar type;
  const char *name;
} proc_root_entries[] = {
  {PROC_ROOT, 4, "."}, {PROC_ROOT, 4, ".."}, {PROC_MEMINFO, 8, "meminfo"},
  {PROC_MOUNTS, 8, "mounts"}, {PROC_SELF, 10, "self"}, {PROC_SYS, 4, "sys"},
};

struct proc_root_snapshot {
  uint count;
  int pids[NPROC];
};
_Static_assert(sizeof(struct proc_root_snapshot) <= PGSIZE, "proc snapshot fits one page");

static void
proc_root_dirent(const struct proc_root_snapshot *snapshot, uint index,
                 uint offset, struct proc_dirent *entry)
{
  if (index < NELEM(proc_root_entries)) {
    dirent_make(entry, offset, proc_ino(proc_root_entries[index].kind, 0),
                proc_root_entries[index].type, proc_root_entries[index].name);
    return;
  }
  int pid = snapshot->pids[index - NELEM(proc_root_entries)];
  char name[11], reverse[10];
  uint number = pid;
  int digits = 0;
  do { reverse[digits++] = '0' + number % 10; number /= 10; } while (number);
  for (int i = 0; i < digits; i++) name[i] = reverse[digits - i - 1];
  name[digits] = 0;
  dirent_make(entry, offset, proc_ino(PROC_PID, pid), 4, name);
}

// Retain the observed PIDs per open. Serialized dirents can exceed one page
// at the task limit, so build them on demand with the original byte cookies.
static int
proc_root_directory(struct proc_root_snapshot *snapshot)
{
  int after = 0;
  while (snapshot->count < NPROC) {
    int next = linux_process_next(after);
    if (!next) break;
    if (next <= after) return -5;
    snapshot->pids[snapshot->count++] = next;
    after = next;
  }
  struct proc_dirent entry;
  uint size = 0;
  for (uint i = 0; i < NELEM(proc_root_entries) + snapshot->count; i++) {
    proc_root_dirent(snapshot, i, size, &entry);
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
  fields[10] = p->user_ticks * 10; // native 10 Hz ticks -> Linux USER_HZ 100
  fields[11] = p->system_ticks * 10;
  fields[12] = p->child_user_ticks * 10;
  fields[13] = p->child_system_ticks * 10;
  fields[14] = 20; // default normal-task priority
  fields[16] = p->num_threads;
  uint64 hz = clock_frequency();
  if (!hz) return -5;
  uint64 fraction = clock_ticks_to_ns(p->start_clock % hz) / 10000000;
  if (p->start_clock / hz > (~(uint64)0 - fraction) / 100 ||
      p->user_ticks > ~(uint64)0 / 10 || p->system_ticks > ~(uint64)0 / 10 ||
      p->child_user_ticks > ~(uint64)0 / 10 ||
      p->child_system_ticks > ~(uint64)0 / 10) return -75;
  fields[18] = p->start_clock / hz * 100 + fraction;
  fields[19] = p->vm_bytes;
  fields[20] = p->resident_pages;
  for (int i = 0; i < 21; i++) {
    text_char(&b, ' ');
    if (i == 4) text_string(&b, "-1"); // tpgid: no controlling terminal
    else text_number(&b, fields[i]);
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
  // Match the Linux credential syscalls in the single-root ABI.
  text_string(&b, "Uid:\t0\t0\t0\t0\nGid:\t0\t0\t0\t0\n");
  proc_status_number(&b, "Threads:\t", p->num_threads);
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

int
linux_proc_open(struct file *f, int kind, int pid)
{
  if (!f || f->special_data || kind<PROC_ROOT || kind>PROC_STATUS ||
      kind==PROC_SELF || kind==PROC_EXE) return -22;
  struct linux_process_info info;
  if ((kind == PROC_PID || kind == PROC_STAT || kind == PROC_STATUS) &&
      linux_process_info(pid, &info) < 0) return -2;
  char *data = kalloc();
  if (!data) return -12;
  memset(data, 0, PGSIZE);
  int n;
  if (kind == PROC_ROOT) n = proc_root_directory((void *)data);
  else if (kind == PROC_PID) n = proc_pid_directory(data, pid);
  else if (kind == PROC_STAT) n = proc_stat_text(data, &info);
  else if (kind == PROC_STATUS) n = proc_status_text(data, &info);
  else if (kind == PROC_MEMINFO) n = proc_meminfo(data);
  else if (kind == PROC_MOUNTS) n = linux_mounts_text(data, PGSIZE);
  else if (linux_proc_is_dir(kind)) n = proc_sys_directory(data,kind);
  else {
    struct text_buffer b={data,0,0};
    text_number(&b,LINUX_PID_MAX);
    text_char(&b,'\n');
    n=b.error ? b.error : (int)b.used;
  }
  if (n < 0 || (kind != PROC_ROOT && n > PGSIZE)) {
    kfree(data);
    return n < 0 ? n : -75;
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

// The file layer owns the shared offset lock. Copy at user-page boundaries so
// a later unmapped page cannot erase the successfully transferred prefix.
int
linux_proc_read(struct file *f, uint64 address, int count)
{
  if (linux_proc_is_dir(f->special_kind)) return -21;
  if (count < 0) return -22;
  if (!count || f->off >= f->special_size) return 0;
  if (address > ~(uint64)0 - (uint)count) return -14;
  if ((uint)count > f->special_size - f->off) count = f->special_size - f->off;
  int done = 0;
  while (done < count) {
    int n = PGSIZE - (address + done) % PGSIZE;
    if (n > count - done) n = count - done;
    if (copyout(myproc()->mm->root, myproc()->mm->sz, address + done,
                 f->special_data + f->off, n) < 0) return done ? done : -14;
    f->off += n;
    done += n;
  }
  return done;
}

static int
proc_root_getdents(struct file *f, uint64 address, uint64 count)
{
  const struct proc_root_snapshot *snapshot = (const void *)f->special_data;
  struct proc *p = myproc();
  uint offset = 0, done = 0;
  for (uint i = 0; i < NELEM(proc_root_entries) + snapshot->count; i++) {
    struct proc_dirent entry;
    proc_root_dirent(snapshot, i, offset, &entry);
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

int
linux_proc_getdents(struct file *f, uint64 address, uint64 count)
{
  if (!linux_proc_is_dir(f->special_kind)) return -20;
  if (count > 0x7ffff000UL) count = 0x7ffff000UL;
  if (address > ~(uint64)0 - count) return -14;
  if (f->off >= f->special_size) return 0;
  if (f->special_kind == PROC_ROOT) return proc_root_getdents(f, address, count);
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
      f->special_kind < PROC_ROOT || f->special_kind > PROC_STATUS) return -22;
  if (f->special_kind == PROC_SELF || f->special_kind == PROC_EXE) {
    char target[MAXPATH + 11];
    int n = linux_proc_readlink(f->special_kind, f->special_pid, target, sizeof(target));
    if (n < 0) return n;
    *ino = proc_ino(f->special_kind, f->special_pid);
    *mode = 0120777; *size = n;
    return 0;
  }
  int directory = linux_proc_is_dir(f->special_kind);
  *ino = proc_ino(f->special_kind, f->special_pid);
  *mode = directory ? 0040555 : 0100444;
  *size = directory ? 0 : f->special_size;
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
  int action, length;
  uint64 address;
  argint(0, &action); argaddr(1, &address); argint(2, &length);
  if (action == 10) return kernel_log_size();
  if (action != 3) return -95;
  if (length < 0) return -22;
  if (address > ~(uint64)0 - (uint)length) return -14;
  return kernel_log_read(address, length);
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

uint64
sys_linux_prlimit64(void)
{
  int pid, raw_resource;
  uint64 newaddr, oldaddr;
  argint(0, &pid); argint(1, &raw_resource);
  argaddr(2, &newaddr); argaddr(3, &oldaddr);
  uint resource = (uint)raw_resource;
  if (resource >= RLIMIT_COUNT || pid < 0) return -22;
  struct proc *p = myproc();
  if (pid && pid != proc_tgid(p)) return -95;
  struct linux_rlimit64 limit, next, *slot = 0;
  // A missing per-process cap is distinct from the machine's RAM, file
  // backend or task-table capacity. Reject setters we cannot enforce.
  switch (resource) {
  case RLIMIT_CPU: case RLIMIT_FSIZE: case RLIMIT_DATA: case RLIMIT_AS: case RLIMIT_RTTIME:
    if (newaddr) return -95;
    limit = (struct linux_rlimit64){~0UL, ~0UL};
    break;
  case RLIMIT_CORE: case RLIMIT_MEMLOCK: case RLIMIT_SIGPENDING:
  case RLIMIT_MSGQUEUE: case RLIMIT_NICE:
    // No coredumps, memory locking, queued-signal allocations, POSIX MQ
    // or nice increases in this profile. Ordinary kill signals use a bit.
    limit = (struct linux_rlimit64){0, 0};
    break;
  case RLIMIT_STACK: slot = &p->group->limits.stack; break;
  case RLIMIT_RSS: slot = &p->group->limits.rss; break;
  case RLIMIT_NPROC: slot = &p->group->limits.nproc; break;
  case RLIMIT_LOCKS: slot = &p->group->limits.locks; break;
  case RLIMIT_RTPRIO: slot = &p->group->limits.rtprio; break;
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
    if (newaddr && next.maximum > limit.maximum) error = -1;
    if (!error && oldaddr && copyout(p->mm->root, p->mm->sz, oldaddr,
                                    (char *)&limit, sizeof(limit)) < 0) error = -14;
    if (slot) {
      if (!error && newaddr) *slot = next;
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

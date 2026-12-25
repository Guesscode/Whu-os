//
// Support functions for system calls that involve file descriptors.
//

#include "types.h"
#include "arch.h"
#include "boot/boot.h"
#include "defs.h"
#include "param.h"
#include "fs.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "file.h"
#include "stat.h"
#include "proc.h"
#include "linux_poll.h"
#include "fcntl.h"
#include "linux_device.h"
#include "linux_system.h"
#include "linux_mount.h"
#include "linux_mmap.h"
#include "linux_signal.h"
#include "linux_perf.h"
#include "disk.h"
#include "linux_socket.h"
#include "linux_epoll.h"
#include "linux_timerfd.h"
#include "linux_eventfd.h"
#include "linux_memfd.h"
#include "linux_mqueue.h"
#include "linux_inotify.h"

// Leave space in a transaction for inode, indirect and allocation blocks,
// including a non-aligned write crossing a block boundary.
#define NATIVE_WRITE_CHUNK (((MAXOPBLOCKS - 1 - 1 - 2) / 2) * BSIZE)

struct devsw devsw[NDEV];
struct {
  struct spinlock lock;
  uint ext4_unlinked_count;
  struct file file[NFILE];
} ftable;

int
filegetpath(struct file *f, char *path)
{
  acquire(&ftable.lock);
  int found = f->linux_path[0] != 0;
  if (found) safestrcpy(path, f->linux_path, MAXPATH);
  release(&ftable.lock);
  return found ? 0 : -20;
}

// Caller serialises namespace changes. Shared descriptors must follow directory
// renames just as cwd does, including aliases held in another process.
int
filerebasepaths(const char *old, const char *new, int apply)
{
  int a = strlen(old), b = strlen(new), result = 0;
  acquire(&ftable.lock);
  for (struct file *f = ftable.file; f < ftable.file + NFILE; f++) {
    if (!f->ref || strncmp(f->linux_path, old, a) ||
        (f->linux_path[a] && f->linux_path[a] != '/')) continue;
    if (f->ext4_unlinked_parent && !f->linux_path[a]) continue;
    int tail = strlen(f->linux_path + a);
    if (b + tail >= MAXPATH) { result = -36; break; }
    if (apply) {
      memmove(f->linux_path + b, f->linux_path + a, tail + 1);
      memmove(f->linux_path, new, b);
    }
  }
  release(&ftable.lock);
  return result;
}

void
file_ext4_unlinked(struct ext4_rw_mount *mount, uint64 inode, const char *path, uint parent)
{
  acquire(&ftable.lock);
  for (struct file *f = ftable.file; f < ftable.file + NFILE; f++) {
    if (!f->ref || f->rw_mount != mount || f->rw_stat.ino != inode ||
        f->ext4_unlinked_parent || strncmp(f->linux_path, path, MAXPATH))
      continue;
    f->ext4_unlinked_parent = parent;
    if (parent != EXT4_UNLINKED_PARENT_GONE)
      __atomic_add_fetch(&ftable.ext4_unlinked_count, 1, __ATOMIC_RELAXED);
  }
  release(&ftable.lock);
}

void
file_ext4_forget_parent(struct ext4_rw_mount *mount, uint parent)
{
  if (!__atomic_load_n(&ftable.ext4_unlinked_count, __ATOMIC_RELAXED)) return;
  acquire(&ftable.lock);
  for (struct file *f = ftable.file; f < ftable.file + NFILE; f++) {
    if (!f->ref || f->rw_mount != mount || f->ext4_unlinked_parent != parent)
      continue;
    f->ext4_unlinked_parent = EXT4_UNLINKED_PARENT_GONE;
    __atomic_sub_fetch(&ftable.ext4_unlinked_count, 1, __ATOMIC_RELAXED);
  }
  release(&ftable.lock);
}

uint
filegetflags(struct file *f)
{
  // The caller pins the OFD. F_SETFL publishes this entire word at once.
  return __atomic_load_n(&f->status_flags, __ATOMIC_RELAXED);
}

int
filesetflags(struct file *f, uint64 flags, int may_set_noatime)
{
  // Access/creation/fd flags and immutable open flags do not change via SETFL.
  // Packet pipes retain their creation mode. ASYNC remains unsupported.
  const uint64 ignored = 3 | 0x40 | 0x80 | 0x100 | 0x200 | LINUX_O_SYNC |
                         0x8000 | 0x10000 | 0x20000 | 0x80000 | 0x400000;
  const uint changeable = LINUX_O_APPEND | LINUX_O_NONBLOCK | LINUX_O_NOATIME;
  const uint direct = f->type == FD_PIPE && f->writable ? LINUX_O_DIRECT :
                      f->type == FD_EXT4_RW ? filegetflags(f) & LINUX_O_DIRECT : 0;
  if (flags & ~(ignored | changeable | direct)) return -22;
  if (f->type == FD_DEVICE) {
    int minor = file_device_minor(f), access = filegetflags(f) & 3;
    int rc = f->major == LINUX_BLOCK_MAJOR ? linux_block_check(minor, access) :
      linux_device_check(f->major, minor, access, flags);
    if (rc) return rc;
  }
  acquire(&ftable.lock);
  if ((flags & ~f->status_flags & LINUX_O_NOATIME) && !may_set_noatime) {
    release(&ftable.lock);
    return -1;
  }
  if ((flags ^ f->status_flags) & direct) {
    int rc = f->status_flags & direct ? -95 : -22;
    release(&ftable.lock);
    return rc;
  }
  uint next = (f->status_flags & ~changeable) | (flags & changeable);
  __atomic_store_n(&f->status_flags, next, __ATOMIC_RELAXED);
  release(&ftable.lock);
  return 0;
}

int
filepoll(struct file *f)
{
  if (f->type == FD_FSCONTEXT) return LINUX_POLLIN | LINUX_POLLOUT | LINUX_POLLRDNORM | LINUX_POLLWRNORM;
  if (f->type == FD_SOCKET) return linux_socket_poll(f->socket);
  if (f->type == FD_EPOLL) return linux_epoll_poll(f->epoll);
  if (f->type == FD_TIMERFD) return linux_timerfd_poll(f->timerfd);
  if (f->type == FD_SIGNALFD) return linux_signalfd_poll(f);
  if (f->type == FD_PERF) return linux_perf_poll(f->perf);
  if (f->type == FD_EVENTFD) return linux_eventfd_poll(f->eventfd);
  if (f->type == FD_MQUEUE) return linux_mqueue_poll(f->mqueue);
  if (f->type == FD_INOTIFY) return linux_inotify_poll(f->inotify);
  if (f->type == FD_PIDFD) return linux_pidfd_poll(f->pidfd_group);
  if (f->type == FD_PIPE) return pipepoll(f);
  if (f->type == FD_DEVICE) {
    int minor = file_device_minor(f);
    return f->major == LINUX_BLOCK_MAJOR ? linux_block_poll(minor) : linux_device_poll(f->major, minor);
  }
  if (f->type == FD_INODE || f->type == FD_EXT4 || f->type == FD_PROC || f->type == FD_FAT ||
      f->type == FD_EXT4_RW || f->type == FD_MEMFD)
    return LINUX_POLLIN | LINUX_POLLOUT | LINUX_POLLRDNORM | LINUX_POLLWRNORM;
  return LINUX_POLLNVAL;
}

void
fileinit(void)
{
  initlock(&ftable.lock, "ftable");
  record_lock_init();
  linux_fs_init();
  linux_mount_init();
  ext4_rw_init();
  linux_mmap_init();
  linux_msg_init();
  linux_mqueue_init();
  linux_sem_init();
  linux_socket_init();
  linux_timerfd_init();
  linux_epoll_init();
  linux_inotify_init();
  pipe_fifo_init();
  for (int i = 0; i < NFILE; i++)
    initsleeplock(&ftable.file[i].ext4_lock, "file offset");
}

// Allocate a file structure.
struct file *
filealloc(void)
{
  struct file *f;

  acquire(&ftable.lock);
  for (f = ftable.file; f < ftable.file + NFILE; f++) {
    if (f->ref == 0) {
      f->ref = 1;
      if (++f->generation == 0) f->generation = 1;
      f->epoll = 0;
      f->fscontext = 0;
      f->status_flags = 0;
      f->ofd_record_count = 0;
      f->special_data = 0;
      f->mount = 0;
      f->rw_handle = 0;
      f->rw_mount = 0;
      f->ip = 0;
      f->fifo_hup_generation = 0;
      f->synthetic_gid = 0;
      f->socket = 0;
      f->timerfd = 0;
      f->eventfd = 0;
      f->memfd = 0;
      f->inotify = 0;
      f->pidfd_group = 0;
      f->special_kind = f->special_pid = f->special_size = 0;
      f->proc_link_fd = f->proc_link_mode = 0;
      f->ext4_unlinked_parent = 0;
      f->readable = f->writable = 0;
      f->path_only = 0;
      f->off = 0;
      f->linux_path[0] = 0;
      f->ext4_dir_valid = 0;
      release(&ftable.lock);
      return f;
    }
  }
  release(&ftable.lock);
  return 0;
}

// The caller holds ftable.lock or has masked interrupts on the only CPU.
void
filedup_locked(struct file *f)
{
  if (f->ref < 1)
    panic("filedup");
  f->ref++;
}

struct file *
filedup(struct file *f)
{
  acquire(&ftable.lock);
  filedup_locked(f);
  release(&ftable.lock);
  return f;
}

// A weak poll registration can pin only the original lifetime of a file slot.
uint64
file_generation(struct file *f)
{
  acquire(&ftable.lock);
  uint64 generation = f->ref ? f->generation : 0;
  release(&ftable.lock);
  return generation;
}

struct file *
filedup_live(struct file *f, uint64 generation)
{
  acquire(&ftable.lock);
  int found = f->ref && f->generation == generation;
  if (found) f->ref++;
  release(&ftable.lock);
  return found ? f : 0;
}

static int
fileclose_slow(struct file *f)
{
  struct file ff;

  acquire(&ftable.lock);
  if (f->ref < 1)
    panic("fileclose");
  if (--f->ref > 0) {
    release(&ftable.lock);
    return 0;
  }
  int records_released = record_ofd_close(f);
  ff = *f;
  if (f->ext4_unlinked_parent && f->ext4_unlinked_parent != EXT4_UNLINKED_PARENT_GONE)
    __atomic_sub_fetch(&ftable.ext4_unlinked_count, 1, __ATOMIC_RELAXED);
  f->ref = 0;
  f->type = FD_NONE;
  release(&ftable.lock);
  if (records_released) record_wake();

  if (ff.type == FD_PIPE) {
    if (ff.rw_handle || ff.ip) pipe_fifo_close(&ff);
    else pipeclose(ff.pipe, ff.writable);
  }
  int error = 0;
  if (ff.rw_mount)
    error = ext4_rw_put(&ff);
  if (ff.type == FD_SOCKET) linux_socket_close(ff.socket);
  if (ff.type == FD_FSCONTEXT) error = linux_fscontext_close(ff.fscontext);
  if (ff.type == FD_MOUNT) error = ext4_rw_mount_put(ff.mount_object);
  if (ff.type == FD_EPOLL) linux_epoll_close(ff.epoll);
  if (ff.type == FD_TIMERFD) linux_timerfd_close(ff.timerfd);
  if (ff.type == FD_EVENTFD) linux_eventfd_close(ff.eventfd);
  if (ff.type == FD_MQUEUE) linux_mqueue_close(ff.mqueue);
  if (ff.type == FD_PERF) linux_perf_close(ff.perf);
  if (ff.type == FD_MEMFD) linux_memfd_put(ff.memfd);
  if (ff.type == FD_INOTIFY) linux_inotify_close(ff.inotify);
  if (ff.pidfd_group) linux_pidfd_close(ff.pidfd_group);
  if (ff.type == FD_FAT) linux_mount_put(ff.mount);
  if (ff.type == FD_PROC) linux_proc_close(&ff);
  if (ff.ip) {
    begin_op();
    iput(ff.ip);
    end_op();
  }
  return error;
}

int
fileclose(struct file *f)
{
  if (boot_info.cpu_count == 1) {
    int enabled = arch_irq_save();
    int shared = f->ref > 1;
    if (shared) f->ref--;
    if (enabled) intr_on();
    if (shared) return 0;
  }
  return fileclose_slow(f);
}

// Get metadata about file f.
// addr is a user virtual address, pointing to a struct stat.
int
filestat(struct file *f, uint64 addr)
{
  struct proc *p = myproc();
  struct stat st;

  if (f->ip) {
    ilock(f->ip);
    stati(f->ip, &st);
    iunlock(f->ip);
    if (copyout(p->mm->root, p->mm->sz, addr, (char *)&st, sizeof(st)) < 0)
      return -1;
    return 0;
  }
  return -1;
}

int linux_mount_node_busy(struct linux_mount *m,const struct fat16_node *node)
{
  int busy=0;acquire(&ftable.lock);
  for(struct file *f=ftable.file;f<ftable.file+NFILE;f++)
    if(f->ref && f->type==FD_FAT && f->mount==m && f->fat_node.entry_offset==node->entry_offset) {busy=1;break;}
  release(&ftable.lock);return busy;
}

static int file_fat_io(struct file *f,uint64 address,int length,int writing,uint64 limit)
{
  if(f->fat_node.attr&FAT16_ATTR_DIRECTORY)return -21;
  char *buffer=kalloc();if(!buffer)return -12;
  int done=0,error=0;linux_mount_lock(f->mount);
  struct fat16_volume *v=linux_mount_volume(f->mount);
  error=fat16_refresh(v,&f->fat_node);
  uint64 position = writing && (filegetflags(f)&LINUX_O_APPEND) ? f->fat_node.size : f->off;
  while(!error && done<length) {
    uint n=PGSIZE-(address+done)%PGSIZE;if(n>(uint)(length-done))n=length-done;
    int clipped = 0;
    if (writing && v->io.write && !(f->fat_node.attr & FAT16_ATTR_READONLY)) {
      int allowed = linux_fsize_write_count(limit, position, n);
      if (allowed < 0) { error = allowed; break; }
      clipped = (uint)allowed < n;
      n = allowed;
    }
    if(writing && copyin(myproc()->mm->root,myproc()->mm->sz,buffer,address+done,n)<0){error=-14;break;}
    uint actual=0;
    error=writing?fat16_pwrite(v,&f->fat_node,position,buffer,n,&actual):
                  fat16_pread(v,&f->fat_node,position,buffer,n,&actual);
    if(!writing && actual && copyout(myproc()->mm->root,myproc()->mm->sz,address+done,buffer,actual)<0){error=-14;break;}
    if (actual) f->off = position += actual;
    done += actual;
    if (clipped || actual < n) break;
  }
  linux_mount_unlock(f->mount);kfree(buffer);return done?done:error;
}

// Gather a bounded write chunk across user-page boundaries. A bad later
// page leaves a usable prefix; a small append remains one backend operation.
static int file_copy_prefix(char *dst,uint64 src,uint length)
{
  uint done=0;
  while(done<length) {
    uint n=PGSIZE-(src+done)%PGSIZE;if(n>length-done)n=length-done;
    if(copyin(myproc()->mm->root,myproc()->mm->sz,dst+done,src+done,n)<0)break;
    done+=n;
  }
  return done?(int)done:-14;
}
// Page-bounded copies preserve completed prefixes without passing user
// addresses into a filesystem. O_APPEND selects EOF in the backend's lock.
static int file_rw_io(struct file *f,uint64 address,int length,int writing,uint64 limit)
{
  uint status = filegetflags(f);
  int append = writing && (status & LINUX_O_APPEND);
  if ((status & LINUX_O_DIRECT) &&
      ((address | (uint)length | (append ? 0 : f->off)) & (DISK_SECTOR_SIZE - 1)))
    return -22;
  // A bounded staging area amortizes volume locking and inode updates.
  // Never wait for it across a user fault. Contention uses the page path.
  static char staging[4 * PGSIZE] __attribute__((aligned(PGSIZE)));
  static uint busy;
  char *buffer = 0;
  uint capacity = PGSIZE;
  // A short write needs the same staging lifetime, but no alignment:
  // it cannot coalesce fragments beyond the usual single-page bound.
  if (writing && (length <= PGSIZE || !(f->off % PGSIZE)) && limit == ~0UL &&
      !(status & (LINUX_O_APPEND | LINUX_O_DIRECT | LINUX_O_SYNC)) &&
      !__atomic_exchange_n(&busy, 1, __ATOMIC_ACQUIRE)) {
    buffer = staging;
    capacity = sizeof(staging);
  }
  int done=0,error=0;
  while(done<length) {
    // The completed prefix and shared offset survive a fatal signal.
    if (killed(myproc())) { error = -4; break; }
    uint n=writing?capacity:PGSIZE-(address+done)%PGSIZE;
    if(n>(uint)(length-done))n=length-done;
    // Validate the current fragment before publishing it. A later miss,
    // fault or allocation failure still returns the completed prefix.
    if (!writing && !(status & LINUX_O_DIRECT)) {
      uint request = n;
      if (n == PGSIZE && !(f->off % PGSIZE) && length - done >= 2 * PGSIZE) {
        uint pages = (length - done) / PGSIZE;
        request = (pages < 8 ? pages : 8) * PGSIZE;
      }
      if (request > n && ext4_rw_read_cached_user(f, f->off, address + done, request)) {
        f->off += request;
        done += request;
        continue;
      }
      if (ext4_rw_read_cached_user(f, f->off, address + done, n)) {
        f->off += n;
        done += n;
        continue;
      }
    }
    if (!buffer && !(buffer = kalloc())) {
      error = -12;
      break;
    }
    append = writing && (filegetflags(f) & LINUX_O_APPEND);
    int clipped = 0;
    if (writing && !append) {
      int allowed = linux_fsize_write_count(limit, f->off, n);
      if (allowed < 0) {
        error = ext4_rw_write_error(f, f->off, 0, limit, allowed);
        break;
      }
      clipped = (uint)allowed < n;
      n = allowed;
    }
    int copied=n;
    const char *pinned = writing && !append && n >= 1024 &&
                         !(status & (LINUX_O_DIRECT | LINUX_O_SYNC))
                         ? linux_pin_private_read(myproc(), address + done, n) : 0;
    if(writing && !pinned) {
      copied=file_copy_prefix(buffer,address+done,n);
      if(copied<0) {
        if (append && limit != ~0UL)
          copied = ext4_rw_write_error(f, f->off, append, limit, copied);
        error = copied;
        break;
      }
    }
    int bad_tail=(uint)copied<n;n=copied;
    uint64 start=f->off;
    long actual=writing?ext4_rw_write_at(f,f->off,pinned ? pinned : buffer,n,append,&start,limit):
      ext4_rw_read_at(f,f->off,buffer,n);
    if (pinned) kfree((void *)PGROUNDDOWN((uint64)pinned));
    if(actual<0){error=actual;break;}
    if((uint64)actual>n)panic("ext4 IO length");
    if(!writing && actual && copyout(myproc()->mm->root,myproc()->mm->sz,address+done,buffer,actual)<0){error=-14;break;}
    if(append && actual)f->off=start;
    f->off += actual;
    done += actual;
    if (bad_tail) { error = -14; break; }
    if (clipped || actual < n) break;
  }
  if (buffer == staging)
    __atomic_store_n(&busy, 0, __ATOMIC_RELEASE);
  else if (buffer)
    kfree(buffer);
  return done ? done : error;
}

// Inode/ext4 callers hold the open-file offset lock across the whole operation.
static int
file_read_locked(struct file *f, uint64 addr, int n)
{
  const uint64 maximum = 0x7fffffffffffffffUL;
  if (f->off > maximum) return -75;
  if ((uint)n > maximum - f->off) n = maximum - f->off;
  if (!n) return 0;
  int r = 0;
  if (f->type == FD_PROC) return linux_proc_read(f,addr,n);
  if (f->type == FD_FAT) return file_fat_io(f,addr,n,0,~0UL);
  if (f->type == FD_EXT4_RW) return file_rw_io(f,addr,n,0,~0UL);
  if (f->type == FD_DEVICE) {
    if (f->major==LINUX_BLOCK_MAJOR) return linux_block_io(f,addr,n,0);
    if (f->major < 0 || f->major >= NDEV || !devsw[f->major].read)
      return -5;
    r = devsw[f->major].read(1, addr, n);
  } else if (f->type == FD_INODE) {
    char *data=kalloc();if(!data)return -12;
    while(r<n) {
      uint chunk=PGSIZE-(addr+r)%PGSIZE;if(chunk>(uint)(n-r))chunk=n-r;
      ilock(f->ip);
      int got;
      if(myproc()->syscall_abi==ABI_LINUX && f->ip->type==T_DIR)got=-21;
      else if(f->off>=f->ip->size)got=0;
      else got=readi(f->ip,0,(uint64)data,(uint)f->off,chunk);
      iunlock(f->ip);
      if(got<0){if(!r)r=got;break;}
      if(got && copyout(myproc()->mm->root,myproc()->mm->sz,addr+r,data,got)<0){if(!r)r=-14;break;}
      f->off+=got;r+=got;if(got!=chunk)break;
    }
    kfree(data);
  } else if (f->type == FD_EXT4) {
    if ((f->ext4_inode.mode & 0xf000U) == 0x4000U) return -21;
    if (f->off >= f->ext4_inode.size) return 0;
    char *scratch = kalloc(), *data = kalloc();
    if (!scratch || !data) {
      if (scratch) kfree(scratch);
      if (data) kfree(data);
      return -12;
    }
    while (r < n) {
      uint actual, chunk = PGSIZE - (addr + r) % PGSIZE;
      if (chunk > (uint)(n - r)) chunk = n - r;
      if (ext4_ro_pread(&f->ext4_volume, &f->ext4_inode, f->off,
                         data, chunk, scratch, &actual)) {
        if (!r) r = -5;
        break;
      }
      if (actual && copyout(myproc()->mm->root, myproc()->mm->sz, addr + r,
                            data, actual) < 0) {
        if (!r) r = -14;
        break;
      }
      f->off += actual;
      r += actual;
      if (actual < chunk) break;
    }
    kfree(data);
    kfree(scratch);
  } else {
    return -9;
  }
  return r == -1 ? -5 : r;
}

static int
file_write_locked(struct file *f, uint64 addr, int n, uint64 limit)
{
  int r, ret = 0;
  if (f->type == FD_FAT) return file_fat_io(f,addr,n,1,limit);
  if (f->type == FD_EXT4_RW) return file_rw_io(f,addr,n,1,limit);
  if (f->type == FD_DEVICE) {
    if (f->major==LINUX_BLOCK_MAJOR) return linux_block_io(f,addr,n,1);
    if (f->major < 0 || f->major >= NDEV || !devsw[f->major].write)
      return -5;
    ret = devsw[f->major].write(1, addr, n);
  } else if (f->type == FD_INODE) {
    // write a few blocks at a time to avoid exceeding
    // the maximum log transaction size, including
    // i-node, indirect block, allocation blocks,
    // and 2 blocks of slop for non-aligned writes.
    int max = NATIVE_WRITE_CHUNK;
    char *data=kalloc();if(!data)return -12;
    int i = 0, error = -28;
    while (i < n) {
      int n1 = n - i;
      if (n1 > max)
        n1 = max;

      char probe;
      int bad_arg = copyin(myproc()->mm->root,myproc()->mm->sz,&probe,addr+i,1) < 0;
      if (bad_arg && limit == ~0UL) { error = -14; break; }
      int bad_tail=0;
      uint flags = filegetflags(f);
      begin_op();
      ilock(f->ip);
      // Independently opened append descriptions must select EOF under the
      // inode lock for each existing log-sized chunk. Large writes can still
      // interleave at chunk boundaries; this does not add sparse-file writes.
      uint64 position = flags & LINUX_O_APPEND ? f->ip->size : f->off;
      r = f->ip->type == T_FILE ? linux_fsize_write_count(limit, position, n1) : n1;
      int clipped = r < n1;
      if (r >= 0) {
        n1 = r;
        if (bad_arg) {
          r = -14;
        } else if (position > f->ip->size) {
          r = -22;
        } else if (position >= MAXFILE * BSIZE) {
          r = -27;
        } else {
          if ((uint)n1 > MAXFILE * BSIZE - position)
            n1 = MAXFILE * BSIZE - position;
          int copied = file_copy_prefix(data, addr + i, n1);
          if (copied < 0) {
            r = copied;
          } else {
            bad_tail = copied < n1;
            n1 = copied;
            r = writei(f->ip, 0, (uint64)data, (uint)position, n1);
          }
        }
      }
      if (r > 0)
        f->off = position + r;
      iunlock(f->ip);
      end_op();

      if (r > 0) i += r;
      if (r < 0) error = r == -1 ? -5 : r;
      if(bad_tail){error=-14;break;}
      if (clipped || r != n1) {
        // Limit or error from writei.
        break;
      }
    }
    kfree(data);ret = i || !n ? i : error;
  } else if (f->type == FD_EXT4) {
    return -30;
  } else {
    return -9;
  }
  return ret == -1 ? -5 : ret;
}

int
fileseekable(struct file *f)
{
  return f->type == FD_INODE || f->type == FD_EXT4 || f->type == FD_PROC ||
         f->type == FD_FAT || f->type == FD_EXT4_RW || f->type == FD_MEMFD ||
         (f->type == FD_DEVICE && f->major == LINUX_BLOCK_MAJOR);
}

// Serialize the write and flush under the OFD lock, after dropping backend
// I/O locks. filesync does not acquire the OFD lock. Commit progress only
// after success, because a failed flush cannot undo already-written bytes.
static long
file_write_sync(struct file *f, long written, uint flags)
{
  if (written <= 0 || !(flags & LINUX_O_DSYNC)) return written;
  switch (f->type) {
  case FD_INODE:
  case FD_FAT:
  case FD_EXT4_RW:
    break;
  case FD_DEVICE:
    if (f->major == LINUX_BLOCK_MAJOR) break;
    return written;
  default:
    return written;
  }

  // This backend flushes all file metadata even for data-integrity writes.
  int rc = filesync(f);
  return rc ? rc : written;
}

// A nonnegative position is private to this call. -1 uses the shared offset.
long
filevector(struct file *f, struct file_iovec **pages, int count, int total,
           int writing, long position)
{
  _Static_assert(sizeof(struct file_iovec) * FILE_IOV_PER_PAGE == PGSIZE,
                 "iovec page layout");
  if (writing ? !f->writable : !f->readable) return -9;
  if (f->type == FD_SOCKET)
    return linux_socket_vector(f, pages, count, total, writing);
  if (f->type == FD_TIMERFD) {
    if (writing) return -22;
    return total ? linux_timerfd_read(f, pages, count, total) : 0;
  }
  if (f->type == FD_PERF) return writing ? -22 : linux_perf_read(f->perf, pages, count, total);
  if (f->type == FD_SIGNALFD)
    return writing ? -22 : linux_signalfd_read(f, pages, count, total);
  if (f->type == FD_EVENTFD)
    return linux_eventfd_vector(f, pages, count, total, writing);
  if (f->type == FD_INOTIFY) {
    long done = 0;
    for (int i = 0; i < count; i++) {
      struct file_iovec *v = file_iov_at(pages, i);
      int remaining = total - done;
      int length = v->len < (uint)remaining ? v->len : remaining;
      long result = linux_inotify_read(f, v->base, length);
      if (result < 0) return done ? done : result;
      done += result;
      if (result != length || done == total) break;
    }
    return done;
  }
  if (f->type == FD_FSCONTEXT) return writing ? -22 : -61;
  if (!total) return 0;
  if (writing && f->type == FD_PROC)
    return linux_proc_write(f, pages, count, total, position);
  if (f->type == FD_PIPE)
    return pipevector(f->pipe, pages, count, total, writing,
                      !!(filegetflags(f) & LINUX_O_NONBLOCK));
  if (f->type == FD_MEMFD) {
    int rc = acquiresleep_interruptible(&f->ext4_lock);
    if (rc < 0) return -LINUX_ERESTARTSYS;
    uint64 cursor = position >= 0 ? (uint64)position : f->off;
    uint64 next = cursor;
    uint flags = filegetflags(f);
    long result = linux_memfd_io(f->memfd, pages, count, total, writing, cursor, flags, &next);
    if (result > 0 && position < 0) f->off = next;
    releasesleep(&f->ext4_lock);
    return result;
  }
  int offset = fileseekable(f);
  uint64 saved = 0;
  if (offset) {
    if (myproc()->syscall_abi == ABI_LINUX) {
      if (acquiresleep_interruptible(&f->ext4_lock) < 0)
        return -LINUX_ERESTARTSYS;
    } else acquiresleep(&f->ext4_lock);
    saved = f->off;
    if (position >= 0) f->off = position;
  }
  uint64 limit = writing ? linux_fsize_current() : ~0UL;
  int done = 0, error = 0;
  for (int i = 0; i < count && done < total; i++) {
    struct file_iovec *v = file_iov_at(pages, i);
    int len = v->len < (uint)(total - done) ? v->len : total - done;
    if (!len) continue;
    if (v->base > ~0UL - (uint)len) { error = -14; break; }
    // Device readv is outside the current contract: repeated console reads
    // can block again after progress. Scalar console reads remain supported.
    if (!writing && position < 0 && f->type == FD_DEVICE && count > 1 &&
        f->major != LINUX_DEVICE_URANDOM) { error = -95; break; }
    int n = writing ? file_write_locked(f, v->base, len, limit) :
                      file_read_locked(f, v->base, len);
    if (n < 0) { error = n; break; }
    if (!n && writing) { error = -14; break; }
    done += n;
    if (n != len) break;
  }
  long result = done ? done : error;
  if (offset) {
    if (writing && done) result = file_write_sync(f, done, filegetflags(f));
    if (position >= 0 || (done && result < 0)) f->off = saved;
    releasesleep(&f->ext4_lock);
  }
  return result;
}

int
fileread(struct file *f, uint64 addr, int n)
{
  if (n < 0) return -1;
  struct file_iovec v = {addr, n}, *pages[] = {&v};
  int result = filevector(f, pages, 1, n, 0, -1);
  return result < 0 && myproc()->syscall_abi != ABI_LINUX ? -1 : result;
}

int
filepread(struct file *f, uint64 addr, int n, uint64 position)
{
  if (!f->readable) return -9;
  if (position > 0x7fffffffffffffffUL || n < 0) return -22;
  if (!fileseekable(f))
    return -29; // ESPIPE: streams have no positional-read contract.
  if (!n) return 0;
  if (f->type == FD_MEMFD) {
    struct file_iovec v = {addr, n}, *pages[] = {&v};
    return filevector(f, pages, 1, n, 0, position);
  }
  if (acquiresleep_interruptible(&f->ext4_lock) < 0) return -LINUX_ERESTARTSYS;
  // Every read/write/vector/seek/getdents position consumer takes ext4_lock.
  // Current independent-mm tasks cannot concurrently close this task's fd.
  // Keep the lock across the temporary position and restore it on every result,
  // including partial reads and errors; dup/fork peers never observe it.
  uint64 saved = f->off;
  f->off = position;
  int result = file_read_locked(f, addr, n);
  f->off = saved;
  releasesleep(&f->ext4_lock);
  return result;
}

int
filepwrite(struct file *f, uint64 addr, int n, uint64 position)
{
  if (!f->writable) return -9;
  if (position > 0x7fffffffffffffffUL || n < 0) return -22;
  if (f->type == FD_PROC) {
    struct file_iovec v = {addr, n}, *pages[] = {&v};
    return linux_proc_write(f, pages, 1, n, position);
  }
  if (f->type == FD_MEMFD) {
    struct file_iovec v = {addr, n}, *pages[] = {&v};
    return filevector(f, pages, 1, n, 1, position);
  }
  if (f->type != FD_INODE && f->type != FD_FAT && f->type != FD_EXT4_RW &&
      !(f->type == FD_DEVICE && f->major == LINUX_BLOCK_MAJOR))
    return -29; // ESPIPE: streams have no positional-write contract.
  if (!n) return 0;
  if (acquiresleep_interruptible(&f->ext4_lock) < 0) return -LINUX_ERESTARTSYS;
  uint64 saved = f->off;
  f->off = position;
  int result = file_write_locked(f, addr, n, linux_fsize_current());
  f->off = saved;
  if (result > 0) result = file_write_sync(f, result, filegetflags(f));
  releasesleep(&f->ext4_lock);
  return result;
}

static int
file_data_type(struct file *f)
{
  uint mode;
  switch (f->type) {
  case FD_INODE: {
    ilock(f->ip);
    int type = f->ip->type;
    iunlock(f->ip);
    return type;
  }
  case FD_EXT4:    mode = f->ext4_inode.mode; break;
  case FD_EXT4_RW: mode = f->rw_stat.mode; break;
  case FD_FAT:     return f->fat_node.attr & FAT16_ATTR_DIRECTORY ? T_DIR : T_FILE;
  case FD_PROC:    return linux_proc_is_dir(f->special_kind) ? T_DIR : 0;
  default:         return 0;
  }
  mode &= 0170000;
  return mode == 0100000 ? T_FILE : mode == 0040000 ? T_DIR : 0;
}

static int
file_regular(struct file *f)
{
  return file_data_type(f) == T_FILE;
}

static long
file_transfer_fat(struct file *f, uint64 position, char *data, uint length, int writing)
{
  uint done = 0;
  linux_mount_lock(f->mount);
  struct fat16_volume *volume = linux_mount_volume(f->mount);
  int error = fat16_refresh(volume, &f->fat_node);
  if (!error) {
    if (writing)
      error = fat16_pwrite(volume, &f->fat_node, position, data, length, &done);
    else
      error = fat16_pread(volume, &f->fat_node, position, data, length, &done);
  }
  linux_mount_unlock(f->mount);
  return done ? (long)done : error;
}

// These operations use kernel buffers and never move either OFD position.
static long
file_transfer_read(struct file *f, uint64 position, char *data, uint length, char *scratch)
{
  if (f->type == FD_EXT4_RW) return ext4_rw_read_at(f, position, data, length);
  if (f->type == FD_FAT) return file_transfer_fat(f, position, data, length, 0);
  if (f->type == FD_EXT4) {
    uint done;
    if (ext4_ro_pread(&f->ext4_volume, &f->ext4_inode, position,
                      data, length, scratch, &done)) return -5;
    return done;
  }

  ilock(f->ip);
  int done = position >= f->ip->size ? 0 : readi(f->ip, 0, (uint64)data, (uint)position, length);
  iunlock(f->ip);
  return done == -1 ? -5 : done;
}

static long
file_transfer_write(struct file *f, uint64 position, char *data, uint length,
                    int grow_native_hole)
{
  if (f->type == FD_EXT4_RW) {
    uint64 start;
    return ext4_rw_write_at(f, position, data, length, 0, &start, ~0UL);
  }
  if (f->type == FD_FAT) return file_transfer_fat(f, position, data, length, 1);

  begin_op();
  ilock(f->ip);
  int done;
  uint old_size = f->ip->size;
  if (position > old_size && !grow_native_hole) {
    done = -22;
  } else if (position >= MAXFILE * BSIZE) {
    done = -27;
  } else {
    if (length > MAXFILE * BSIZE - position)
      length = MAXFILE * BSIZE - position;
    // writei() starts at or below EOF. The gap is sparse and gets published
    // in the same journal transaction as the copied data.
    if (position > old_size) f->ip->size = position;
    done = writei(f->ip, 0, (uint64)data, (uint)position, length);
    if (!done) {
      if (position > old_size) {
        uint64 mtime = f->ip->mtime, ctime = f->ip->ctime;
        uint mtime_ns = f->ip->mtime_ns, ctime_ns = f->ip->ctime_ns;
        ushort time_valid = f->ip->time_valid;
        itrunc_size(f->ip, old_size);
        f->ip->mtime = mtime;
        f->ip->ctime = ctime;
        f->ip->mtime_ns = mtime_ns;
        f->ip->ctime_ns = ctime_ns;
        f->ip->time_valid = time_valid;
        iupdate(f->ip);
      }
      done = -28;
    }
  }
  iunlock(f->ip);
  end_op();
  return done == -1 ? -5 : done;
}

// A pipe transfer retries the unwritten source tail. If the file size
// limit rejects that tail, Linux reports the prefix and still queues SIGXFSZ.
static long
file_transfer_write_limited(struct file *f, uint64 position, char *data, uint length,
                            uint64 limit, int *hit)
{
  int allowed = linux_fsize_write_count(limit, position, length);
  if (allowed < 0) {
    *hit = 1;
    return allowed;
  }
  long done = file_transfer_write(f, position, data, allowed, 0);
  *hit = done == allowed && (uint)allowed < length;
  return done;
}

#define LINUX_FADV_NORMAL 0
#define LINUX_FADV_WILLNEED 3
#define LINUX_FADV_NOREUSE 5
#define FADV_PREFETCH_PAGES 16

int
filefadvise(struct file *f, long offset, long length, int advice)
{
  if (filegetflags(f) & LINUX_O_PATH) return -9;
  if (f->type == FD_PIPE) return -29;
  if (length < 0 || advice < LINUX_FADV_NORMAL || advice > LINUX_FADV_NOREUSE)
    return -22;

  // Only advise the native block cache and the immutable ext4 read cache.
  // Other backends have no generic data-cache policy to adjust. Hints that
  // affect eviction or access patterns are optional and do not change I/O.
  if (advice != LINUX_FADV_WILLNEED || offset < 0 ||
      (f->type != FD_EXT4 && f->type != FD_INODE) || !file_regular(f))
    return 0;

  uint64 position = (uint64)offset & ~(uint64)(PGSIZE - 1);
  uint64 budget = FADV_PREFETCH_PAGES * PGSIZE;
  uint64 span = (uint64)length + (uint64)offset - position;
  if (length && span < budget) budget = span;

  char *data = kalloc();
  char *scratch = f->type == FD_EXT4 ? kalloc() : 0;
  if (data && (f->type != FD_EXT4 || scratch)) {
    // Populate at most a small window. EOF, I/O errors and interruption stop
    // the hint without consuming data or changing the open file position.
    for (uint64 done = 0; done < budget; done += PGSIZE) {
      if (linux_signal_wait_interrupt(myproc())) break;
      if (file_transfer_read(f, position + done, data, PGSIZE, scratch) != PGSIZE)
        break;
    }
  }
  if (scratch) kfree(scratch);
  if (data) kfree(data);
  return 0;
}

int
filereadahead(struct file *f, long offset, uint64 count)
{
  if (!f->readable || (filegetflags(f) & LINUX_O_PATH)) return -9;
  // Only these backends retain data fetched by the existing bounded hint.
  if ((f->type != FD_INODE && f->type != FD_EXT4) || !file_regular(f))
    return -22;
  if (count > 0x7fffffffffffffffUL) return -22;
  return filefadvise(f, offset, (long)count, LINUX_FADV_WILLNEED);
}

// Stage a bounded prefix before one socket send. A datagram stays one message
// when its file data spans several pages.
static long
sendfile_to_socket(struct file *out, struct file *in, uint64 source, uint64 count,
                   char *scratch)
{
  enum { MAX_PAGES = (LINUX_IPV4_DGRAM_PAYLOAD_MAX + PGSIZE - 1) / PGSIZE };
  struct file_iovec vector[MAX_PAGES], *pages[] = {vector};
  uint total = 0, entries = 0;
  long result = 0;
  if (count > LINUX_IPV4_DGRAM_PAYLOAD_MAX) count = LINUX_IPV4_DGRAM_PAYLOAD_MAX;
  while (total < count) {
    result = linux_signal_wait_interrupt(myproc());
    if (result) break;
    char *data = kalloc();
    if (!data) { result = -12; break; }
    uint length = count - total < PGSIZE ? count - total : PGSIZE;
    result = file_transfer_read(in, source + total, data, length, scratch);
    if (result <= 0) { kfree(data); break; }
    if (result > length) panic("sendfile socket read length");
    vector[entries++] = (struct file_iovec){(uint64)data, result};
    total += result;
    if ((uint)result < length) break;
  }
  if (total) {
    result = linux_signal_wait_interrupt(myproc());
    if (!result) result = linux_socket_file_vector(out, pages, entries, total);
  }
  for (uint i = 0; i < entries; i++) kfree((void *)vector[i].base);
  return result;
}

long
filesendfile(struct file *out, struct file *in, long *position, uint64 count)
{
  const uint64 max_offset = 0x7fffffffffffffffUL;
  if (!in || !in->readable) return -9;
  if (position && !fileseekable(in)) return -29;
  if (count > max_offset ||
      (position && (*position < 0 || count > max_offset - (uint64)*position))) return -22;
  if (!out || !out->writable) return -9;
  int socket_output = out->type == FD_SOCKET;
  if (!file_regular(in) || (!socket_output && !file_regular(out))) return -22;
  if (out->type == FD_EXT4) return -30;

  // Regular-file OFDs are locked in table order and dup aliases share a
  // lock. Socket output has no file position and locks its own queue.
  struct file *first = socket_output || in < out ? in : out;
  struct file *second = socket_output || first == out ? in : out;
  if (acquiresleep_interruptible(&first->ext4_lock) < 0)
    return -LINUX_ERESTARTSYS;
  if (first != second && acquiresleep_interruptible(&second->ext4_lock) < 0) {
    releasesleep(&first->ext4_lock);
    return -LINUX_ERESTARTSYS;
  }

  uint64 source = position ? (uint64)*position : in->off;
  uint64 destination = socket_output ? 0 : out->off;
  long error = -22, done = 0;
  char *data = 0, *scratch = 0;
  uint64 fsize = socket_output ? ~0UL : linux_fsize_current();
  int fsize_hit = 0;
  if (source > max_offset || count > max_offset - source) goto finish;
  if (count > 0x7ffff000UL) count = 0x7ffff000UL;
  uint flags = socket_output ? 0 : filegetflags(out);
  if (!socket_output && (destination > max_offset || count > max_offset - destination ||
                         (flags & LINUX_O_APPEND))) goto finish;
  error = 0;
  if (!count) goto finish;
  if (!socket_output) data = kalloc();
  if (in->type == FD_EXT4) scratch = kalloc();
  if ((!socket_output && !data) || (in->type == FD_EXT4 && !scratch)) {
    error = -12;
    goto finish;
  }

  if (socket_output) {
    error = sendfile_to_socket(out, in, source, count, scratch);
    if (error > 0) { done = error; source += done; }
    goto commit;
  }
  uint capacity = out->type == FD_INODE ? NATIVE_WRITE_CHUNK : PGSIZE;
  while ((uint64)done < count) {
    error = linux_signal_wait_interrupt(myproc());
    if (error) break;
    uint length = count - done < capacity ? count - done : capacity;
    long available = file_transfer_read(in, source, data, length, scratch);
    if (available <= 0) {
      error = available;
      break;
    }
    if (available > length) panic("sendfile read length");
    long transferred = file_transfer_write_limited(out, destination, data, available, fsize, &fsize_hit);
    if (transferred > available) panic("sendfile write length");
    transferred = file_write_sync(out, transferred, flags);
    if (transferred < 0) {
      error = transferred;
      break;
    }
    source += transferred;
    destination += transferred;
    done += transferred;
    if (fsize_hit || transferred < length) break;
  }
commit:
  if (done) {
    if (!socket_output) out->off = destination;
    if (position) *position = source;
    else in->off = source;
  }

finish:
  if (scratch) kfree(scratch);
  if (data) kfree(data);
  if (second != first) releasesleep(&second->ext4_lock);
  releasesleep(&first->ext4_lock);
  if (fsize_hit) {
    int limit_error = linux_fsize_result(-LINUX_EFSIZE_LIMIT);
    if (error == -LINUX_EFSIZE_LIMIT) error = limit_error;
  }
  return done ? done : error;
}

// One endpoint is a pipe. Preserve the pipe contents and the OFD position
// when the destination rejects a chunk, and return any committed prefix.
long
filesplice(struct pipe *pi, struct file *f, long *offset, int count, int to_pipe, int nonblock)
{
  if (!file_regular(f)) return -22;
  if (!to_pipe && (filegetflags(f) & LINUX_O_APPEND)) return -22;
  if (!to_pipe && f->type == FD_EXT4) return -30;
  if (offset && (*offset < 0 || count > 0x7fffffffffffffffUL - (uint64)*offset)) return -22;
  char *data = kalloc();
  char *scratch = f->type == FD_EXT4 ? kalloc() : 0;
  long result = -12;
  int done = 0, fsize_hit = 0;
  if (!data || (f->type == FD_EXT4 && !scratch)) goto finish;

  int limit = !to_pipe && f->type == FD_INODE ? NATIVE_WRITE_CHUNK : PGSIZE;
  uint64 fsize = to_pipe ? ~0UL : linux_fsize_current();
  while (done < count) {
    result = pipe_splice_wait(pi, to_pipe, nonblock || done);
    if (result <= 0) break;
    if (acquiresleep_interruptible(&f->ext4_lock) < 0) {
      result = -LINUX_ERESTARTSYS;
      break;
    }
    uint64 pos = offset ? (uint64)*offset : f->off;
    uint size = count - done;
    if (size > limit) size = limit;
    uint flags = to_pipe ? 0 : filegetflags(f);
    int reserved = 0;
    if (pos > 0x7fffffffffffffffUL - size || (flags & LINUX_O_APPEND)) {
      result = -22;
    } else if (to_pipe) {
      result = file_transfer_read(f, pos, data, size, scratch);
      if (result > 0) result = pipe_splice_write(pi, data, result);
    } else {
      result = pipe_splice_peek(pi, data, size);
      if (result > 0) {
        result = file_transfer_write_limited(f, pos, data, result, fsize, &fsize_hit);
        reserved = 1;
        result = file_write_sync(f, result, flags);
        pipe_splice_finish(pi, result > 0 ? result : 0);
      }
    }
    if (result > 0) {
      if (offset) *offset = pos + result;
      else f->off = pos + result;
      done += result;
    }
    releasesleep(&f->ext4_lock);
    if (result == -11 && !reserved && !done && !nonblock) continue;
    if (fsize_hit || result <= 0) break;
  }

finish:
  if (scratch) kfree(scratch);
  if (data) kfree(data);
  if (fsize_hit) {
    int limit_error = linux_fsize_result(-LINUX_EFSIZE_LIMIT);
    if (result == -LINUX_EFSIZE_LIMIT) result = limit_error;
  }
  return done ? done : result;
}

static int
file_transfer_lock(struct file *in, struct file *out)
{
  struct file *first = in < out ? in : out;
  struct file *second = in < out ? out : in;
  if (acquiresleep_interruptible(&first->ext4_lock) < 0) return -LINUX_ERESTARTSYS;
  if (first != second && acquiresleep_interruptible(&second->ext4_lock) < 0) {
    releasesleep(&first->ext4_lock);
    return -LINUX_ERESTARTSYS;
  }
  return 0;
}

static void
file_transfer_unlock(struct file *in, struct file *out)
{
  struct file *first = in < out ? in : out;
  struct file *second = in < out ? out : in;
  if (first != second) releasesleep(&second->ext4_lock);
  releasesleep(&first->ext4_lock);
}

// Neither offset belongs to an OFD here. Callers commit both positions only
// after this routine reports the actual copied prefix.
static long
file_transfer(struct file *out, struct file *in, uint64 source, uint64 destination,
              uint64 count, int grow_native_hole)
{
  if (!count) return 0;
  char *data = kalloc();
  char *scratch = in->type == FD_EXT4 ? kalloc() : 0;
  long error = -12, done = 0;
  if (!data || (in->type == FD_EXT4 && !scratch)) goto finish;
  uint capacity = out->type == FD_INODE ? NATIVE_WRITE_CHUNK : PGSIZE;
  while ((uint64)done < count) {
    error = linux_signal_wait_interrupt(myproc());
    if (error) break;
    uint length = count - done < capacity ? count - done : capacity;
    long available = file_transfer_read(in, source + done, data, length, scratch);
    if (available <= 0) { error = available; break; }
    if (available > length) panic("file transfer read length");
    long transferred = file_transfer_write(out, destination + done, data, available,
                                           grow_native_hole);
    if (transferred < 0) { error = transferred; break; }
    if (transferred > available) panic("file transfer write length");
    done += transferred;
    if (transferred < length) break;
  }
finish:
  if (scratch) kfree(scratch);
  if (data) kfree(data);
  return done ? done : error;
}

static int
copy_range_same_volume(struct file *in, struct file *out)
{
  if (in->type != out->type) return 0;
  if (in->type == FD_INODE) return in->ip->dev == out->ip->dev;
  if (in->type == FD_FAT) return in->mount == out->mount;
  if (in->type == FD_EXT4_RW) return in->rw_mount == out->rw_mount;
  return in->ext4_volume.read == out->ext4_volume.read &&
         in->ext4_volume.ctx == out->ext4_volume.ctx;
}

static int
copy_range_same_inode(struct file *in, struct file *out)
{
  if (in->type == FD_INODE) return in->ip == out->ip;
  if (in->type == FD_FAT) return in->fat_node.entry_offset == out->fat_node.entry_offset;
  return in->rw_stat.ino == out->rw_stat.ino;
}

static int
copy_range_size(struct file *in, uint64 *size)
{
  if (in->type == FD_INODE) {
    ilock(in->ip);
    *size = in->ip->size;
    iunlock(in->ip);
    return 0;
  }
  if (in->type == FD_FAT) {
    linux_mount_lock(in->mount);
    int error = fat16_refresh(linux_mount_volume(in->mount), &in->fat_node);
    *size = in->fat_node.size;
    linux_mount_unlock(in->mount);
    return error;
  }
  struct ext4_rw_stat st;
  int error = ext4_rw_stat(in, &st);
  if (!error) *size = st.size;
  return error;
}

static int
copy_range_limit(struct file *out, uint64 *limit)
{
  if (out->type == FD_INODE) { *limit = MAXFILE * BSIZE; return 0; }
  if (out->type == FD_FAT) { *limit = 0xffffffffUL; return 0; }
  return ext4_rw_file_limit(out, limit);
}

long
filecopyrange(struct file *in, long *in_position, struct file *out,
              long *out_position, uint64 count)
{
  int input_type = file_data_type(in), output_type = file_data_type(out);
  if (input_type == T_DIR || output_type == T_DIR) return -21;
  if (input_type != T_FILE || output_type != T_FILE) return -22;
  if (!in->readable || !out->writable || (filegetflags(out) & LINUX_O_APPEND)) return -9;
  if (!copy_range_same_volume(in, out)) return -18;
  if (out->type == FD_EXT4) return -30;
  uint64 fsize = linux_fsize_current();
  int lock_error = file_transfer_lock(in, out);
  if (lock_error) return lock_error;

  uint64 source = in_position ? (uint64)*in_position : in->off;
  uint64 destination = out_position ? (uint64)*out_position : out->off;
  long result = -75;
  if (count > ~0UL - source || count > ~0UL - destination) goto finish;
  result = -22;
  if (source > 0x7fffffffffffffffUL || destination > 0x7fffffffffffffffUL) goto finish;
  uint64 size = 0, limit;
  result = copy_range_size(in, &size);
  if (result) goto finish;
  if (source >= size) count = 0;
  else if (count > size - source) count = size - source;
  // copy_file_range clips a positive prefix without a signal, but sends
  // SIGXFSZ when there is data and the starting offset is already at the limit.
  if (count && destination >= fsize) { result = -LINUX_EFSIZE_LIMIT; goto finish; }
  if (count && count > fsize - destination) count = fsize - destination;
  result = copy_range_limit(out, &limit);
  if (result) goto finish;
  if (destination >= limit) { result = -27; goto finish; }
  if (count > limit - destination) count = limit - destination;
  if (copy_range_same_inode(in, out) && destination < source + count &&
      source < destination + count) { result = -22; goto finish; }
  if (count > 0x7ffff000UL) count = 0x7ffff000UL;

  // Linux updates the destination's times before copying a nonempty
  // range. The ext4 writer refreshes data and size but owns no wall clock.
  if (count && out->type == FD_EXT4_RW) {
    uint64 now;
    result = boot_realtime_ns(&now);
    if (result) goto finish;
    struct ext4_rw_stat times = {
      .mtime = now / 1000000000UL, .mtime_ns = now % 1000000000UL,
      .ctime = now / 1000000000UL, .ctime_ns = now % 1000000000UL,
    };
    result = ext4_rw_set_times(out, &times, INODE_TIME_MTIME);
    if (result) goto finish;
  }
  result = file_transfer(out, in, source, destination, count, 1);
  if (result > 0) {
    if (in_position) *in_position = source + result;
    else in->off = source + result;
    if (out_position) *out_position = destination + result;
    else out->off = destination + result;
  }
finish:
  file_transfer_unlock(in, out);
  return linux_fsize_result(result);
}

int
filetruncate(struct file *f, uint64 size)
{
  if (size > 0x7fffffffffffffffUL) return -22;
  // The descriptor was already validated by fdget. Linux reports EINVAL for
  // a valid descriptor that is not open for writing, rather than EBADF.
  if (!f->writable) return -22;
  if (f->type == FD_MEMFD) return linux_memfd_truncate(f->memfd, size);
  if (acquiresleep_interruptible(&f->ext4_lock) < 0) return -LINUX_ERESTARTSYS;

  uint64 limit = linux_fsize_current();
  int result;
  if (f->type == FD_INODE) {
    begin_op();
    ilock(f->ip);
    if (f->ip->type != T_FILE) result = -22;
    else if (f->ip->mmap_refs) result = -16;
    else {
      result = linux_fsize_grow(limit, f->ip->size, size);
      if (!result)
        result = size > MAXFILE * BSIZE ? -27 : itrunc_size(f->ip, (uint)size);
    }
    iunlock(f->ip);
    end_op();
  } else if (f->type == FD_FAT) {
    linux_mount_lock(f->mount);
    result = fat16_truncate_limited(linux_mount_volume(f->mount), &f->fat_node, size, limit);
    linux_mount_unlock(f->mount);
  } else if (f->type == FD_EXT4_RW) {
    result = ext4_rw_truncate(f, size, limit);
  } else if (f->type == FD_EXT4) {
    result = -30;
  } else {
    result = -22;
  }

  releasesleep(&f->ext4_lock);
  return result;
}

int
filesync(struct file *f)
{
  if (f->type == FD_MEMFD) return 0;
  if (f->type == FD_INODE) {
    int rc = linux_mmap_sync_inode(f->ip);
    if (rc) return rc;
    // The page-cache writeback may share log transactions with other callers.
    // Wait for their commit before issuing the device's stable-storage flush.
    log_sync();
    return disk_flush(DISK_NATIVE);
  }
  if (f->type == FD_FAT) {
    linux_mount_lock(f->mount);
    int rc = disk_flush(DISK_FAT);
    linux_mount_unlock(f->mount);
    return rc;
  }
  if(f->type==FD_EXT4_RW)return ext4_rw_sync(f);
  if (f->type == FD_DEVICE && f->major == LINUX_BLOCK_MAJOR) {
    return linux_block_sync(f->ip->minor);
  }
  // A read-only ext4 descriptor cannot have dirty file data in this kernel.
  if (f->type == FD_EXT4 && !f->writable) return 0;
  if (f->type == FD_NONE) return -9;
  return -22;
}

int
filesyncrange(struct file *f, uint64 offset, uint64 length, int flags)
{
  enum { WAIT_BEFORE = 1, WRITE = 2, WAIT_AFTER = 4 };
  const uint64 max_offset = 0x7fffffffffffffffUL;
  if ((flags & ~(WAIT_BEFORE | WRITE | WAIT_AFTER)) ||
      offset > max_offset || length > max_offset - offset)
    return -22;

  // Dirty shared pages are tracked at page granularity. A zero byte count
  // extends to EOF, and end is exclusive.
  uint64 start = PGROUNDDOWN(offset);
  uint64 end = length ? PGROUNDUP(offset + length) : ~0UL;
  switch (f->type) {
  case FD_INODE:
    if (flags & WRITE) {
      int result = linux_mmap_sync_inode_range(f->ip, start, end);
      if (result) return result;
    }
    if (flags) log_sync();
    return 0;
  case FD_EXT4_RW:
    if (!flags) return 0;
    return ext4_rw_sync_range(f, start, end, flags & WRITE,
                              flags & WAIT_BEFORE);
  case FD_EXT4:
  case FD_PROC:
    return 0; // Read-only objects have no dirty pages.
  case FD_FAT:
    return flags & WRITE ? filesync(f) : 0;
  case FD_DEVICE:
    if (f->major != LINUX_BLOCK_MAJOR) return -29;
    return flags ? filesync(f) : 0;
  default:
    return -29;
  }
}

int
filewrite(struct file *f, uint64 addr, int n)
{
  if (n < 0) return -1;
  struct file_iovec v = {addr, n}, *pages[] = {&v};
  int result = filevector(f, pages, 1, n, 1, -1);
  return result < 0 && myproc()->syscall_abi != ABI_LINUX ? -1 : result;
}

long
fileseek(struct file *f, long delta, int whence)
{
  if (f->type == FD_EVENTFD || f->type == FD_SIGNALFD) return (uint)whence > 4 ? -22 : 0;
  if (whence != 3 && whence != 4)
    return fileoffset(f, delta, whence, 1);
  if (!fileseekable(f)) return -29;
  if (f->type != FD_EXT4_RW) return -22;
  if (delta < 0) return -6;

  acquiresleep(&f->ext4_lock);
  uint64 offset;
  int error = ext4_rw_data_offset(f, delta, whence == 3, &offset);
  if (!error) f->off = offset;
  releasesleep(&f->ext4_lock);
  return error ? error : (long)offset;
}

static long
seek_position(uint64 base, long delta)
{
  const uint64 maximum = 0x7fffffffffffffffUL;
  long result;
  if (delta < 0) {
    uint64 magnitude = -(uint64)delta; // also represents LONG_MIN safely
    if (magnitude > base) result = -22;
    else result = base - magnitude > maximum ? -75 : (long)(base - magnitude);
  } else if (base > maximum || (uint64)delta > maximum - base) {
    result = -75;
  } else result = base + delta;
  return result;
}

// A single-CPU entry holds IRQs off. An idle lock excludes any
// unfinished seek, read, write or transient pread/pwrite offset.
int
fileseek_ready(struct file *f, long delta, int whence)
{
  if ((uint)whence > 1 || f->ext4_lock.locked || f->ext4_lock.waiters)
    return -1;
  long pos = seek_position(whence ? f->off : 0, delta);
  // The ready-entry ABI returns int. Re-enter full dispatch without
  // publishing an offset if the result needs an error or more bits.
  if (pos < 0 || pos > 0x7fffffff) return -1;
  f->off = pos;
  return pos;
}

// Resolve SEEK_CUR and SEEK_END for both lseek and byte-range locks.
long
fileoffset(struct file *f, long delta, int whence, int move)
{
  if (!fileseekable(f)) return -29;
  if (whence < 0 || whence > 2) return -22;
  if (whence == 2 && f->type == FD_PROC &&
      (f->special_kind == PROC_MAPS || f->special_kind == PROC_PAGEMAP)) return -22;
  acquiresleep(&f->ext4_lock);
  uint64 base = whence == 1 ? f->off : 0;
  if (whence == 2) {
    if (f->type == FD_INODE) {
      ilock(f->ip);
      base = f->ip->size;
      iunlock(f->ip);
    } else if(f->type==FD_EXT4_RW) {
      struct ext4_rw_stat st;int rc=ext4_rw_stat(f,&st);
      if(rc){releasesleep(&f->ext4_lock);return rc;}base=st.size;
    } else if(f->type==FD_FAT) {
      linux_mount_lock(f->mount);
      int rc=fat16_refresh(linux_mount_volume(f->mount),&f->fat_node);
      base=f->fat_node.size;linux_mount_unlock(f->mount);
      if(rc){releasesleep(&f->ext4_lock);return rc;}
    } else if(f->type==FD_DEVICE) {
      int rc=disk_capacity(f->ip->minor,&base);
      if(rc){releasesleep(&f->ext4_lock);return rc;}
    } else if (f->type == FD_PROC) {
      base = linux_proc_writable(f->special_kind) ? 0 : f->special_size;
    } else if (f->type == FD_MEMFD) {
      struct linux_memfd_info info;
      linux_memfd_stat(f->memfd, &info);
      base = info.size;
    } else base = f->ext4_inode.size;
  }
  long result = seek_position(base, delta);
  if (result >= 0 && move) f->off = result;
  releasesleep(&f->ext4_lock);
  return result;
}

int linux_mount_cover_busy(const char *path)
{
  uint n=strlen(path);int busy=0;acquire(&ftable.lock);
  for(struct file *f=ftable.file;f<ftable.file+NFILE;f++) {
    // A native descriptor may refer to a path deeper than MAXPATH. Without a
    // canonical name, conservatively reject coverage rather than guess.
    if(f->ref && f->type==FD_INODE && !f->linux_path[0]){busy=1;break;}
    int lower_dir = f->type == FD_EXT4 && (f->ext4_inode.mode & 0170000) == 0040000;
    if(f->ref && (f->type==FD_INODE||f->type==FD_DEVICE||f->rw_mount||lower_dir) && f->linux_path[0] &&
       !strncmp(f->linux_path,path,n)&&(!f->linux_path[n]||f->linux_path[n]=='/')){busy=1;break;}
  }
  release(&ftable.lock);return busy;
}

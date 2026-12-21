//
// File-system system calls.
// Mostly argument checking, since we don't trust
// user code, and calls into file.c and fs.c.
//

#include "types.h"
#include "arch.h"
#include "defs.h"
#include "param.h"
#include "memlayout.h"
#include "stat.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "linux_inotify.h"
#include "fcntl.h"
#include "syscall.h"
#include "boot/boot.h"
#include "linux_device.h"
#include "linux_dac.h"
#include "linux_system.h"
#include "linux_mount.h"
#include "disk.h"
#include "linux_socket.h"
#include "linux_perf.h"
#include "linux_memfd.h"
#include "lwext4/backend/alloc.h"

static int linux_fcntl_setflags(struct file *, uint64);

static int
fdavailable_locked(struct files_context *files, int first)
{
  for (int fd = first; fd < files->nofile_cur; fd++)
    if (!files->ofile[fd] && !files->reserved[fd]) return fd;
  return -1;
}

static int
fdreserve_one(struct files_context *files)
{
  acquire(&files->lock);
  int fd = fdavailable_locked(files, 0);
  if (fd >= 0) files->reserved[fd] = 1;
  release(&files->lock);
  return fd;
}

// Consumes the reservation and installs the file reference on success.
static void
fdfinish_reserved(struct files_context *files, int fd, struct file *f, int cloexec)
{
  acquire(&files->lock);
  if (!files->reserved[fd] || files->ofile[fd]) panic("lost open fd reservation");
  if (f) {
    files->ofile[fd] = f;
    files->cloexec[fd] = cloexec;
  }
  files->reserved[fd] = 0;
  release(&files->lock);
}

// Takes over the caller's file reference on success.
int
fdalloc_from(struct file *f, int first, int cloexec)
{
  struct files_context *files = myproc()->files;
  acquire(&files->lock);
  int fd = fdavailable_locked(files, first);
  if (fd >= 0) {
    files->ofile[fd] = f;
    files->cloexec[fd] = cloexec;
  }
  release(&files->lock);
  return fd;
}

static int
fdalloc(struct file *f)
{
  return fdalloc_from(f, 0, 0);
}

static int
linux_memfd_name(struct proc *p, uint64 address, char name[LINUX_MEMFD_NAME_MAX + 1])
{
  if (!address || address >= MAXVA) return -14;
  for (uint used = 0; used < LINUX_MEMFD_NAME_MAX + 1;) {
    if (address >= MAXVA) return -14;
    uint size = PGSIZE - address % PGSIZE;
    if (size > LINUX_MEMFD_NAME_MAX + 1 - used) size = LINUX_MEMFD_NAME_MAX + 1 - used;
    linux_mmap_prepare_user(p, address, size, 1);
    if (copyin(p->mm->root, p->mm->sz, name + used, address, size) < 0) return -14;
    for (uint i = 0; i < size; i++)
      if (!name[used + i]) return 0;
    used += size;
    address += size;
  }
  return -22;
}

uint64
sys_linux_memfd_create(void)
{
  struct proc *p = myproc();
  int flags;
  uint64 address;
  char name[LINUX_MEMFD_NAME_MAX + 1];
  argaddr(0, &address);
  argint(1, &flags);
  if (flags & ~(LINUX_MFD_CLOEXEC | LINUX_MFD_ALLOW_SEALING)) return -22;
  int rc = linux_memfd_name(p, address, name);
  if (rc) return rc;

  int fd = fdreserve_one(p->files);
  if (fd < 0) return -24;
  struct linux_dac_cred cred = linux_fs_dac_cred(p);
  struct linux_memfd *memfd = linux_memfd_create(name, flags, cred.uid, cred.gid);
  if (!memfd) {
    fdfinish_reserved(p->files, fd, 0, 0);
    return -12;
  }
  struct file *f = filealloc();
  if (!f) {
    linux_memfd_put(memfd);
    fdfinish_reserved(p->files, fd, 0, 0);
    return -23;
  }
  f->type = FD_MEMFD;
  f->memfd = memfd;
  f->readable = f->writable = 1;
  f->status_flags = O_RDWR | LINUX_O_LARGEFILE;
  fdfinish_reserved(p->files, fd, f, !!(flags & LINUX_MFD_CLOEXEC));
  return fd;
}

uint64
sys_dup(void)
{
  int oldfd;
  argint(0, &oldfd);
  struct file *f = proc_fdget_any(myproc(), oldfd);
  if (!f) return -1;
  int fd = fdalloc(f);
  if (fd < 0) { fileclose(f); return -1; }
  return fd;
}

uint64
sys_read(void)
{
  struct file *f;
  int n;
  uint64 p;

  argaddr(1, &p);
  argint(2, &n);
  int fd;
  argint(0, &fd);
  if ((f = proc_fdget(myproc(), fd)) == 0)
    return -1;
  int result = fileread(f, p, n);
  fileclose(f);
  return result;
}

uint64
sys_write(void)
{
  struct file *f;
  int n;
  uint64 p;

  argaddr(1, &p);
  argint(2, &n);
  int fd;
  argint(0, &fd);
  if ((f = proc_fdget(myproc(), fd)) == 0)
    return -1;

  int result = filewrite(f, p, n);
  // Preserve xv6's inode short-write contract. Linux exposes the successful
  // prefix through its separate syscall handler; pipe/device results stay raw.
  int inode = f->type == FD_INODE;
  fileclose(f);
  if (inode && result >= 0 && result < n) return -1;
  return result;
}

struct linux_dirent64 {
  uint64 ino;
  long off;
  ushort reclen;
  uchar type;
  char name[256];
};

static long
linux_getdents64_file(struct file *f, uint64 addr, uint64 count)
{
  if(f->type==FD_EXT4_RW) {
    if(count>0x7ffff000ULL)count=0x7ffff000ULL;
    if(addr>~0UL-count)return -14;
    int done=0,error=0;acquiresleep(&f->ext4_lock);
    do {
      struct ext4_rw_dirent de;int rc=ext4_rw_readdir(f,f->off,&de);
      if(!rc)break;
      if(rc<0){error=rc;break;}
      struct linux_dirent64 out;memset(&out,0,sizeof(out));
      uint len=strlen(de.name);out.reclen=(19+len+1+7)&~7;
      out.ino=de.ino;out.off=de.next;out.type=de.type;safestrcpy(out.name,de.name,sizeof(out.name));
      if(out.reclen>count-done){if(!done)error=-22;break;}
      if(copyout(myproc()->mm->root,myproc()->mm->sz,addr+done,(char *)&out,out.reclen)<0){error=-14;break;}
      f->off=de.next;done+=out.reclen;
    } while ((uint64)done < count);
    releasesleep(&f->ext4_lock);return done?done:error;
  }
  if(f->type==FD_FAT) {
    if(!(f->fat_node.attr&FAT16_ATTR_DIRECTORY))return -20;
    if(count>0x7ffff000ULL)count=0x7ffff000ULL;
    if(addr>~0UL-count)return -14;
    int done=0,error=0;acquiresleep(&f->ext4_lock);linux_mount_lock(f->mount);
    while((uint64)done<count) {
      uint64 cookie=f->off;struct fat16_dirent de;
      int rc=fat16_readdir(linux_mount_volume(f->mount),&f->fat_node,&cookie,&de);
      if(rc==1)break;
      if(rc){error=rc;break;}
      struct linux_dirent64 out;memset(&out,0,sizeof(out));
      uint len=strlen(de.name);out.reclen=(19+len+1+7)&~7;
      out.ino=de.node.entry_offset==FAT16_ROOT_ENTRY?1:de.node.entry_offset/32+2;
      out.off=cookie;out.type=(de.node.attr&FAT16_ATTR_DIRECTORY)?4:8;
      safestrcpy(out.name,de.name,sizeof(out.name));
      if(out.reclen>count-done){if(!done)error=-22;break;}
      if(copyout(myproc()->mm->root,myproc()->mm->sz,addr+done,(char *)&out,out.reclen)<0){error=-14;break;}
      f->off=cookie;done+=out.reclen;
    }
    linux_mount_unlock(f->mount);releasesleep(&f->ext4_lock);return done?done:error;
  }
  if (f->type == FD_PROC) {
    acquiresleep(&f->ext4_lock);
    int rc = linux_proc_getdents(f,addr,count);
    releasesleep(&f->ext4_lock);
    return rc;
  }
  if (f->type != FD_INODE) return -20;
  ilock(f->ip);
  int isdir = f->ip->type == T_DIR;
  iunlock(f->ip);
  if (!isdir) return -20;
  if (count > 0x7ffff000ULL) count = 0x7ffff000ULL;
  if (addr > ~(uint64)0 - count) return -14;
  void *scratch = kalloc();
  if (!scratch) return -12;
  int written = 0, error = 0;
  acquiresleep(&f->ext4_lock);
  while ((uint64)written < count) {
    struct linux_dirent64 entry;
    // This merged-directory cookie has an explicit 32-bit format. Large seeks
    // must fail rather than silently narrowing to an earlier directory entry.
    if (f->off > 0xffffffffUL) { error = -22; break; }
    uint next = (uint)f->off;
    int namelen = 0;
    memset(&entry, 0, sizeof(entry));
    if (!(next & 0x80000000U)) {
      struct dirent de;
      ilock(f->ip);
      int n = readi(f->ip, 0, (uint64)&de, next, sizeof(de));
      iunlock(f->ip);
      if (n == 0) {
        if (!f->ext4_dir_valid) break;
        f->off = 0x80000000U;
        continue;
      }
      if (n != sizeof(de)) { error = -5; break; }
      next += sizeof(de);
      if (!de.inum) { f->off = next; continue; }
      while (namelen < DIRSIZ && de.name[namelen]) {
        entry.name[namelen] = de.name[namelen]; namelen++;
      }
      entry.ino = de.inum;
      entry.type = 0; // xv6 directory entries do not encode type
    } else {
      if (!f->ext4_dir_valid) break;
      unsigned long long ext_off = next & 0x7fffffffU;
      struct ext4_ro_dirent de;
      int rc = ext4_ro_readdir(&f->ext4_volume, &f->ext4_inode,
                                &ext_off, scratch, &de);
      if (rc == 1) break;
      if (rc || ext_off >= 0x80000000ULL) { error = -5; break; }
      next = 0x80000000U | (uint)ext_off;
      // An overlay entry shadows the same name from the read-only layer.
      if (de.name_len <= DIRSIZ) {
        ilock(f->ip);
        struct inode *shadow = dirlookup(f->ip, de.name, 0);
        iunlock(f->ip);
        if (shadow) { iput(shadow); f->off = next; continue; }
      }
      namelen = de.name_len;
      memmove(entry.name, de.name, namelen);
      entry.ino = de.inode;
      const uchar dtypes[] = {0, 8, 4, 2, 6, 1, 12, 10};
      entry.type = de.type < sizeof(dtypes) ? dtypes[de.type] : 0;
    }
    entry.reclen = (19 + namelen + 1 + 7) & ~7;
    entry.off = next;
    if (entry.reclen > count - written) { if (!written) error = -22; break; }
    if (copyout(myproc()->mm->root, myproc()->mm->sz, addr + written,
                (char *)&entry, entry.reclen) < 0) { error = -14; break; }
    written += entry.reclen;
    f->off = next;
  }
  releasesleep(&f->ext4_lock);
  kfree(scratch);
  return written ? written : error;
}

uint64
sys_linux_pidfd_open(void)
{
  int pid, flags;
  argint(0, &pid);
  argint(1, &flags);
  if (pid <= 0 || (flags & ~LINUX_O_NONBLOCK)) return -22;
  struct task_group *target = linux_pidfd_get_group(pid);
  if (!target) return -3;
  struct file *file = filealloc();
  if (!file) {
    linux_pidfd_close(target);
    return -23;
  }
  file->type = FD_PIDFD;
  file->pidfd_group = target;
  file->status_flags = O_RDWR | flags;
  file->readable = file->writable = 1;
  int fd = fdalloc_from(file, 0, 1);
  if (fd < 0) {
    fileclose(file);
    return -24;
  }
  return fd;
}

uint64
sys_linux_getdents64(void)
{
  int fd;
  uint64 addr, count;
  argint(0, &fd); argaddr(1, &addr); argaddr(2, &count);
  struct file *f = proc_fdget(myproc(), fd);
  if (!f) return -9;
  linux_mmap_prepare_user(myproc(), addr, count, 2);
  long rc = linux_getdents64_file(f, addr, count);
  fileclose(f);
  return rc;
}

// The UP entry path runs with IRQs off and has not left the active mm.
// An idle OFD lock excludes an unfinished position update. No fault,
// sleep, shared overlay, notification or partial result is allowed here.
int
linux_read_cached_ready(struct proc *p, int positioned)
{
  struct trapframe *tf = p->trapframe;
  int fd = (int)tf->a0;
  uint64 n = tf->a2;
  if ((uint)fd >= NOFILE || !n || n > PGSIZE || p->mm->used_p3_shared ||
      p->wait_restart.active || p->wait_restart.buffer)
    return -1;
  struct file *f = p->files->ofile[fd];
  if (!f || f->type != FD_EXT4_RW || !f->readable || f->path_only ||
      f->ext4_lock.locked || (filegetflags(f) & LINUX_O_DIRECT))
    return -1;
  uint64 pos = positioned ? tf->a3 : f->off;
  if (pos > 0x7fffffffffffffffUL ||
      !ext4_rw_read_cached_user(f, pos, tf->a1, n))
    return -1;
  if (!positioned) f->off = pos + n;
  return n;
}

static long
linux_scalar_transfer(struct proc *p, struct file *f, uint64 addr, uint64 count, int writing)
{
  if (writing ? !f->writable : !f->readable) return -9;
  if (f->type == FD_EPOLL || f->type == FD_PIDFD || (writing && f->type == FD_TIMERFD))
    return -22;
  if (count > 0x7ffff000ULL) count = 0x7ffff000ULL;
  if (f->type == FD_EVENTFD && (writing ? count != sizeof(uint64) : count < sizeof(uint64)))
    return -22;
  if (f->type == FD_TIMERFD && count < sizeof(uint64)) return -22;
  if (f->type == FD_PERF && !count) return writing ? -22 : -28;
  if (f->type == FD_SIGNALFD && (writing || !count)) return -22;
  if (f->type == FD_FSCONTEXT) return writing ? -22 : -61;
  if (!count && (writing ? f->type != FD_SOCKET : f->type != FD_INOTIFY)) return 0;
  if (addr > ~(uint64)0 - count) return -14;
  linux_mmap_prepare_user(p, addr, count, writing ? 1 : 2);
  int n = writing ? filewrite(f, addr, (int)count) : fileread(f, addr, (int)count);
  if (n == -1 && (!writing || f->type != FD_MEMFD)) n = -5;
  return writing ? linux_fsize_result(n) : n;
}

static uint64
linux_scalar_io(int writing)
{
  struct proc *p = myproc();
  const struct trapframe *args = p->trapframe;
  int fd = (int)args->a0;
  if (fd < 0 || fd >= NOFILE) return -9;
  // Only an owner can close a descriptor or publish a CLONE_FILES reference.
  // A sole owner cannot do either until this syscall returns, including while
  // a file, device, pipe or socket operation sleeps. Shared tables still
  // take an independent reference for the full transfer.
  if (boot_info.cpu_count == 1 && __atomic_load_n(&p->files->ref, __ATOMIC_ACQUIRE) == 1) {
    struct file *f = p->files->ofile[fd];
    if (f && !f->path_only && (f->type == FD_SOCKET || f->type == FD_EXT4_RW ||
                               f->type == FD_PIPE || f->type == FD_DEVICE))
      return linux_scalar_transfer(p, f, args->a1, args->a2, writing);
  }
  struct file *f = proc_fdget(p, fd);
  if (!f) return -9;
  long result = linux_scalar_transfer(p, f, args->a1, args->a2, writing);
  fileclose(f);
  return result;
}

uint64
sys_linux_read(void)
{
  return linux_scalar_io(0);
}

static long
linux_positioned_io(int writing)
{
  struct proc *p = myproc();
  const struct trapframe *args = p->trapframe;
  int fd = (int)args->a0;
  if ((uint)fd >= NOFILE) return -9;
  uint64 address = args->a1, count = args->a2, position = args->a3;
  // Same lifetime rule as linux_scalar_io. The descriptor table pins the
  // OFD across blocking I/O only if this caller is its sole owner on UP.
  int borrowed = boot_info.cpu_count == 1 &&
                 __atomic_load_n(&p->files->ref, __ATOMIC_ACQUIRE) == 1;
  struct file *f = borrowed ? p->files->ofile[fd] : proc_fdget(p, fd);
  if (!f) return -9;
  long result;
  if (f->path_only || (writing ? !f->writable : !f->readable)) result = -9;
  else if (f->type == FD_PIDFD) result = -29;
  else if (position > 0x7fffffffffffffffUL) result = -22;
  else {
    if (count > 0x7ffff000UL) count = 0x7ffff000UL;
    if (address > ~0UL - count) result = -14;
    else {
      linux_mmap_prepare_user(p, address, count, writing ? 1 : 2);
      result = writing ? filepwrite(f, address, (int)count, position) :
                         filepread(f, address, (int)count, position);
    }
  }
  if (!borrowed) fileclose(f);
  return writing ? linux_fsize_result(result) : result;
}

uint64
sys_linux_pread64(void)
{
  return linux_positioned_io(0);
}

uint64
sys_linux_pwrite64(void)
{
  return linux_positioned_io(1);
}

uint64
sys_linux_sendfile(void)
{
  int out_fd, in_fd;
  uint64 address, count;
  long offset;
  struct proc *p = myproc();
  argint(0, &out_fd);
  argint(1, &in_fd);
  argaddr(2, &address);
  argaddr(3, &count);
  if (address) {
    if (address > MAXVA - sizeof(offset)) return -14;
    linux_mmap_prepare_user(p, address, sizeof(offset), 1);
    if (copyin(p->mm->root, p->mm->sz, (char *)&offset, address, sizeof(offset)) < 0)
      return -14;
  }

  struct file *in = proc_fdget(p, in_fd);
  struct file *out = proc_fdget(p, out_fd);
  long result = filesendfile(out, in, address ? &offset : 0, count);
  if (out) fileclose(out);
  if (in) fileclose(in);

  // Linux copies the position back even on EOF or a failed transfer. A
  // write fault here does not undo bytes already committed to the output.
  if (address && result != -LINUX_EQUIESCE) {
    linux_mmap_prepare_user(p, address, sizeof(offset), 2);
    if (copyout(p->mm->root, p->mm->sz, address, (char *)&offset, sizeof(offset)) < 0)
      return -14;
  }
  return result;
}

enum { SPLICE_NONBLOCK = 2, SPLICE_FLAGS = 15 };

static int
linux_splice_get_offset(struct proc *p, uint64 address, long *position)
{
  if (!address) return 0;
  if (address > MAXVA - sizeof(*position)) return -14;
  linux_mmap_prepare_user(p, address, sizeof(*position), 1);
  return copyin(p->mm->root, p->mm->sz, (char *)position, address, sizeof(*position)) < 0 ? -14 : 0;
}

static long
linux_pipe_transfer(int in_fd, uint64 in_address, int out_fd, uint64 out_address,
                    uint64 count, int flags, int duplicate)
{
  struct proc *p = myproc();
  struct file *in = proc_fdget(p, in_fd);
  struct file *out = proc_fdget(p, out_fd);
  long result = -9;
  if (!in || !out) goto finish;
  int in_pipe = in->type == FD_PIPE;
  int out_pipe = out->type == FD_PIPE;
  if ((in_pipe && in_address) || (out_pipe && out_address)) {
    result = -29;
    goto finish;
  }
  uint64 address = in_address ? in_address : out_address;
  long position = 0;
  if (linux_splice_get_offset(p, out_address, &position) ||
      linux_splice_get_offset(p, in_address, &position)) {
    result = -14;
    goto finish;
  }
  if (!in->readable || !out->writable) { result = -9; goto finish; }
  if ((!in_pipe && !out_pipe) || (duplicate && (!in_pipe || !out_pipe)) ||
      (in_pipe && out_pipe && in->pipe == out->pipe) ||
      (in_pipe && !pipe_splice_supported(in->pipe)) || (out_pipe && !pipe_splice_supported(out->pipe))) {
    result = -22;
    goto finish;
  }
  if (count > 0x7ffff000UL) count = 0x7ffff000UL;
  int nonblock = (flags & SPLICE_NONBLOCK) ||
                 (in_pipe && (filegetflags(in) & LINUX_O_NONBLOCK)) ||
                 (out_pipe && (filegetflags(out) & LINUX_O_NONBLOCK));
  if (in_pipe && out_pipe)
    result = pipe_splice_pair(in->pipe, out->pipe, count, nonblock, duplicate);
  else
    result = filesplice(in_pipe ? in->pipe : out->pipe, in_pipe ? out : in, address ? &position : 0,
                        count, out_pipe, nonblock);
  if (address && result >= 0) {
    linux_mmap_prepare_user(p, address, sizeof(position), 2);
    if (copyout(p->mm->root, p->mm->sz, address, (char *)&position, sizeof(position)) < 0)
      result = -14;
  }

finish:
  if (out) fileclose(out);
  if (in) fileclose(in);
  return result;
}

uint64
sys_linux_splice(void)
{
  int in, out, flags;
  uint64 in_offset, out_offset, count;
  argint(0, &in); argaddr(1, &in_offset);
  argint(2, &out); argaddr(3, &out_offset);
  argaddr(4, &count); argint(5, &flags);
  if (!count) return 0;
  if (flags & ~SPLICE_FLAGS) return -22;
  return linux_pipe_transfer(in, in_offset, out, out_offset, count, flags, 0);
}

uint64
sys_linux_tee(void)
{
  int in, out, flags;
  uint64 count;
  argint(0, &in); argint(1, &out); argaddr(2, &count); argint(3, &flags);
  if (flags & ~SPLICE_FLAGS) return -22;
  if (!count) return 0;
  return linux_pipe_transfer(in, 0, out, 0, count, flags, 1);
}

uint64
sys_linux_readahead(void)
{
  int fd;
  uint64 offset, count;
  argint(0, &fd);
  argaddr(1, &offset);
  argaddr(2, &count);
  struct file *f = proc_fdget(myproc(), fd);
  if (!f) return -9;
  int result = filereadahead(f, (long)offset, count);
  fileclose(f);
  return result;
}

uint64
sys_linux_fadvise64(void)
{
  int fd, advice;
  uint64 offset, length;
  argint(0, &fd);
  argaddr(1, &offset);
  argaddr(2, &length);
  argint(3, &advice);
  struct file *f = proc_fdget(myproc(), fd);
  if (!f) return -9;
  int result = filefadvise(f, (long)offset, (long)length, advice);
  fileclose(f);
  return result;
}

uint64
sys_linux_ftruncate(void)
{
  int fd;
  uint64 size;
  argint(0, &fd); argaddr(1, &size);
  if (size > 0x7fffffffffffffffUL) return -22;
  struct file *f = proc_fdget(myproc(), fd);
  if (!f) return -9;
  int result = filetruncate(f, size);
  fileclose(f);
  return linux_fsize_result(result);
}

static int
copy_file_offset(uint64 address, long *offset, int to_user)
{
  if (!address) return 0;
  if (address > MAXVA - sizeof(*offset)) return -14;
  struct proc *p = myproc();
  linux_mmap_prepare_user(p, address, sizeof(*offset), to_user ? 2 : 1);
  int rc = to_user ? copyout(p->mm->root, p->mm->sz, address, (char *)offset, sizeof(*offset))
                   : copyin(p->mm->root, p->mm->sz, (char *)offset, address, sizeof(*offset));
  return rc < 0 ? -14 : 0;
}

uint64
sys_linux_copy_file_range(void)
{
  int in_fd, out_fd, flags;
  uint64 in_address, out_address, count;
  argint(0, &in_fd);
  argaddr(1, &in_address);
  argint(2, &out_fd);
  argaddr(3, &out_address);
  argaddr(4, &count);
  argint(5, &flags);
  struct proc *p = myproc();
  struct file *in = proc_fdget(p, in_fd);
  if (!in) return -9;
  struct file *out = proc_fdget(p, out_fd);
  long result = -9;
  if (out && !((filegetflags(in) | filegetflags(out)) & LINUX_O_PATH)) {
    long source = 0, destination = 0;
    result = copy_file_offset(in_address, &source, 0);
    if (!result) result = copy_file_offset(out_address, &destination, 0);
    if (!result) {
      result = flags ? -22 : filecopyrange(in, in_address ? &source : 0, out,
                                           out_address ? &destination : 0, count);
    }
    if (result > 0) {
      // Linux attempts both writes after copying data. A fault still reports
      // EFAULT, with transferred bytes and any implicit positions committed.
      int input_error = copy_file_offset(in_address, &source, 1);
      int output_error = copy_file_offset(out_address, &destination, 1);
      if (input_error || output_error) result = -14;
    }
  }
  if (out) fileclose(out);
  fileclose(in);
  return result;
}

uint64
sys_linux_fallocate(void)
{
  int fd, mode;
  uint64 offset, length;
  argint(0, &fd);
  argint(1, &mode);
  argaddr(2, &offset);
  argaddr(3, &length);
  const uint64 maximum = 0x7fffffffffffffffUL;
  if (offset > maximum || !length || length > maximum) return -22;
  if (length > maximum - offset) return -27;
  struct file *f = proc_fdget(myproc(), fd);
  if (!f) return -9;

  int rc = -95;
  if (!f->writable)
    rc = -9;
  else if (f->type == FD_PIPE)
    rc = -29;
  else if (f->type == FD_MEMFD)
    rc = linux_memfd_fallocate(f->memfd, mode, offset, length);
  else if (f->type == FD_EXT4_RW && (mode == 0 || mode == 1))
    rc = ext4_rw_fallocate(f, offset, length, mode == 1, linux_fsize_current());
  fileclose(f);
  return linux_fsize_result(rc);
}

uint64
sys_linux_fsync(void)
{
  int fd;
  argint(0, &fd);
  struct file *f = proc_fdget(myproc(), fd);
  if (!f) return -9;
  int result = filesync(f);
  fileclose(f);
  return result;
}

uint64
sys_linux_sync_file_range(void)
{
  uint64 offset, length;
  int fd, flags;
  argint(0, &fd);
  argaddr(1, &offset);
  argaddr(2, &length);
  argint(3, &flags);
  struct file *f = proc_fdget(myproc(), fd);
  if (!f) return -9;
  int result = filesyncrange(f, offset, length, flags);
  fileclose(f);
  return result;
}

uint64
sys_linux_close(void)
{
  int fd;
  argint(0, &fd);
  struct file *f = proc_fdtake(myproc(), fd);
  if (!f) return -9;
  return fileclose(f);
}

uint64
sys_linux_close_range(void)
{
  enum { CLOSE_RANGE_UNSHARE = 2, CLOSE_RANGE_CLOEXEC = 4 };
  int first, last, flags;
  argint(0, &first);
  argint(1, &last);
  argint(2, &flags);
  if ((uint)first > (uint)last || (flags & ~(CLOSE_RANGE_UNSHARE | CLOSE_RANGE_CLOEXEC)))
    return -22;
  return proc_fd_close_range(myproc(), (uint)first, (uint)last,
                             !!(flags & CLOSE_RANGE_UNSHARE), !!(flags & CLOSE_RANGE_CLOEXEC));
}

uint64
sys_linux_dup(void)
{
  int oldfd;
  argint(0, &oldfd);
  struct file *f = proc_fdget_any(myproc(), oldfd);
  if (!f) return -9;
  int fd = fdalloc(f);
  if (fd < 0) { fileclose(f); return -24; }
  return fd;
}

uint64
sys_linux_dup3(void)
{
  int oldfd, newfd, flags;
  argint(0, &oldfd); argint(1, &newfd); argint(2, &flags);
  if (oldfd == newfd || (flags & ~LINUX_O_CLOEXEC)) return -22;
  struct proc *p = myproc();
  acquire(&p->files->lock);
  if (oldfd < 0 || oldfd >= NOFILE || !p->files->ofile[oldfd] ||
      newfd < 0 || (uint)newfd >= p->files->nofile_cur) {
    release(&p->files->lock);
    return -9;
  }
  if (p->files->reserved[newfd]) {
    release(&p->files->lock);
    return -16; // Another allocation owns this slot until it publishes.
  }
  struct file *f = filedup(p->files->ofile[oldfd]);
  struct file *old = p->files->ofile[newfd];
  int records_released = old && record_close(p->files, old);
  p->files->ofile[newfd] = f;
  p->files->always_ready[newfd / 64] &= ~(1UL << (newfd % 64));
  p->files->cloexec[newfd] = !!(flags & LINUX_O_CLOEXEC);
  release(&p->files->lock);
  if (records_released) record_wake();
  if (old) fileclose(old);
  return newfd;
}

uint64
sys_linux_fcntl(void)
{
  int fd, cmd;
  uint64 arg;
  argint(0, &fd);
  struct proc *p = myproc();
  struct file *f = proc_fdget_any(p, fd);
  if (!f) return -9;
  argint(1, &cmd); argaddr(2, &arg);
  if (f->path_only && cmd != 0 && cmd != 1 && cmd != 2 && cmd != 3 && cmd != 1030) {
    fileclose(f);
    return -9;
  }
  long result;
  if (cmd == 1 || cmd == 2) {
    acquire(&p->files->lock);
    if (p->files->ofile[fd] != f) result = -9;
    else if (cmd == 1) result = p->files->cloexec[fd];
    else { p->files->cloexec[fd] = arg & 1; result = 0; }
    release(&p->files->lock);
  } else if (cmd == 3) result = filegetflags(f);
  else if (cmd == 4) result = linux_fcntl_setflags(f, arg);
  else if (cmd == LINUX_F_ADD_SEALS || cmd == LINUX_F_GET_SEALS) {
    if (f->type != FD_MEMFD) result = -22;
    else if (cmd == LINUX_F_GET_SEALS) result = linux_memfd_get_seals(f->memfd);
    else result = linux_memfd_add_seals(f->memfd, arg, f->writable);
  }
  else if ((cmd >= LINUX_F_GETLK && cmd <= LINUX_F_SETLKW) ||
           (cmd >= LINUX_F_OFD_GETLK && cmd <= LINUX_F_OFD_SETLKW))
    result = record_fcntl(p, fd, f, cmd, arg);
  else if (cmd == LINUX_F_GETPIPE_SZ || cmd == LINUX_F_SETPIPE_SZ) {
    if (f->type != FD_PIPE) result = -9;
    else if (cmd == LINUX_F_GETPIPE_SZ) result = pipe_get_capacity(f->pipe);
    else result = pipe_set_capacity(f->pipe, (uint)arg);
  } else if (cmd == 0 || cmd == 1030) {
    acquire(&p->files->lock);
    int valid = arg < p->files->nofile_cur;
    release(&p->files->lock);
    if (!valid) result = -22;
    else {
      // The pinned reference becomes the new slot's ownership on success.
      int copy = fdalloc_from(f, (int)arg, cmd == 1030);
      if (copy < 0) result = -24;
      else return copy;
    }
  } else result = -22;
  fileclose(f);
  return result;
}

uint64
sys_linux_write(void)
{
  return linux_scalar_io(1);
}

// Store a snapshot of user pages in nonmergeable pipe slots. A full pipe
// waits only before progress, and an inaccessible later page leaves a prefix.
static int
linux_vmsplice_write(struct pipe *pi, struct file_iovec **pages, int count, int total,
                     int nonblock)
{
  struct proc *p = myproc();
  char *data = kalloc();
  if (!data) return -12;
  int result = 0, done = 0;
  for (int i = 0; i < count && done < total; i++) {
    struct file_iovec *v = file_iov_at(pages, i);
    uint remaining = total - done;
    uint64 length = v->len < remaining ? v->len : remaining;
    if (v->base > ~0UL - length) { result = -14; break; }
    for (uint64 used = 0; used < length;) {
      uint64 address = v->base + used;
      uint chunk = PGSIZE - address % PGSIZE;
      if (chunk > length - used) chunk = length - used;
      result = pipe_splice_wait(pi, 1, nonblock || done);
      if (result <= 0) goto finish;
      if (copyin(p->mm->root, p->mm->sz, data, address, chunk) < 0) {
        result = -14;
        goto finish;
      }
      result = pipe_splice_write(pi, data, chunk);
      if (result == -11 && !nonblock && !done) continue;
      if (result <= 0) goto finish;
      used += result;
      done += result;
    }
  }
finish:
  kfree(data);
  return done ? done : result;
}

// Copy every iovec descriptor before any I/O. Data pages are checked as they
// are consumed, so a later data fault returns the actual transferred prefix.
static long
linux_vector_io(int writing, long position, int flags, int vmsplice)
{
  struct proc *p = myproc();
  struct file_iovec *pages[FILE_IOV_MAX / FILE_IOV_PER_PAGE] = {0};
  uint64 addr, count_arg, sum = 0;
  int fd;
  int count, allocated = 0;
  long result = 0;
  argint(0, &fd);
  argaddr(1, &addr);
  argaddr(2, &count_arg);
  int positioned = position >= 0;
  struct file *f = proc_fdget(p, fd);
  if (!f) return -9;
  if (vmsplice) writing = f->writable;
  if (!vmsplice && !positioned && (f->type == FD_EPOLL || f->type == FD_PIDFD)) {
    result = -22; goto out;
  }
  if (positioned && !fileseekable(f)) {
    result = -29; goto out;
  }
  if (writing ? !f->writable : !f->readable) {
    result = -9; goto out;
  }
  if (count_arg > FILE_IOV_MAX) {
    result = -22; goto out;
  }
  count = count_arg;
  if (count == 0) goto out;
  // Short vectors are private to this syscall. The page count below
  // tracks only dynamic storage, so errors do not free the stack.
  struct file_iovec local[4];
  if ((uint)count <= NELEM(local)) pages[0] = local;
  if (addr > ~(uint64)0 - (uint64)count * sizeof(struct file_iovec)) {
    result = -14; goto out;
  }
  for (int i = 0; i < count; i++) {
    int page = i / FILE_IOV_PER_PAGE;
    if (!pages[page]) {
      pages[page] = (struct file_iovec *)kalloc();
      if (!pages[page]) { result = -12; goto out; } // ENOMEM
      allocated++;
    }
    struct file_iovec *v = file_iov_at(pages, i);
    if (copyin(p->mm->root, p->mm->sz, (char *)v,
               addr + (uint64)i * sizeof(*v), sizeof(*v)) < 0) {
      result = -14; goto out;
    }
    if (v->len > 0x7fffffffffffffffULL - sum) {
      result = -22; goto out;
    }
    if (positioned) {
      // Linux validates the vector ranges before doing any IO. A fault on
      // an in-range, inaccessible data page can still leave a short result.
      uint64 len = v->len;
      if (count == 1 && len > 0x7ffff000UL) len = 0x7ffff000UL;
      if (v->base > MAXVA || len > MAXVA - v->base) {
        result = -14; goto out;
      }
    }
    sum += v->len;
  }
  // Linux caps a single transfer at MAX_RW_COUNT, including vector calls.
  if (sum > 0x7ffff000ULL)
    sum = 0x7ffff000ULL;
  if (positioned && sum > 0x7fffffffffffffffUL - (uint64)position) {
    result = -22; goto out;
  }
  // RWF_* semantics require backend support. Reject them before any I/O.
  if (!vmsplice && sum && flags) {
    result = -95; goto out;
  }
  if (vmsplice) {
    if (!sum) goto out;
    if (f->type != FD_PIPE) { result = -9; goto out; }
    if (!pipe_splice_supported(f->pipe)) { result = -22; goto out; }
  }
  if (!sum && f->type == FD_INOTIFY) goto out;
  uint64 remaining = sum;
  for (int i = 0; i < count && remaining; i++) {
    struct file_iovec *v = file_iov_at(pages, i);
    uint64 bytes = v->len < remaining ? v->len : remaining;
    linux_mmap_prepare_user(p, v->base, bytes, writing ? 1 : 2);
    remaining -= bytes;
  }
  if (vmsplice) {
    int nonblock = (flags & SPLICE_NONBLOCK) != 0;
    result = writing ? linux_vmsplice_write(f->pipe, pages, count, (int)sum, nonblock)
                     : pipevector(f->pipe, pages, count, (int)sum, 0, nonblock);
  } else {
    result = filevector(f, pages, count, (int)sum, writing, position);
    if (result == -1 && f->type != FD_MEMFD) result = -5;
  }
out:
  for (int i = 0; i < allocated; i++)
    kfree(pages[i]);
  fileclose(f);
  return linux_fsize_result(result);
}

uint64
sys_linux_readv(void)
{
  return linux_vector_io(0, -1, 0, 0);
}

uint64
sys_linux_writev(void)
{
  return linux_vector_io(1, -1, 0, 0);
}

uint64
sys_linux_vmsplice(void)
{
  int flags;
  argint(3, &flags);
  if (flags & ~SPLICE_FLAGS) return -22;
  return linux_vector_io(0, -1, flags, 1);
}

static long
linux_positioned_vector_io(int writing, int version2)
{
  // On both LP64 targets pos_l contains the full offset. Linux reserves
  // offset -1 in v2 for I/O using the open file description's position.
  uint64 raw;
  int flags = 0;
  argaddr(3, &raw);
  if (version2) argint(5, &flags);
  long position = (long)raw;
  if (position < 0 && !(version2 && position == -1)) return -22;
  return linux_vector_io(writing, position, flags, 0);
}

uint64
sys_linux_preadv(void)
{
  return linux_positioned_vector_io(0, 0);
}

uint64
sys_linux_pwritev(void)
{
  return linux_positioned_vector_io(1, 0);
}

uint64
sys_linux_preadv2(void)
{
  return linux_positioned_vector_io(0, 1);
}

uint64
sys_linux_pwritev2(void)
{
  return linux_positioned_vector_io(1, 1);
}

uint64
sys_linux_lseek(void)
{
  uint64 delta;
  int fd, whence;
  argint(0, &fd);
  struct file *f = proc_fdget(myproc(), fd);
  if (!f) return -9;
  argaddr(1, &delta);
  argint(2, &whence);
  long result = fileseek(f, (long)delta, whence);
  fileclose(f);
  return result;
}

uint64
sys_close(void)
{
  int fd;
  argint(0, &fd);
  struct file *f = proc_fdtake(myproc(), fd);
  if (!f) return -1;
  fileclose(f);
  return 0;
}

struct linux_stat {
  uint64 dev, ino;
  uint mode, nlink, uid, gid;
  uint64 rdev, pad1;
  long size;
  int blksize, pad2;
  long blocks, atime, atime_ns, mtime, mtime_ns, ctime, ctime_ns;
  uint unused[2];
};
_Static_assert(sizeof(struct linux_stat) == 128, "Linux generic stat size");
_Static_assert(__builtin_offsetof(struct linux_stat, mode) == 16, "stat mode offset");
_Static_assert(__builtin_offsetof(struct linux_stat, size) == 48, "stat size offset");
_Static_assert(__builtin_offsetof(struct linux_stat, blocks) == 64, "stat blocks offset");
_Static_assert(__builtin_offsetof(struct linux_stat, atime) == 72, "stat time offset");

#define LINUX_AT_EACCESS 0x200
#define LINUX_AT_SYMLINK_FOLLOW 0x400
#define LINUX_UTIME_NOW 1073741823L
#define LINUX_UTIME_OMIT 1073741822L

// Fast normal copy, then distinguish a missing mapping from a fully readable
// string which exceeds the caller's capacity. Never read beyond a
// NUL merely to validate the rest of its page.
static int
copy_user_string(uint64 address, char *out, uint capacity, int too_long)
{
  struct proc *p = myproc();
  if (copyinstr(p->mm->root, p->mm->sz, out, address, capacity) == 0) return 0;
  uint used = 0;
  while (used < capacity) {
    if (address > ~(uint64)0 - used) return -14;
    uint64 at = address + used;
    uint n = PGSIZE - (at & (PGSIZE - 1));
    if (n > capacity - used) n = capacity - used;
    if (copyin(p->mm->root, p->mm->sz, out + used, at, n) < 0) return -14;
    for (uint i = 0; i < n; i++) if (!out[used + i]) return 0;
    used += n;
  }
  return too_long;
}

// Linux filesystem syscalls use MAXPATH-byte path buffers, including the NUL.
int
linux_argpath(int index, char *path)
{
  uint64 address;
  argaddr(index, &address);
  return copy_user_string(address, path, MAXPATH, -36);
}

// Long operands need at most one page. Backend paths are normalized into
// the existing MAXPATH buffers separately.
enum { LINUX_PATH_INPUT_MAX = 4096 };
_Static_assert(MAXPATH < LINUX_PATH_INPUT_MAX && LINUX_PATH_INPUT_MAX <= PGSIZE,
               "Linux pathname input fits one page");

struct linux_path_input {
  char small[MAXPATH];
  char *name;
};

// Copy before the namespace lock so lazy file-backed pages can fault in.
static int
linux_copy_path(int index, struct linux_path_input *path, int allow_empty)
{
  uint64 address;
  argaddr(index, &address);
  path->name = path->small;
  int rc = copy_user_string(address, path->small, sizeof(path->small), -36);
  if (rc != -36)
    return rc == 0 && !path->small[0] && !allow_empty ? -2 : rc;

  if (address > ~(uint64)0 - sizeof(path->small)) return -14;
  char *large = kalloc();
  if (!large) return -12;
  memmove(large, path->small, sizeof(path->small));
  rc = copy_user_string(address + sizeof(path->small), large + sizeof(path->small),
                        LINUX_PATH_INPUT_MAX - sizeof(path->small), -36);
  if (rc) {
    kfree(large);
    return rc;
  }
  path->name = large;
  return 0;
}

static void
linux_free_path(struct linux_path_input *path)
{
  if (path->name != path->small) kfree(path->name);
}

static int
linux_metadata_error(int error)
{
  if (error == EXT4_RO_NOT_FOUND) return -2;
  if (error == EXT4_RO_NOT_DIR) return -20;
  if (error == EXT4_RO_UNSUPPORTED) return -95;
  return -5;
}

// Metadata handles own an inode reference, but never own a file-table slot.
// Resolve before begin_op: the shared resolver manages its own transactions.
static int linux_metadata_path(const char *, int, struct file *);

static void
linux_proc_fd_metadata(struct file *metadata, const struct linux_proc_fd_ref *ref, int follow)
{
  if (follow) {
    linux_memfd_get(ref->file->memfd);
    metadata->memfd = ref->file->memfd;
    metadata->type = FD_MEMFD;
    return;
  }
  metadata->type = FD_PROC;
  metadata->special_kind = PROC_FD;
  metadata->special_pid = ref->pid;
  metadata->proc_link_fd = ref->fd;
  metadata->proc_link_mode = 0120000 |
                             (ref->file->readable ? 0500 : 0) |
                             (ref->file->writable ? 0300 : 0);
}

static int
linux_metadata_at_dac(int dirfd, const char *input, int flags, struct file *metadata,
                      const struct linux_dac_cred *search)
{
  memset(metadata, 0, sizeof(*metadata));
  if (!input[0]) {
    if (!(flags & LINUX_AT_EMPTY_PATH)) return -2;
    if (dirfd != LINUX_AT_FDCWD) {
      struct file *f = proc_fdget_any(myproc(), dirfd);
      if (!f) return -9;
      metadata->type = f->type;
      metadata->synthetic_gid = f->synthetic_gid;
      if (f->rw_mount) {
        metadata->type = FD_EXT4_RW;
        metadata->rw_handle=f->rw_handle;metadata->rw_mount=f->rw_mount;metadata->rw_stat=f->rw_stat;
        safestrcpy(metadata->linux_path,f->linux_path,MAXPATH);ext4_rw_get(metadata);
      } else if (f->ip) {
        if (f->type == FD_PIPE) metadata->type = FD_INODE;
        metadata->ip = idup(f->ip);
      }
      else if (f->type == FD_EXT4) {
        metadata->ext4_volume = f->ext4_volume;
        metadata->ext4_inode = f->ext4_inode;
      } else if(f->type==FD_FAT) {
        metadata->mount=f->mount;linux_mount_get(f->mount);metadata->fat_node=f->fat_node;
      } else if (f->type == FD_PROC) {
        metadata->special_kind=f->special_kind;metadata->special_pid=f->special_pid;
        metadata->special_size=f->special_size;
        metadata->proc_link_fd=f->proc_link_fd;metadata->proc_link_mode=f->proc_link_mode;
      } else if (f->type == FD_MEMFD) {
        linux_memfd_get(f->memfd);
        metadata->memfd = f->memfd;
      } else if (f->type == FD_SOCKET) {
        // Snapshot immutable inode under an OFD pin. No endpoint alias
        // survives this metadata handle; off is not an IO position here.
        metadata->off = linux_socket_inode(f->socket);
      } else if (f->type == FD_MOUNT) {
        metadata->mount_object = f->mount_object;
        ext4_rw_mount_get(metadata->mount_object);
      } else if (f->type != FD_PIPE && f->type != FD_EVENTFD) { fileclose(f); return -9; }
      fileclose(f);
      return 0;
    }
    // AT_EMPTY_PATH operates on the starting object without searching it.
    input = ".";
    search = 0;
  }
  char path[MAXPATH];
  int follow = !(flags & LINUX_AT_SYMLINK_NOFOLLOW);
  struct linux_proc_fd_ref fdref;
  int rc = linux_resolve_at_fdref(dirfd, input, path, follow, 0, search, &fdref);
  if (rc) return rc;
  if (fdref.file) {
    linux_proc_fd_metadata(metadata, &fdref, follow);
    fileclose(fdref.file);
    return 0;
  }
  return linux_metadata_path(path, flags, metadata);
}

static int
linux_metadata_at(int dirfd, const char *input, int flags, struct file *metadata)
{
  return linux_metadata_at_dac(dirfd, input, flags, metadata, 0);
}

static int
linux_metadata_at_checked(int dirfd, const char *input, int flags, struct file *metadata,
                         const struct linux_dac_cred *cred)
{
  const struct linux_dac_cred *search = cred->caps & LINUX_CAP_DAC_OVERRIDE ? 0 : cred;
  return linux_metadata_at_dac(dirfd, input, flags, metadata, search);
}

static int
linux_metadata_at_user(int dirfd, const char *input, int flags, struct file *metadata)
{
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  // Empty paths use the held object, and callers with directory-search
  // capability do not need to serialize a permission check with lookup.
  if (!input[0] || !linux_dac_search_cred(&cred))
    return linux_metadata_at(dirfd, input, flags, metadata);
  linux_namespace_lock();
  int rc = linux_metadata_at_checked(dirfd, input, flags, metadata, &cred);
  linux_namespace_unlock();
  return rc;
}

static int
linux_metadata_path(const char *path, int flags, struct file *metadata)
{
  if (linux_virtual_path(path)) {
    int kind, pid;
    int e = linux_proc_lookup(path,&kind,&pid);
    if (e) return e;
    if (kind == PROC_EXE && !(flags & LINUX_AT_SYMLINK_NOFOLLOW))
      return linux_proc_exe_copy(metadata, pid);
    if (linux_proc_namespace(kind) && !(flags & LINUX_AT_SYMLINK_NOFOLLOW))
      pid = 0;
    metadata->type = FD_PROC;metadata->special_kind=kind;metadata->special_pid=pid;
    return 0;
  }
  int rw=ext4_rw_metadata(path,metadata);if(rw!=1)return rw;
  struct linux_mount *mount;struct fat16_node node;
  int fat=linux_fat_lookup(path,&mount,&node);
  if(fat!=1) {
    if(fat)return fat;
    metadata->type=FD_FAT;metadata->mount=mount;metadata->fat_node=node;
    return 0;
  }
  begin_op();
  struct inode *ip = linux_overlay_compatible(path) ? namei((char *)path) : 0;
  end_op();
  if (ip) {
    metadata->type = FD_INODE;
    metadata->ip = ip;
    return 0;
  }
  int rc = linux_ext4_open(path, &metadata->ext4_volume, &metadata->ext4_inode);
  if (rc) return linux_metadata_error(rc);
  metadata->type = FD_EXT4;
  return 0;
}

static void
linux_metadata_put(struct file *metadata)
{
  if(metadata->type==FD_MEMFD)linux_memfd_put(metadata->memfd);
  if(metadata->type==FD_EXT4_RW)ext4_rw_put(metadata);
  if(metadata->type==FD_MOUNT)ext4_rw_mount_put(metadata->mount_object);
  if(metadata->type==FD_FAT)linux_mount_put(metadata->mount);
  if (metadata->type == FD_INODE || metadata->type == FD_DEVICE) {
    begin_op();
    iput(metadata->ip);
    end_op();
  }
}

static int linux_file_stat(struct file *, struct linux_stat *, uint *);

static int
linux_truncate_permission(struct file *f, const struct linux_dac_cred *cred)
{
  if (cred->caps & LINUX_CAP_DAC_OVERRIDE) return 0;
  if (f->type == FD_EXT4 || f->type == FD_PROC) return -30;
  struct linux_stat st;
  int rc = linux_file_stat(f, &st, 0);
  if (rc) return rc;
  if ((st.mode & 0170000) == 0040000) return -21;
  if ((st.mode & 0170000) != 0100000) return -22;
  return linux_dac_permission(cred, st.uid, st.gid, st.mode, LINUX_DAC_WRITE);
}

static uint64
linux_truncate_impl(void)
{
  char path[MAXPATH];
  uint64 size;
  argaddr(1, &size);
  if (size > 0x7fffffffffffffffUL) return -22;
  int result = linux_argpath(0, path);
  if (result) return result;

  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  struct file metadata = {0};
  char resolved[MAXPATH];
  result = linux_resolve_at_dac(LINUX_AT_FDCWD, path, resolved, 1, 0, &cred);
  if (result) return result;
  if(ext4_rw_covered(resolved)) {
    result=ext4_rw_open_access(resolved,1,0,&metadata,&cred);if(result)return result;
    result = (metadata.rw_stat.mode & 0170000) == 0010000 ? -22 :
             ext4_rw_truncate(&metadata, size, linux_fsize_current());
    int error=ext4_rw_put(&metadata);
    return result?result:error;
  }
  result = linux_metadata_path(resolved, 0, &metadata);
  if (result) return result;
  initsleeplock(&metadata.ext4_lock, "truncate path");
  result = linux_truncate_permission(&metadata, &cred);
  if (!result) {
    metadata.writable = 1;
    result = filetruncate(&metadata, size);
  }
  linux_metadata_put(&metadata);
  return result;
}

static void prepare_path(int);
uint64 sys_linux_truncate(void)
{
  prepare_path(0);
  linux_namespace_lock();
  long rc = linux_truncate_impl();
  linux_namespace_unlock();
  return linux_fsize_result(rc);
}

static uint
linux_fat_mode(const struct fat16_node *node)
{
  uint mode = (node->attr & FAT16_ATTR_DIRECTORY) ? 0040755 : 0100644;
  if (node->attr & FAT16_ATTR_READONLY) mode &= ~0222U;
  return mode;
}

static void
ext4_stat_fields(struct file *f, struct linux_stat *st, const struct ext4_rw_stat *s)
{
  st->dev = ext4_rw_file_dev(f);
  st->ino = s->ino;
  st->mode = s->mode;
  st->nlink = s->nlink;
  st->uid = s->uid;
  st->gid = s->gid;
  st->size = s->size;
  st->blocks = s->blocks;
  st->blksize = ext4_rw_file_block_size(f);
  st->rdev = s->rdev;
  st->atime = s->atime;
  st->mtime = s->mtime;
  st->ctime = s->ctime;
  st->atime_ns = s->atime_ns;
  st->mtime_ns = s->mtime_ns;
  st->ctime_ns = s->ctime_ns;
}

static int linux_file_stat_details(struct file *f, struct linux_stat *st, uint *time_valid, uint *inode_flags)
{
  memset(st,0,sizeof(*st));
  if (time_valid) *time_valid = 0;
  if (f->type == FD_MEMFD) {
    struct linux_memfd_info info;
    linux_memfd_stat(f->memfd, &info);
    st->dev = 7;
    st->ino = info.ino;
    st->mode = info.mode;
    st->uid = info.uid;
    st->gid = info.gid;
    st->size = info.size;
    st->blocks = info.blocks;
    st->blksize = PGSIZE;
    st->atime = info.atime_ns / 1000000000UL;
    st->mtime = info.mtime_ns / 1000000000UL;
    st->ctime = info.ctime_ns / 1000000000UL;
    st->atime_ns = info.atime_ns % 1000000000UL;
    st->mtime_ns = info.mtime_ns % 1000000000UL;
    st->ctime_ns = info.ctime_ns % 1000000000UL;
    if (time_valid && info.ctime_ns) *time_valid = INODE_TIME_ATIME | INODE_TIME_MTIME | INODE_TIME_CTIME;
  } else if(f->rw_mount) {
    struct ext4_rw_stat s;int rc=ext4_rw_stat(f,&s);if(rc)return rc;
    ext4_stat_fields(f, st, &s);
    if (inode_flags) *inode_flags = s.flags;
    if(time_valid)*time_valid=INODE_TIME_ATIME|INODE_TIME_MTIME|INODE_TIME_CTIME;
  } else if(f->type==FD_FAT) {
    linux_mount_lock(f->mount);
    int e=fat16_refresh(linux_mount_volume(f->mount),&f->fat_node);
    if(!e) {
      st->dev=4;st->ino=f->fat_node.entry_offset==FAT16_ROOT_ENTRY?1:f->fat_node.entry_offset/32+2;
      st->gid = linux_mount_gid(f->mount);
      st->mode=linux_fat_mode(&f->fat_node);
      st->nlink=1;st->size=f->fat_node.size;st->blksize=linux_mount_volume(f->mount)->cluster_bytes;
      uint clusters=0;
      e=fat16_allocated_clusters(linux_mount_volume(f->mount),&f->fat_node,&clusters);
      st->blocks=(uint64)clusters*(st->blksize/512);
      if(f->fat_node.entry_offset==FAT16_ROOT_ENTRY)st->blocks=linux_mount_volume(f->mount)->root_bytes/512;
      st->atime=f->fat_node.atime;st->mtime=f->fat_node.mtime;
      if(time_valid)*time_valid=f->fat_node.time_valid&(INODE_TIME_ATIME|INODE_TIME_MTIME);
    }
    linux_mount_unlock(f->mount);if(e)return e;
  } else if (f->type == FD_PROC) {
    int e = linux_proc_stat(f,&st->ino,&st->mode,(uint64 *)&st->size);
    if (e) return e;
    st->dev=linux_sysfs_kind(f->special_kind) ? 8 :
            linux_proc_namespace(f->special_kind) && !f->special_pid ? 9 : 3;st->nlink=1;st->blksize=PGSIZE;
    if (f->special_kind == PROC_FDINFO || f->special_kind == PROC_FDINFO_DIR) {
      int pid = f->special_kind == PROC_FDINFO ? f->special_pid / NOFILE : f->special_pid;
      struct linux_process_info info;
      if (!linux_process_info(pid, &info)) {
        st->uid = info.uids.effective;
        st->gid = info.gids.effective;
      }
    }
  } else if (f->type == FD_EXT4) {
    struct ext4_ro_inode *in = &f->ext4_inode;
    st->dev = 2; st->ino = in->number; st->mode = in->mode; st->nlink = in->links;
    st->uid = in->uid; st->gid = in->gid; st->size = in->size;
    st->blksize = f->ext4_volume.geometry.block_size; st->blocks = in->blocks;
    st->atime = in->atime; st->mtime = in->mtime; st->ctime = in->ctime;
    if (time_valid) *time_valid = INODE_TIME_ATIME | INODE_TIME_MTIME | INODE_TIME_CTIME;
  } else if (f->ip) {
    ilock(f->ip);
    st->dev = f->ip->dev; st->ino = f->ip->inum; st->nlink = f->ip->nlink;
    st->uid = f->ip->uid; st->gid = f->ip->gid;
    st->mode = (f->ip->type == T_DIR ? 0040000 :
               f->ip->type == T_DEVICE ? 0020000 :
               f->ip->type == T_BLOCK ? 0060000 : f->ip->type == T_SYMLINK ? 0120000 :
               f->ip->type == T_FIFO ? 0010000 : f->ip->type == T_SOCKET ? 0140000 :
               0100000) | f->ip->mode;
    st->size = f->ip->size; st->blksize = BSIZE;
    st->blocks = iblocks(f->ip);
    if ((f->ip->type == T_DEVICE || f->ip->type == T_BLOCK)) {
      uint maj = (ushort)f->ip->major, min = (ushort)f->ip->minor;
      if (f->ip->type == T_DEVICE && maj == LINUX_DEVICE_NULL) { maj=1; min=3; }
      else if (f->ip->type == T_DEVICE && maj == LINUX_DEVICE_URANDOM) { maj=1; min=9; }
      st->rdev = (min & 255) | ((uint64)maj << 8) | ((uint64)(min & ~255U) << 12);
    }
    st->atime = f->ip->atime; st->atime_ns = f->ip->atime_ns;
    st->mtime = f->ip->mtime; st->mtime_ns = f->ip->mtime_ns;
    st->ctime = f->ip->ctime; st->ctime_ns = f->ip->ctime_ns;
    if (time_valid) *time_valid = f->ip->time_valid;
    iunlock(f->ip);
  } else if (f->type == FD_PIPE) {
    st->mode = 0010000 | 0600; st->nlink = 1; st->blksize = PGSIZE;
    st->gid = f->synthetic_gid;
  } else if (f->type == FD_EPOLL || f->type == FD_TIMERFD || f->type == FD_EVENTFD ||
             f->type == FD_INOTIFY || f->type == FD_SIGNALFD || f->type == FD_FSCONTEXT ||
             f->type == FD_PERF) {
    st->dev = 6; st->ino = 1; st->mode = 0600; st->nlink = 1; st->blksize = PGSIZE;
  } else if (f->type == FD_SOCKET) {
    st->ino = f->socket ? linux_socket_inode(f->socket) : f->off;
    st->mode = 0140000 | 0777; st->nlink = 1; st->blksize = PGSIZE;
    st->gid = f->synthetic_gid;
  } else if (f->type == FD_MOUNT) {
    struct ext4_rw_stat s;
    uint dev, block_size;
    int rc = ext4_rw_mount_stat(f->mount_object, &s, &dev, &block_size);
    if (rc) return rc;
    st->dev = dev; st->ino = s.ino; st->mode = s.mode; st->nlink = s.nlink;
    st->uid = s.uid; st->gid = s.gid; st->size = s.size; st->blocks = s.blocks;
    st->blksize = block_size;
    st->atime = s.atime; st->mtime = s.mtime; st->ctime = s.ctime;
    st->atime_ns = s.atime_ns; st->mtime_ns = s.mtime_ns; st->ctime_ns = s.ctime_ns;
    if (time_valid) *time_valid = INODE_TIME_ATIME | INODE_TIME_MTIME | INODE_TIME_CTIME;
  } else return -9;
  return 0;
}

static int
linux_file_stat(struct file *f, struct linux_stat *st, uint *time_valid)
{
  return linux_file_stat_details(f, st, time_valid, 0);
}

static int
linux_fcntl_setflags(struct file *f, uint64 flags)
{
  int may_set_noatime = 0;
  if (flags & LINUX_O_NOATIME) {
    struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
    if (cred.caps & LINUX_CAP_FOWNER) {
      may_set_noatime = 1;
    } else {
      struct linux_stat st;
      if (!linux_file_stat(f, &st, 0)) may_set_noatime = linux_dac_owner(&cred, st.uid);
    }
  }
  return filesetflags(f, flags, may_set_noatime);
}

uint64 sys_linux_fstat(void)
{
  int fd;uint64 addr;argint(0,&fd);argaddr(1,&addr);
  struct file *f=proc_fdget_any(myproc(),fd);if(!f)return -9;
  struct linux_stat st;int rc=linux_file_stat(f,&st,0);fileclose(f);if(rc)return rc;
  struct proc *p=myproc();
  return copyout(p->mm->root,p->mm->sz,addr,(char *)&st,sizeof(st))<0?-14:0;
}

// An empty path selects the open file itself. As in linux_scalar_io,
// the sole files-table owner cannot replace this descriptor while the
// syscall is running, even if a live inode lookup sleeps. Avoid a
// temporary metadata handle (and its mount-gate round trip) in this
// case. All other paths retain the owned metadata snapshot.
static int
stat_target(int fd, struct linux_path_input *path, int flags,
            struct file *storage, struct file **result)
{
  if ((flags & LINUX_AT_EMPTY_PATH) && !path->name[0] &&
      (uint)fd < NOFILE && boot_info.cpu_count == 1) {
    struct files_context *files = myproc()->files;
    if (__atomic_load_n(&files->ref, __ATOMIC_ACQUIRE) == 1) {
      struct file *f = files->ofile[fd];
      if (f && !f->path_only && f->type == FD_EXT4_RW && f->rw_mount &&
          f->rw_handle && (f->rw_stat.mode & 0170000) == 0100000) {
        *result = f;
        return 0;
      }
    }
  }
  *result = storage;
  return linux_metadata_at_user(fd, path->name, flags, storage);
}

static int
stat_flags_valid(int flags)
{
  return !(flags & ~(LINUX_AT_SYMLINK_NOFOLLOW | LINUX_AT_EMPTY_PATH | 0x800));
}

static int
statx_flags_valid(int flags, uint mask)
{
  return stat_flags_valid(flags & ~0x6000) && (flags & 0x6000) != 0x6000 &&
         !(mask & 0x80000000U);
}

uint64
sys_linux_newfstatat(void)
{
  int dirfd, flags;
  uint64 address;
  struct linux_path_input input;
  argint(0, &dirfd); argaddr(2, &address); argint(3, &flags);
  // AT_NO_AUTOMOUNT is accepted: this namespace has no automount triggers.
  if (!stat_flags_valid(flags)) return -22;
  int rc = linux_copy_path(1, &input, flags & LINUX_AT_EMPTY_PATH);
  if (rc) return rc;
  struct file metadata, *target;
  rc = stat_target(dirfd, &input, flags, &metadata, &target);
  linux_free_path(&input);
  if (rc) return rc;
  struct linux_stat st;
  rc = linux_file_stat(target, &st, 0);
  if (target == &metadata) linux_metadata_put(&metadata);
  if (rc) return rc;
  struct proc *p = myproc();
  return copyout(p->mm->root, p->mm->sz, address, (char *)&st, sizeof(st)) < 0 ? -14 : 0;
}

// LoongArch glibc 使用 statx 实现 fstat；复用相同的真实文件元数据。
struct linux_statx_time {long sec;uint nsec;int reserved;};
struct linux_statx {
  uint mask,blksize;uint64 attributes;
  uint nlink,uid,gid;ushort mode,pad;
  uint64 ino,size,blocks,attributes_mask;
  struct linux_statx_time atime,btime,ctime,mtime;
  uint rdev_major,rdev_minor,dev_major,dev_minor;
  uint64 mnt_id;uint dio_mem_align,dio_offset_align;uint64 spare[12];
};
_Static_assert(sizeof(struct linux_statx)==256,"Linux statx ABI size");
_Static_assert(__builtin_offsetof(struct linux_statx,atime)==64,"Linux statx time ABI");

static int
linux_statx_mount_root(const struct file *file, const struct linux_stat *stat)
{
  if ((stat->mode & 0170000) != 0040000)
    return 0;
  switch (file->type) {
  case FD_INODE:
    return stat->ino == ROOTINO;
  case FD_PROC:
    return file->special_kind == PROC_ROOT;
  case FD_FAT:
    return file->fat_node.entry_offset == FAT16_ROOT_ENTRY;
  case FD_EXT4_RW:
    return ext4_rw_is_root_inode(stat->ino);
  default:
    return 0;
  }
}

static void
statx_fields(struct linux_statx *sx, const struct linux_stat *st, uint valid,
             uint inode_flags, int ext_attributes, int mount_root)
{
  const uint64 mount_root_flag = 0x2000; // STATX_ATTR_MOUNT_ROOT
  memset(sx, 0, sizeof(*sx));
  sx->attributes_mask = mount_root_flag;
  if (mount_root) sx->attributes |= mount_root_flag;
  if (ext_attributes) {
    // These statx attributes use the corresponding ext inode flag bits.
    const uint64 inode_mask = 0x4 | 0x10 | 0x20 | 0x40;
    sx->attributes_mask |= inode_mask;
    sx->attributes |= inode_flags & inode_mask;
  }
  sx->mask = 0x71f | ((valid & INODE_TIME_ATIME) ? 0x20 : 0) |
             ((valid & INODE_TIME_MTIME) ? 0x40 : 0) |
             ((valid & INODE_TIME_CTIME) ? 0x80 : 0);
  sx->blksize = st->blksize;
  sx->nlink = st->nlink;
  sx->uid = st->uid;
  sx->gid = st->gid;
  sx->mode = st->mode;
  sx->ino = st->ino;
  sx->size = st->size;
  sx->blocks = st->blocks;
  sx->atime.sec = st->atime;
  sx->mtime.sec = st->mtime;
  sx->ctime.sec = st->ctime;
  sx->atime.nsec = st->atime_ns;
  sx->mtime.nsec = st->mtime_ns;
  sx->ctime.nsec = st->ctime_ns;
  sx->dev_major = (st->dev >> 8) & 0xfff;
  sx->dev_minor = (st->dev & 255) | ((st->dev >> 12) & 0xffffff00);
  sx->rdev_major = (st->rdev >> 8) & 0xfff;
  sx->rdev_minor = (st->rdev & 255) | ((st->rdev >> 12) & 0xffffff00);
}

// UP with IRQs masked. All fallback checks precede the first user write.
// For *at requests only an accessible, empty string selects the descriptor.
// A page fault, COW or live metadata lookup needs the full syscall path.
int
linux_file_user_ready(struct proc *p, int nr)
{
  struct trapframe *tf = p->trapframe;
  int fd = (int)tf->a0;
  if ((uint)fd >= NOFILE || p->wait_restart.active || p->wait_restart.buffer)
    return -1;
  struct file *f = p->files->ofile[fd];
  if (!f || f->type != FD_EXT4_RW || !f->rw_mount || f->path_only ||
      (f->rw_stat.mode & 0170000) != 0100000) return -1;
  if (nr == LINUX_SYS_lseek) return fileseek_ready(f, (long)tf->a1, (int)tf->a2);

  struct ext4_rw_stat s;
  if (p->mm->used_p3_shared || !ext4_rw_stat_ready(f, &s)) return -1;
  uint64 address = tf->a1;
  int extended = nr == LINUX_SYS_statx;
  if (nr != LINUX_SYS_fstat) {
    int flags = extended ? (int)tf->a2 : (int)tf->a3;
    if (!(flags & LINUX_AT_EMPTY_PATH) ||
        (extended ? !statx_flags_valid(flags, (uint)tf->a3) : !stat_flags_valid(flags)) ||
        __atomic_load_n(&p->files->ref, __ATOMIC_RELAXED) != 1) return -1;
    const char *path = vm_resident_span_irqoff(p->mm->root, tf->a1, 1, 0);
    if (!path || *path) return -1;
    address = extended ? tf->a4 : tf->a2;
  }
  struct linux_stat st;
  struct linux_statx sx;
  uint size = extended ? sizeof(sx) : sizeof(st);
  char *dst = vm_resident_span_irqoff(p->mm->root, address, size, 1);
  if (!dst) return -1;
  memset(&st, 0, sizeof(st));
  ext4_stat_fields(f, &st, &s);
  if (extended) {
    uint valid = INODE_TIME_ATIME | INODE_TIME_MTIME | INODE_TIME_CTIME;
    statx_fields(&sx, &st, valid, s.flags, ext4_rw_file_inode_flags(f),
                 linux_statx_mount_root(f, &st));
    memmove(dst, &sx, sizeof(sx));
  } else {
    memmove(dst, &st, sizeof(st));
  }
  p->mm->copy_seq++;
  return 0;
}

uint64 sys_linux_statx(void)
{
  int dirfd,flags,mask;uint64 address;struct linux_path_input input;
  argint(0,&dirfd);argint(2,&flags);argint(3,&mask);argaddr(4,&address);
  if (!statx_flags_valid(flags, mask)) return -22;
  int path_error = linux_copy_path(1, &input, flags & LINUX_AT_EMPTY_PATH);
  if (path_error) return path_error;
  struct file metadata, *target;
  int rc = stat_target(dirfd, &input, flags, &metadata, &target);
  linux_free_path(&input);
  if(rc)return rc;
  struct linux_stat st;uint valid, inode_flags = 0;
  int ext_attributes = ext4_rw_file_inode_flags(target);
  rc = linux_file_stat_details(target, &st, &valid, &inode_flags);
  int mount_root = !rc && linux_statx_mount_root(target, &st);
  if (target == &metadata) linux_metadata_put(&metadata);
  if(rc)return rc;
  struct linux_statx sx;
  statx_fields(&sx, &st, valid, inode_flags, ext_attributes, mount_root);
  struct proc *p=myproc();
  return copyout(p->mm->root,p->mm->sz,address,(char *)&sx,sizeof(sx))<0?-14:0;
}

static int
linux_own_proc_fd_directory(const struct file *f)
{
  return f->type == FD_PROC && f->special_kind == PROC_FDS &&
         f->special_pid == proc_tgid(myproc());
}

int
linux_search_directory(const char *path, const struct linux_dac_cred *cred)
{
  struct file metadata = {0};
  int rc = linux_metadata_path(path, LINUX_AT_SYMLINK_NOFOLLOW, &metadata);
  if (rc) return rc;
  if (linux_own_proc_fd_directory(&metadata)) {
    linux_metadata_put(&metadata);
    return 0;
  }
  struct linux_stat st;
  rc = linux_file_stat(&metadata, &st, 0);
  linux_metadata_put(&metadata);
  if (rc) return rc;
  if ((st.mode & 0170000U) != 0040000U) return -20;
  return linux_dac_permission(cred, st.uid, st.gid, st.mode, LINUX_DAC_EXEC);
}

static int
linux_resolve_mutation(int fd, const char *input, char *path, int follow,
                       const struct linux_dac_cred *cred)
{
  return linux_resolve_at_dac(fd, input, path, follow, 0, cred);
}

// All directory mutations and path/mode changes hold the namespace lock.
static int
linux_mutation_stat(const char *path, struct linux_stat *stat, int parent)
{
  struct file metadata = {0};
  int rc = linux_metadata_path(path, LINUX_AT_SYMLINK_NOFOLLOW, &metadata);
  if (rc) return rc;
  rc = parent && metadata.type == FD_PROC ? -30 : linux_file_stat(&metadata, stat, 0);
  linux_metadata_put(&metadata);
  return rc;
}

static int
linux_mutation_parent(const char *path, struct linux_stat *parent,
                      const struct linux_dac_cred *cred)
{
  char directory[MAXPATH];
  safestrcpy(directory, path, sizeof(directory));
  uint end = strlen(directory);
  while (end > 1 && directory[end - 1] == '/') end--;
  while (end > 1 && directory[end - 1] != '/') end--;
  directory[end > 1 ? end - 1 : 1] = 0;

  int rc = linux_mutation_stat(directory, parent, 1);
  if (rc) return rc;
  if ((parent->mode & 0170000) != 0040000) return -20;
  return linux_dac_permission(cred, parent->uid, parent->gid, parent->mode,
                              LINUX_DAC_WRITE | LINUX_DAC_EXEC);
}

int
linux_check_create_parent(const char *path, const struct linux_dac_cred *cred)
{
  if (cred->caps & LINUX_CAP_DAC_OVERRIDE) return 0;
  struct linux_stat parent;
  return linux_mutation_parent(path, &parent, cred);
}

static int
linux_check_new_entry(const char *path, const struct linux_dac_cred *cred)
{
  if (cred->caps & LINUX_CAP_DAC_OVERRIDE) return 0;
  struct linux_stat victim;
  int rc = linux_mutation_stat(path, &victim, 0);
  if (rc != -2) return rc ? rc : -17;
  return linux_check_create_parent(path, cred);
}

static int
linux_check_delete(const char *path, const struct linux_stat *victim,
                   struct linux_stat *parent, const struct linux_dac_cred *cred)
{
  int rc = linux_mutation_parent(path, parent, cred);
  if (rc) return rc;
  return linux_dac_sticky(cred, parent->mode, parent->uid, victim->uid);
}

static int
linux_mutation_privileged(const struct linux_dac_cred *cred)
{
  uint needed = LINUX_CAP_DAC_OVERRIDE | LINUX_CAP_FOWNER;
  return (cred->caps & needed) == needed;
}

static int
linux_access_check(int dirfd, const char *input, int flags, int mode,
                   const struct linux_dac_cred *cred, const struct linux_dac_cred *search)
{
  struct file metadata;
  int rc = linux_metadata_at_dac(dirfd, input, flags, &metadata, search);
  if (rc) return rc;
  struct linux_stat st;
  rc = linux_file_stat(&metadata, &st, 0);
  uint type = st.mode & 0170000;
  if (!rc && (mode & LINUX_DAC_WRITE) &&
      (type == 0100000 || type == 0040000 || type == 0120000) &&
      (metadata.type == FD_EXT4 ||
       (metadata.type == FD_EXT4_RW && ext4_rw_file_readonly(&metadata))))
    rc = -30; // The ext4 superblock is read-only, even before DAC.
  int readonly = metadata.type == FD_PROC && !linux_proc_writable(metadata.special_kind);
  if(metadata.type==FD_FAT){linux_mount_lock(metadata.mount);readonly=!linux_mount_volume(metadata.mount)->io.write;linux_mount_unlock(metadata.mount);}
  linux_metadata_put(&metadata);
  if (rc) return rc;
  rc = linux_dac_permission(cred, st.uid, st.gid, st.mode, mode);
  if (rc) return rc;
  if ((mode & LINUX_DAC_WRITE) && readonly) return -30;
  return 0;
}

int
linux_unix_path_write_access(const char *path)
{
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  linux_namespace_lock();
  int rc = linux_access_check(LINUX_AT_FDCWD, path, 0, LINUX_DAC_WRITE, &cred,
                              linux_dac_search_cred(&cred));
  linux_namespace_unlock();
  return rc;
}

// Pin the inode, not its pathname. The reference survives rename and unlink
// and prevents the filesystem from reusing an unlinked inode while bound.
int
linux_unix_socket_lookup(const char *input, struct file *pin)
{
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  char path[MAXPATH];
  linux_namespace_lock();
  int result = linux_resolve_at_dac(LINUX_AT_FDCWD, input, path, 1, 0, &cred);
  if (!result) result = linux_metadata_path(path, 0, pin);
  if (!result) {
    struct linux_stat st;
    result = linux_file_stat(pin, &st, 0);
    if (!result) result = linux_dac_permission(&cred, st.uid, st.gid, st.mode, LINUX_DAC_WRITE);
    if (!result && (st.mode & 0170000) != 0140000) result = -111;
    if (!result && pin->type == FD_EXT4_RW) {
      linux_metadata_put(pin);
      pin->type = FD_NONE;
      result = ext4_rw_open_path(path, LINUX_O_PATH, 0, pin);
    } else if (!result && pin->type != FD_INODE) result = -111;
    if (result) {
      linux_metadata_put(pin);
      pin->type = FD_NONE;
    }
  }
  linux_namespace_unlock();
  return result;
}

void
linux_unix_socket_put(struct file *pin)
{
  linux_metadata_put(pin);
  kfree(pin);
}

static uint64
linux_faccessat(int flags)
{
  int dirfd, mode;
  char input[MAXPATH];
  argint(0, &dirfd);
  argint(2, &mode);
  if ((mode & ~7) ||
      (flags & ~(LINUX_AT_SYMLINK_NOFOLLOW | LINUX_AT_EACCESS | LINUX_AT_EMPTY_PATH)))
    return -22;
  int rc = linux_argpath(1, input);
  if (rc) return rc;

  struct proc *p = myproc();
  struct linux_dac_cred fs = linux_fs_dac_cred(p);
  struct linux_dac_cred cred = linux_dac_for_access(fs, p->uids.real, p->gids.real, p->caps.permitted,
                                                   flags & LINUX_AT_EACCESS);
  const struct linux_dac_cred *search = linux_dac_search_cred(&cred);
  // Checked relative paths use the current namespace and its cached dirfd
  // paths. Serialize lookup against the existing rename/cwd updates.
  if (search) linux_namespace_lock();
  rc = linux_access_check(dirfd, input, flags, mode, &cred, search);
  if (search) linux_namespace_unlock();
  return rc;
}

uint64
sys_linux_faccessat(void)
{
  // The old raw syscall takes three arguments and ignores a3.
  return linux_faccessat(0);
}

uint64
sys_linux_faccessat2(void)
{
  int flags;
  argint(3, &flags);
  return linux_faccessat(flags);
}

// A nonnegative mode selects chmod. chown takes two independently optional IDs.
static int
linux_setattr(struct file *metadata, int mode, uint uid, uint gid, const struct linux_dac_cred *cred)
{
  int rc = 0;
  int native = metadata->ip != 0;
  int ext4 = metadata->rw_mount != 0;
  if (ext4 && ext4_rw_file_readonly(metadata)) return -30;
  uint bypass = mode < 0 ? LINUX_CAP_CHOWN : LINUX_CAP_FOWNER | LINUX_CAP_FSETID;
  if ((native || ext4) && (cred->caps & bypass) != bypass) {
    struct linux_stat st;
    rc = linux_file_stat(metadata, &st, 0);
    if (rc) return rc;
    rc = mode < 0 ? linux_dac_chown(cred, st.uid, st.gid, uid, gid) :
                    linux_dac_chmod(cred, st.uid, st.gid, &mode);
    if (rc) return rc;
  }
  if (native) {
    struct inode *ip = metadata->ip;
    begin_op();
    ilock(ip);
    if (mode >= 0) {
      ip->mode = mode;
    } else {
      if (uid != (uint)-1) ip->uid = uid;
      if (gid != (uint)-1) ip->gid = gid;
      if (ip->type != T_DIR) {
        ip->mode &= ~04000;
        if (ip->mode & 0010) ip->mode &= ~02000;
      }
    }
    iupdate(ip); // Also updates ctime when both IDs are unchanged.
    iunlock(ip);
    end_op();
  } else if (ext4) {
    uint64 now;
    rc = boot_realtime_ns(&now);
    if (!rc) rc = ext4_rw_setattr(metadata, mode, uid, gid, now);
  } else if (metadata->type == FD_EXT4 || metadata->type == FD_PROC) {
    rc = -30;
  } else if (metadata->type == FD_FAT) {
    linux_mount_lock(metadata->mount);
    rc = linux_mount_volume(metadata->mount)->io.write ? -95 : -30;
    linux_mount_unlock(metadata->mount);
  } else {
    rc = -95;
  }
  return rc;
}

static int
linux_setattr_at(int dirfd, int flags, int mode, uint uid, uint gid)
{
  char path[MAXPATH];
  struct file metadata;
  int rc = linux_argpath(1, path);
  if (rc) return rc;
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());

  // A path-only p3 metadata reference pins the mount. Hold the namespace
  // until the update completes so its inode number cannot be unlinked/reused.
  linux_namespace_lock();
  rc = linux_metadata_at_checked(dirfd, path, flags, &metadata, &cred);
  if (!rc) {
    rc = linux_setattr(&metadata, mode, uid, gid, &cred);
    linux_metadata_put(&metadata);
  }
  linux_namespace_unlock();
  return rc;
}

uint64
sys_linux_inotify_add_watch(void)
{
  int fd, argument;
  argint(0, &fd);
  argint(2, &argument);
  uint mask = argument;
  const uint supported = 0xfff | LINUX_IN_ONLYDIR | LINUX_IN_DONT_FOLLOW |
                         LINUX_IN_EXCL_UNLINK | LINUX_IN_MASK_CREATE |
                         LINUX_IN_MASK_ADD | LINUX_IN_ONESHOT;
  if (!(mask & 0xfff) || (mask & ~supported) ||
      (mask & LINUX_IN_MASK_CREATE && mask & LINUX_IN_MASK_ADD)) return -22;
  struct proc *p = myproc();
  struct file *f = proc_fdget(p, fd);
  if (!f) return -9;
  int rc = -22;
  struct linux_path_input input;
  if (f->type != FD_INOTIFY) goto out;
  rc = linux_copy_path(1, &input, 0);
  if (rc) goto out;

  struct linux_dac_cred cred = linux_fs_dac_cred(p);
  struct file metadata;
  int flags = mask & LINUX_IN_DONT_FOLLOW ? LINUX_AT_SYMLINK_NOFOLLOW : 0;
  linux_namespace_lock();
  rc = linux_metadata_at_checked(LINUX_AT_FDCWD, input.name, flags, &metadata, &cred);
  if (!rc) {
    struct linux_stat st;
    rc = linux_file_stat(&metadata, &st, 0);
    if (!rc && (mask & LINUX_IN_ONLYDIR) && (st.mode & 0170000) != 0040000)
      rc = -20;
    if (!rc) rc = linux_dac_permission(&cred, st.uid, st.gid, st.mode, LINUX_DAC_READ);
    if (!rc) rc = metadata.type == FD_EXT4_RW ?
                  ext4_rw_inotify_watch(&metadata, f->inotify, mask) : -95;
    linux_metadata_put(&metadata);
  }
  linux_namespace_unlock();
  linux_free_path(&input);
out:
  fileclose(f);
  return rc;
}

uint64
sys_linux_fchmod(void)
{
  int fd, mode;
  argint(0, &fd);
  argint(1, &mode);
  struct file *f = proc_fdget(myproc(), fd);
  if (!f) return -9;
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  linux_namespace_lock();
  int rc = linux_setattr(f, mode & 07777, 0, 0, &cred);
  linux_namespace_unlock();
  fileclose(f);
  return rc;
}

uint64
sys_linux_fchmodat(void)
{
  int dirfd, mode;
  argint(0, &dirfd);
  argint(2, &mode);
  // asm-generic syscall 53 takes three arguments and follows the final link.
  return linux_setattr_at(dirfd, 0, mode & 07777, 0, 0);
}

uint64
sys_linux_fchown(void)
{
  int fd, uid, gid;
  argint(0, &fd);
  argint(1, &uid);
  argint(2, &gid);
  struct file *f = proc_fdget(myproc(), fd);
  if (!f) return -9;
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  linux_namespace_lock();
  int rc = linux_setattr(f, -1, (uint)uid, (uint)gid, &cred);
  linux_namespace_unlock();
  fileclose(f);
  return rc;
}

uint64
sys_linux_fchownat(void)
{
  int dirfd, uid, gid, flags;
  argint(0, &dirfd);
  argint(2, &uid);
  argint(3, &gid);
  argint(4, &flags);
  if (flags & ~(LINUX_AT_EMPTY_PATH | LINUX_AT_SYMLINK_NOFOLLOW))
    return -22;
  return linux_setattr_at(dirfd, flags, -1, (uint)uid, (uint)gid);
}

struct linux_file_time { long sec, nsec; };
_Static_assert(sizeof(struct linux_file_time) == 16, "Linux timespec64 size");

uint64
sys_linux_utimensat(void)
{
  int dirfd, flags;
  uint64 pathname, times;
  argint(0, &dirfd); argaddr(1, &pathname); argaddr(2, &times); argint(3, &flags);
  struct linux_file_time requested[2] = {{0, LINUX_UTIME_NOW}, {0, LINUX_UTIME_NOW}};
  struct proc *p = myproc();
  if (times) {
    if (copyin(p->mm->root, p->mm->sz, (char *)requested, times, sizeof(requested)) < 0) return -14;
    // Linux v6.6 short-circuits before checking path, descriptor or flags.
    if (requested[0].nsec == LINUX_UTIME_OMIT &&
        requested[1].nsec == LINUX_UTIME_OMIT) return 0;
  }
  if (flags & ~(LINUX_AT_SYMLINK_NOFOLLOW | LINUX_AT_EMPTY_PATH)) return -22;
  char input[MAXPATH];
  if (!pathname && dirfd != LINUX_AT_FDCWD) {
    if (flags) return -22;
    input[0] = 0;
    flags = LINUX_AT_EMPTY_PATH;
  } else {
    int rc = linux_argpath(1, input);
    if (rc) return rc;
  }
  struct file metadata;
  struct linux_dac_cred cred = linux_fs_dac_cred(p);
  // Path-only ext4 metadata pins the mount, not the inode. Keep the
  // resolved entry stable until the update has completed.
  linux_namespace_lock();
  int rc = linux_metadata_at_checked(dirfd, input, flags, &metadata, &cred);
  if (rc) goto unlock;
  for (int i = 0; i < 2; i++) {
    long nsec = requested[i].nsec;
    if (nsec != LINUX_UTIME_NOW && nsec != LINUX_UTIME_OMIT &&
        (nsec < 0 || nsec >= 1000000000L)) { rc = -22; goto out; }
  }
  if (metadata.type == FD_EXT4 ||
      (metadata.type == FD_EXT4_RW && ext4_rw_file_readonly(&metadata))) {
    rc = -30;
    goto out;
  }
  if (metadata.type != FD_INODE && metadata.type != FD_DEVICE &&
      metadata.type != FD_EXT4_RW) { rc = -95; goto out; }
  if (!(cred.caps & LINUX_CAP_FOWNER)) {
    struct linux_stat st;
    rc = linux_file_stat(&metadata, &st, 0);
    if (rc) goto out;
    int both_now = requested[0].nsec == LINUX_UTIME_NOW && requested[1].nsec == LINUX_UTIME_NOW;
    rc = linux_dac_set_times(&cred, st.uid, st.gid, st.mode, both_now);
    if (rc) goto out;
  }
  uint64 now;
  rc = boot_realtime_ns(&now);
  if (rc) goto out;
  for (int i = 0; i < 2; i++) {
    if (requested[i].nsec == LINUX_UTIME_NOW) {
      requested[i].sec = now / 1000000000UL;
      requested[i].nsec = now % 1000000000UL;
    }
  }
  if (metadata.type == FD_EXT4_RW) {
    uint fields = (requested[0].nsec != LINUX_UTIME_OMIT ? INODE_TIME_ATIME : 0) |
                  (requested[1].nsec != LINUX_UTIME_OMIT ? INODE_TIME_MTIME : 0);
    struct ext4_rw_stat change = {
      .atime = requested[0].sec, .atime_ns = requested[0].nsec,
      .mtime = requested[1].sec, .mtime_ns = requested[1].nsec,
      .ctime = now / 1000000000UL, .ctime_ns = now % 1000000000UL,
    };
    rc = ext4_rw_set_times(&metadata, &change, fields);
    goto out;
  }
  begin_op();
  struct inode *ip = metadata.ip;
  ilock(ip);
  if (requested[0].nsec != LINUX_UTIME_OMIT) {
    ip->atime = requested[0].sec; ip->atime_ns = requested[0].nsec;
    ip->time_valid |= INODE_TIME_ATIME;
  }
  if (requested[1].nsec != LINUX_UTIME_OMIT) {
    ip->mtime = requested[1].sec; ip->mtime_ns = requested[1].nsec;
    ip->time_valid |= INODE_TIME_MTIME;
  }
  ip->ctime = now / 1000000000UL; ip->ctime_ns = now % 1000000000UL;
  ip->time_valid |= INODE_TIME_CTIME;
  iupdate(ip);
  iunlock(ip);
  end_op();
out:
  linux_metadata_put(&metadata);
unlock:
  linux_namespace_unlock();
  return rc;
}

uint64
sys_fstat(void)
{
  struct file *f;
  uint64 st; // user pointer to struct stat

  argaddr(1, &st);
  int fd;
  argint(0, &fd);
  if ((f = proc_fdget(myproc(), fd)) == 0)
    return -1;
  int rc = filestat(f, st);
  fileclose(f);
  return rc;
}

// Native ABI remains an inode filesystem. Refuse virtual covered paths rather
// than using a stale native cwd or creating invisible files behind a mount.
static int native_path_hidden(const char *input)
{
  struct proc *p=myproc();
  acquire(&p->fs->lock);
  int virtual_cwd=p->fs->linux_cwd_backend;
  release(&p->fs->lock);
  if(virtual_cwd && input[0]!='/')return 1;
  char path[MAXPATH];
  if(linux_abspath(input,path)<0)return 0; // native lookup checks its own errors
  if(linux_virtual_path(path))return 1;
  if(ext4_rw_covered(path))return 1;
  struct linux_mount *m;struct fat16_node node;
  int rc=linux_fat_lookup(path,&m,&node);
  if(!rc)linux_mount_put(m);
  return rc!=1;
}

// Create the path new as a link to the same inode as old.
static int
native_link_paths(char *old, char *new)
{
  char name[DIRSIZ];
  begin_op();
  struct inode *ip = namei(old);
  if (!ip) {
    end_op();
    return -2;
  }

  ilock(ip);
  int rc = ip->type == T_DIR ? -1 : ip->nlink >= NLINK_MAX ? -31 : 0;
  if (rc) {
    iunlockput(ip);
    end_op();
    return rc;
  }

  ip->nlink++;
  iupdate(ip);
  iunlock(ip);

  struct inode *dp = nameiparent(new, name);
  if (!dp)
    rc = -2;
  else {
    ilock(dp);
    struct inode *existing = 0;
    // Linking into an orphaned directory would leak the source inode.
    if (!dp->nlink) rc = -2;
    else if (dp->dev != ip->dev) rc = -18;
    else if ((existing = dirlookup(dp, name, 0))) rc = -17;
    else if (dirlink(dp, name, ip->inum) < 0) rc = -28;
    iunlockput(dp);
    if (existing) iput(existing);
  }
  if (rc) {
    ilock(ip);
    ip->nlink--;
    iupdate(ip);
    iunlock(ip);
  }
  iput(ip);
  end_op();
  return rc;
}

static uint64
native_link_impl(void)
{
  char new[MAXPATH], old[MAXPATH];
  if (argstr(0, old, MAXPATH) < 0 || argstr(1, new, MAXPATH) < 0) return -1;
  if (native_path_hidden(old) || native_path_hidden(new)) return -1;
  return native_link_paths(old, new) ? -1 : 0;
}
// Is the directory dp empty except for "." and ".." ?
static int
isdirempty(struct inode *dp)
{
  int off;
  struct dirent de;

  for (off = 2 * sizeof(de); off < dp->size; off += sizeof(de)) {
    if (readi(dp, 0, (uint64)&de, off, sizeof(de)) != sizeof(de))
      panic("isdirempty: readi");
    if (de.inum != 0)
      return 0;
  }
  return 1;
}

static int
unlink_path(char *path, int linux_flags)
{
  struct inode *ip, *dp;
  struct dirent de;
  char name[DIRSIZ];
  uint off;

  begin_op();
  if ((dp = nameiparent(path, name)) == 0) {
    end_op();
    return -1;
  }

  ilock(dp);

  // Cannot unlink "." or "..".
  if (namecmp(name, ".") == 0 || namecmp(name, "..") == 0)
    goto bad;

  if ((ip = dirlookup(dp, name, &off)) == 0)
    goto bad;
  ilock(ip);

  if (linux_flags >= 0 && ((ip->type == T_DIR) != !!(linux_flags & 0x200))) {
    int err = ip->type == T_DIR ? -21 : -20;
    iunlockput(ip);
    iunlockput(dp);
    end_op();
    return err;
  }
  if (ip->nlink < 1)
    panic("unlink: nlink < 1");
  if (ip->type == T_DIR && !isdirempty(ip)) {
    iunlockput(ip);
    if (linux_flags >= 0) {
      iunlockput(dp);
      end_op();
      return -39;
    }
    goto bad;
  }

  memset(&de, 0, sizeof(de));
  if (writei(dp, 0, (uint64)&de, off, sizeof(de)) != sizeof(de))
    panic("unlink: writei");
  if (ip->type == T_DIR) {
    dp->nlink--;
    iupdate(dp);
  }
  iunlockput(dp);

  ip->nlink--;
  iupdate(ip);
  iunlockput(ip);

  end_op();

  return 0;

bad:
  iunlockput(dp);
  end_op();
  return -1;
}

static uint64
native_unlink_impl(void)
{
  char path[MAXPATH];
  if (argstr(0, path, sizeof(path)) < 0) return -1;
  if(native_path_hidden(path))return -1;
  char absolute[MAXPATH];
  if(linux_abspath(path,absolute)==0 && linux_mount_protected(absolute))return -1;
  return unlink_path(path, -1);
}

static int
linux_final_dot(const char *path)
{
  int end = strlen(path), start;
  while (end && path[end-1] == '/') end--;
  start = end;
  while (start && path[start-1] != '/') start--;
  if (end-start == 1 && path[start] == '.') return 1;
  if (end-start == 2 && path[start] == '.' && path[start+1] == '.') return 2;
  return 0;
}

static uint64
linux_unlinkat_impl(const char *input, int flags)
{
  char path[MAXPATH];
  int dirfd;
  argint(0, &dirfd);
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  int rc = linux_resolve_mutation(dirfd, input, path, -1, &cred);
  if (rc) return rc;
  int dot = linux_final_dot(input);
  if (dot) return !(flags & 0x200) ? -21 : dot == 1 ? -22 : -39;
  if (!strncmp(path, "/", 2)) return -16;
  if(linux_mount_protected(path))return -16;
  if(linux_virtual_path(path))return -30;
  if (!linux_mutation_privileged(&cred)) {
    struct linux_stat victim, parent;
    rc = linux_mutation_stat(path, &victim, 0);
    if (!rc) rc = linux_check_delete(path, &victim, &parent, &cred);
    if (rc) return rc;
  }
  int rw=ext4_rw_unlink(path,!!(flags&0x200));if(rw!=1)return rw;
  int fat=linux_fat_unlink(path,!!(flags&0x200));if(fat!=1)return fat;
  struct ext4_ro_volume volume;
  struct ext4_ro_inode inode;
  int e = linux_ext4_open(path, &volume, &inode);
  if (!e) return -30; // no whiteout: deleting an upper shadow would reveal lower
  if (e != EXT4_RO_NOT_FOUND && e != EXT4_RO_NOT_DIR) return linux_metadata_error(e);
  if (!linux_overlay_compatible(path)) return -36;
  rc = unlink_path(path, flags);
  return rc == -1 ? -2 : rc;
}

static struct inode *
create_mode(char *path, short type, short major, short minor,
            uint mode, const struct linux_dac_cred *owner, int inherit_group,
            int exclusive, int *error)
{
  struct inode *ip, *dp;
  char name[DIRSIZ];

  *error = -2;
  if ((dp = nameiparent(path, name)) == 0)
    return 0;

  ilock(dp);

  if (dp->nlink == 0) {
    iunlockput(dp);
    return 0;
  }

  // a new directory's ".." would push dp->nlink past its maximum
  if (type == T_DIR && dp->nlink >= NLINK_MAX) {
    iunlockput(dp);
    return 0;
  }

  if ((ip = dirlookup(dp, name, 0)) != 0) {
    iunlockput(dp);
    ilock(ip);
    *error = -17;
    if (!exclusive && type == T_FILE &&
        (ip->type == T_FILE || (ip->type == T_DEVICE || ip->type == T_BLOCK)))
      return ip;
    iunlockput(ip);
    return 0;
  }

  *error = linux_dac_permission(owner, dp->uid, dp->gid, 0040000 | dp->mode,
                                LINUX_DAC_WRITE | LINUX_DAC_EXEC);
  if (*error) {
    iunlockput(dp);
    return 0;
  }
  *error = -28;
  if ((ip = ialloc(dp->dev, type)) == 0) {
    iunlockput(dp);
    return 0;
  }

  ilock(ip);
  ip->major = major;
  ip->minor = minor;
  ip->nlink = 1;
  ip->mode = mode & 07777;
  ip->uid = owner->uid;
  ip->gid = owner->gid;
  if (inherit_group && (dp->mode & 02000)) {
    ip->gid = dp->gid;
    if (type == T_DIR) ip->mode |= 02000;
  }
  iupdate(ip);

  if (type == T_DIR) { // Create . and .. entries.
    // No ip->nlink++ for ".": avoid cyclic ref count.
    if (dirlink(ip, ".", ip->inum) < 0 || dirlink(ip, "..", dp->inum) < 0)
      goto fail;
  }

  if (dirlink(dp, name, ip->inum) < 0)
    goto fail;

  if (type == T_DIR) {
    // now that success is guaranteed:
    dp->nlink++; // for ".."
    iupdate(dp);
  }

  iunlockput(dp);

  return ip;

fail:
  // something went wrong. de-allocate ip.
  ip->nlink = 0;
  iupdate(ip);
  iunlockput(ip);
  iunlockput(dp);
  return 0;
}

static struct inode *
create(char *path, short type, short major, short minor)
{
  int error;
  struct linux_dac_cred owner = linux_fs_dac_cred(myproc());
  return create_mode(path, type, major, minor, 0777, &owner, 1, 0, &error);
}

static struct inode *
create_linux(char *path, short type, uint mode, int exclusive, int *error)
{
  if (type != T_DIR && path[strlen(path)-1] == '/') {
    *error = -2;
    return 0;
  }
  struct linux_dac_cred owner = linux_fs_dac_cred(myproc());
  return create_mode(path, type, 0, 0, mode, &owner, 1, exclusive, error);
}

uint64
sys_linux_umask(void)
{
  int mask;
  argint(0, &mask);
  struct fs_context *fs = myproc()->fs;
  acquire(&fs->lock);
  uint old = fs->umask;
  fs->umask = mask & 0777;
  release(&fs->lock);
  return old;
}

static uint
linux_creation_mode(uint mode)
{
  struct fs_context *fs = myproc()->fs;
  acquire(&fs->lock);
  uint permissions = mode & 07777 & ~fs->umask;
  release(&fs->lock);
  return permissions;
}

// Materialise directory ancestors in the writable xv6 overlay, after the
// corresponding directory was validated in the read-only image.
int
linux_overlay_dirs(char *path)
{
  char work[MAXPATH];
  safestrcpy(work, path, sizeof(work));
  for (char *s = work + 1;; s++) {
    if (*s != '/' && *s != 0) continue;
    char saved = *s;
    *s = 0;
    begin_op();
    struct inode *ip = namei(work);
    if (!ip) {
      end_op();
      struct ext4_ro_volume volume;
      struct ext4_ro_inode inode;
      if (linux_ext4_open(work, &volume, &inode) || (inode.mode & 0170000) != 0040000)
        return -1;
      // Preserve the lower directory's authorization when creating its shadow.
      struct linux_dac_cred owner = {
        .uid = inode.uid, .gid = inode.gid, .caps = LINUX_CAP_DAC_OVERRIDE,
      };
      int error;
      begin_op();
      ip = create_mode(work, T_DIR, 0, 0, inode.mode, &owner, 0, 0, &error);
      if (!ip) { end_op(); return -1; }
    } else {
      ilock(ip);
      if (ip->type != T_DIR) {
        iunlockput(ip);
        end_op();
        return -1;
      }
    }
    iunlockput(ip);
    end_op();
    *s = saved;
    if (!saved) break;
  }
  return 0;
}

// The parent has already been validated component by component by the resolver.
// Only materialise existing lower directories, never invent missing ancestors.
static int
linux_overlay_parent(char *path)
{
  char parent[MAXPATH];
  safestrcpy(parent, path, sizeof(parent));
  int n = strlen(parent);
  while (n > 1 && parent[n-1] == '/') parent[--n] = 0;
  while (n > 1 && parent[n-1] != '/') parent[--n] = 0;
  if (n > 1) parent[n-1] = 0;
  return linux_overlay_dirs(parent);
}

// The caller holds the namespace lock through socket publication.
int
linux_unix_socket_create(const char *input, struct file *pin)
{
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  char path[MAXPATH];
  int result = linux_resolve_mutation(LINUX_AT_FDCWD, input, path, -1, &cred);
  if (result) return result;
  result = linux_check_new_entry(path, &cred);
  if (result) return result;
  struct linux_stat parent;
  result = linux_mutation_parent(path, &parent, &cred);
  if (result) return result;

  uint mode = linux_creation_mode(0777);
  uint64 now;
  result = boot_realtime_ns(&now);
  if (result) return result;
  result = ext4_rw_create_node(path, mode | 0140000, 0);
  if (!result) {
    result = ext4_rw_open_path(path, LINUX_O_PATH, 0, pin);
    if (!result) {
      uint gid = parent.mode & 02000 ? parent.gid : cred.gid;
      result = ext4_rw_setattr(pin, -1, cred.uid, gid, now);
    }
    if (result) (void)ext4_rw_unlink(path, 0);
    return result;
  }
  if (result != 1) return result;

  struct linux_mount *mount;
  struct fat16_node node;
  result = linux_fat_lookup(path, &mount, &node);
  if (!result) { linux_mount_put(mount); return -17; }
  if (result != 1) return result == -2 ? -95 : result;
  if (!linux_overlay_compatible(path)) return -36;
  struct ext4_ro_volume volume;
  struct ext4_ro_inode lower;
  result = linux_ext4_open(path, &volume, &lower);
  if (!result) return -17;
  if (result != EXT4_RO_NOT_FOUND && result != EXT4_RO_NOT_DIR) return linux_metadata_error(result);
  if (linux_overlay_parent(path) < 0) return -28;

  begin_op();
  struct inode *ip = create_linux(path, T_SOCKET, mode, 1, &result);
  if (ip) {
    iunlock(ip);
    pin->type = FD_INODE;
    pin->ip = ip;
    result = 0;
  }
  end_op();
  return result;
}

// The caller owns the namespace lock. A native cwd consumes one reference
// inside the caller's transaction. A virtual cwd consumes its FAT mount pin.
static void
linux_install_cwd(const char *path, enum linux_cwd_backend backend,
                  struct inode *ip, struct linux_mount *mount,
                  uint64 fat_entry, uint ext4_ino, struct ext4_rw_mount *rw_mount)
{
  struct fs_context *fs = myproc()->fs;
  struct inode *old_cwd = 0;
  acquire(&fs->lock);
  if (ip) {
    old_cwd = fs->cwd;
    fs->cwd = ip;
  }
  struct linux_mount *old_mount = fs->cwd_mount;
  fs->cwd_mount = mount;
  fs->cwd_fat_entry = fat_entry;
  fs->cwd_ext4_ino = ext4_ino;
  fs->cwd_rw_mount = rw_mount;
  fs->linux_cwd_backend = backend;
  fs->linux_cwd_valid = path != 0;
  if (path) safestrcpy(fs->linux_cwd, path, MAXPATH);
  release(&fs->lock);
  if (old_cwd) iput(old_cwd);
  linux_mount_put(old_mount);
}

static uint64
linux_chdir_impl(void)
{
  char input[MAXPATH], path[MAXPATH];
  struct ext4_ro_volume volume;
  struct ext4_ro_inode inode;
  int rc = linux_argpath(0, input);
  if (rc) return rc;
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  rc = linux_resolve_at_dac(LINUX_AT_FDCWD, input, path, 1, 0, &cred);
  if (rc) return rc;
  if (linux_dac_search_cred(&cred)) {
    rc = linux_search_directory(path, &cred);
    if (rc) return rc;
  }
  struct file metadata;memset(&metadata,0,sizeof(metadata));
  int rw=ext4_rw_metadata(path,&metadata);
  if(rw!=1) {
    if(rw)return rw;
    if((metadata.rw_stat.mode&0170000)!=0040000){ext4_rw_put(&metadata);return -20;}
    linux_install_cwd(path, CWD_EXT4_RW, 0, 0, 0, metadata.rw_stat.ino, metadata.rw_mount);
    ext4_rw_put(&metadata);
    return 0;
  }
  struct linux_mount *mount=0;struct fat16_node node;
  int fat=linux_fat_lookup(path,&mount,&node);
  enum linux_cwd_backend backend = CWD_NATIVE;
  if(fat!=1) {
    if(fat)return fat;
    if(!(node.attr&FAT16_ATTR_DIRECTORY)){linux_mount_put(mount);return -20;}
    backend=CWD_FAT;
  } else if(linux_virtual_path(path)) {
    int kind,pid;rc=linux_proc_lookup(path,&kind,&pid);if(rc)return rc;
    if(!linux_proc_is_dir(kind))return -20;
    backend=CWD_PROC;
  }
  if(backend) {
    linux_install_cwd(path, backend, 0, mount, backend == CWD_FAT ? node.entry_offset : 0, 0, 0);
    return 0;
  }
  if (!linux_overlay_compatible(path)) {
    rc = linux_ext4_open(path, &volume, &inode);
    if (rc) return rc == EXT4_RO_NOT_FOUND ? -36 : linux_metadata_error(rc);
    if ((inode.mode & 0170000) != 0040000) return -20;
    linux_install_cwd(path, CWD_EXT4_RO, 0, 0, 0, 0, 0);
    return 0;
  }
  begin_op();
  struct inode *ip = namei(path);
  if (!ip) {
    end_op();
    rc = linux_ext4_open(path, &volume, &inode);
    if (rc || (inode.mode & 0170000) != 0040000) {
      return rc ? linux_metadata_error(rc) : -20;
    }
    if (linux_overlay_dirs(path) < 0) return -28;
    begin_op();
    if (!(ip = namei(path))) { end_op(); return -2; }
  }
  ilock(ip);
  if (ip->type != T_DIR) { iunlockput(ip); end_op(); return -20; }
  iunlock(ip);
  linux_install_cwd(path, CWD_NATIVE, ip, 0, 0, 0, 0);
  end_op();
  return 0;
}

static uint64
linux_mkdirat_impl(const char *input)
{
  char path[MAXPATH];
  int dirfd, mode, error;
  struct ext4_ro_volume volume;
  struct ext4_ro_inode inode;
  argint(0, &dirfd); argint(2, &mode);
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  int rc = linux_resolve_mutation(dirfd, input, path, 0, &cred);
  if (!rc) rc = linux_check_new_entry(path, &cred);
  if (rc) return rc;
  mode = linux_creation_mode(mode & 01777);
  int rw=ext4_rw_mkdir(path,mode);if(rw!=1)return rw;
  struct linux_mount *mount;struct fat16_node node;
  int fat=linux_fat_create(path,1,1,&mount,&node);
  if(fat!=1){if(!fat)linux_mount_put(mount);return fat;}
  if (!linux_overlay_compatible(path)) return -36;
  if(linux_virtual_path(path))return -30;
  int lower = linux_ext4_open(path, &volume, &inode);
  if (!lower) return -17;
  if (lower != EXT4_RO_NOT_FOUND && lower != EXT4_RO_NOT_DIR)
    return linux_metadata_error(lower);
  if (linux_overlay_parent(path) < 0) return -28;
  begin_op();
  struct inode *ip = create_linux(path, T_DIR, mode, 1, &error);
  if (!ip) { end_op(); return error; }
  iunlockput(ip);
  end_op();
  return 0;
}

static int
linux_mknodat_impl(void)
{
  char input[MAXPATH], path[MAXPATH];
  int dirfd, mode, dev;
  argint(0, &dirfd);
  argint(2, &mode);
  argint(3, &dev);
  int type = mode & 0170000;
  switch (type) {
  case 0: case 0100000: case 0010000: case 0020000: case 0060000: case 0140000:
    break;
  case 0040000:
    return -1;
  default:
    return -22;
  }
  int rc = linux_argpath(1, input);
  if (rc) return rc;
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  rc = linux_resolve_mutation(dirfd, input, path, -1, &cred);
  if (rc) return rc;
  uint length = strlen(path);
  if (length > 1 && path[length - 1] == '/') return -2;
  if (linux_virtual_path(path)) return -30;
  rc = linux_check_new_entry(path, &cred);
  if (rc) return rc;
  // Linux reserves CAP_MKNOD for block and character devices except whiteout.
  if ((type == 0060000 || (type == 0020000 && dev)) && !(cred.caps & LINUX_CAP_MKNOD)) {
    if (cred.caps & LINUX_CAP_DAC_OVERRIDE) {
      struct linux_stat existing;
      rc = linux_mutation_stat(path, &existing, 0);
      if (rc != -2) return rc ? rc : -17;
    }
    return -1;
  }

  int fifo = type == 0010000;
  mode = linux_creation_mode(mode);
  rc = ext4_rw_create_node(path, mode | type, dev);
  if (rc != 1) return rc;
  if (type == 0020000 || type == 0060000 || type == 0140000) return -95;

  struct linux_mount *mount;
  struct fat16_node node;
  if (fifo) {
    rc = linux_fat_lookup(path, &mount, &node);
    if (!rc) { linux_mount_put(mount); return -17; }
    if (rc != 1) return rc == -2 ? -95 : rc;
  } else {
    rc = linux_fat_create(path, 0, 1, &mount, &node);
    if (!rc) { linux_mount_put(mount); return 0; }
    if (rc != 1) return rc;
  }
  if (!linux_overlay_compatible(path)) return -36;
  struct ext4_ro_volume volume;
  struct ext4_ro_inode inode;
  rc = linux_ext4_open(path, &volume, &inode);
  if (!rc) return -17;
  if (rc != EXT4_RO_NOT_FOUND && rc != EXT4_RO_NOT_DIR) return linux_metadata_error(rc);
  if (linux_overlay_parent(path) < 0) return -28;
  begin_op();
  struct inode *ip = create_linux(path, fifo ? T_FIFO : T_FILE, mode, 1, &rc);
  if (ip) { iunlockput(ip); rc = 0; }
  end_op();
  return rc;
}

uint64
sys_linux_getcwd(void)
{
  uint64 addr, size;
  argaddr(0, &addr); argaddr(1, &size);
  struct proc *p = myproc();
  char path[MAXPATH];
  linux_namespace_lock();
  acquire(&p->fs->lock);
  struct inode *cwd=idup(p->fs->cwd);
  int backend=p->fs->linux_cwd_backend;
  safestrcpy(path, p->fs->linux_cwd, sizeof(path));
  int representable = p->fs->linux_cwd_valid;
  int removed=backend==3 && !p->fs->cwd_ext4_ino;
  release(&p->fs->lock);
  if(!backend){ilock(cwd);removed=!cwd->nlink;iunlock(cwd);}
  begin_op(); iput(cwd); end_op();
  linux_namespace_unlock();
  if (removed) return -2;
  if (!representable) return -36;
  uint len = strlen(path) + 1;
  if (size < len) return -34;
  if (copyout(p->mm->root, p->mm->sz, addr, path, len) < 0) return -14;
  return len;
}

#define LINUX_OPEN_STATUS_FLAGS (LINUX_O_APPEND | LINUX_O_NONBLOCK | LINUX_O_LARGEFILE | \
                                 LINUX_O_NOATIME | LINUX_O_SYNC)

// Returns NOFILE only when outside the mounted FAT namespace.
static long
linux_fat_open_path(char *path, int flags, const struct linux_dac_cred *cred)
{
  struct linux_mount *mount=0;struct fat16_node node;
  int rc=linux_fat_lookup(path,&mount,&node);
  int mode=flags&3,create=flags&0x40,exclusive=create&&(flags&0x80);
  int created = rc == -2 && create;
  if(rc==-2 && create) {
    if(path[strlen(path)-1]=='/')return -2;
    rc = linux_check_create_parent(path, cred);
    if (rc) return rc;
    rc=linux_fat_create(path,0,exclusive,&mount,&node);
  } else if(!rc && exclusive) {linux_mount_put(mount);return -17;}
  if(rc)return rc==1?NOFILE:rc;
  if(node.attr&FAT16_ATTR_DIRECTORY) {
    if(mode||create){linux_mount_put(mount);return -21;}
  } else if(flags&0x10000){linux_mount_put(mount);return -20;}
  linux_mount_lock(mount);
  if(mode && !linux_mount_volume(mount)->io.write)rc=-30;
  if (!rc && !created) {
    rc = linux_dac_open(cred, 0, linux_mount_gid(mount), linux_fat_mode(&node), flags);
  }
  if(!rc && (flags&0x200))rc=fat16_truncate(linux_mount_volume(mount),&node,0);
  linux_mount_unlock(mount);
  if(rc){linux_mount_put(mount);return rc;}
  struct file *f=filealloc();if(!f){linux_mount_put(mount);return -23;}
  f->mount=mount;f->fat_node=node;f->type=FD_FAT;
  f->readable=mode!=1;f->writable=mode!=0;
  f->status_flags = mode | (flags & (LINUX_OPEN_STATUS_FLAGS | 0x10000));
  safestrcpy(f->linux_path,path,MAXPATH);
  int fd=fdalloc_from(f,0,!!(flags&LINUX_O_CLOEXEC));
  if(fd<0){fileclose(f);return -24;}
  return fd;
}

#define LINUX_OPENAT_FLAGS (0x302c3 | LINUX_O_CLOEXEC | LINUX_OPEN_STATUS_FLAGS | LINUX_O_DIRECT)

static uint64
linux_open_pathfd(int dirfd, const char *input, int flags, uint resolve,
                  const struct linux_dac_cred *cred)
{
  const int directory = 0x10000, nofollow = 0x20000;
  char path[MAXPATH];
  struct linux_proc_fd_ref fdref;
  int rc = linux_resolve_at_fdref(dirfd, input, path, !(flags & nofollow),
                                  resolve, cred, &fdref);
  if (rc) return rc;
  struct file *f = filealloc();
  if (!f) {
    if (fdref.file) fileclose(fdref.file);
    return -23;
  }
  rc = fdref.file ? 1 : ext4_rw_open_path(path, flags, 0, f);
  if (rc == 1) {
    struct file metadata = {0};
    if (fdref.file) {
      linux_proc_fd_metadata(&metadata, &fdref, !(flags & nofollow));
      fileclose(fdref.file);
      rc = 0;
    } else {
      rc = linux_metadata_at(LINUX_AT_FDCWD, path,
                             (flags & nofollow) ? LINUX_AT_SYMLINK_NOFOLLOW : 0,
                             &metadata);
    }
    if (rc) goto fail;
    // Transfer the metadata handle's backing reference into the new OFD.
    f->type = metadata.type;
    f->ip = metadata.ip;
    f->ext4_volume = metadata.ext4_volume;
    f->ext4_inode = metadata.ext4_inode;
    f->fat_node = metadata.fat_node;
    f->mount = metadata.mount;
    f->rw_handle = metadata.rw_handle;
    f->rw_mount = metadata.rw_mount;
    f->rw_stat = metadata.rw_stat;
    f->memfd = metadata.memfd;
    f->special_kind = metadata.special_kind;
    f->special_pid = metadata.special_pid;
    f->special_size = metadata.special_size;
    f->proc_link_fd = metadata.proc_link_fd;
    f->proc_link_mode = metadata.proc_link_mode;
    if (flags & directory) {
      struct linux_stat stat;
      rc = linux_file_stat(f, &stat, 0);
      if (!rc && (stat.mode & 0170000) != 0040000) rc = -20;
    }
  }
  if (rc) goto fail;
  if (f->type != FD_MEMFD)
    safestrcpy(f->linux_path, path, sizeof(f->linux_path));
  f->status_flags = LINUX_O_PATH | (flags & (directory | nofollow));
  f->path_only = 1;
  int fd = fdalloc_from(f, 0, !!(flags & LINUX_O_CLOEXEC));
  if (fd >= 0) return fd;
  rc = -24;
fail:
  fileclose(f);
  return rc;
}

// Without OPEN_TREE_CLONE, Linux returns an O_PATH reference to the
// existing object. This VFS has no automounts or detached bind mounts.
uint64
sys_linux_open_tree(void)
{
  enum { CLONE = 1, NO_AUTOMOUNT = 0x800, RECURSIVE = 0x8000, NOFOLLOW = 0x20000 };
  int dirfd, flags;
  argint(0, &dirfd);
  argint(2, &flags);
  if ((flags & ~(CLONE | NO_AUTOMOUNT | RECURSIVE | LINUX_AT_EMPTY_PATH |
                 LINUX_AT_SYMLINK_NOFOLLOW | LINUX_O_CLOEXEC)) ||
      ((flags & RECURSIVE) && !(flags & CLONE)))
    return -22;
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  if ((flags & CLONE) && !(cred.caps & LINUX_CAP_SYS_ADMIN)) return -1;

  struct linux_path_input path;
  int error = linux_copy_path(1, &path, flags & LINUX_AT_EMPTY_PATH);
  if (error) return error;
  if (flags & CLONE) {
    // Resolve the supplied directory reference before rejecting the remaining
    // detached bind operation. This preserves lookup errors and permissions.
    struct file metadata = {0};
    int lookup = flags & (LINUX_AT_EMPTY_PATH | LINUX_AT_SYMLINK_NOFOLLOW);
    error = linux_metadata_at_user(dirfd, path.name, lookup, &metadata);
    if (!error) linux_metadata_put(&metadata);
    linux_free_path(&path);
    return error ? error : -95;
  }
  if (!path.name[0] && dirfd != LINUX_AT_FDCWD) {
    // An empty-path reopen needs a new description pinned to the same
    // object even after unlink. A pathname replay would target the wrong inode.
    struct file *source = proc_fdget_any(myproc(), dirfd);
    if (source) fileclose(source);
    linux_free_path(&path);
    return source ? -95 : -9;
  }
  int open_flags = LINUX_O_PATH | (flags & LINUX_O_CLOEXEC);
  if (flags & LINUX_AT_SYMLINK_NOFOLLOW) open_flags |= NOFOLLOW;
  linux_namespace_lock();
  error = linux_open_pathfd(dirfd, path.name[0] ? path.name : ".", open_flags,
                            0, path.name[0] ? &cred : 0);
  linux_namespace_unlock();
  linux_free_path(&path);
  return error;
}

enum linux_fscontext_kind { FS_CONTEXT_RECONFIGURE, FS_CONTEXT_EXT2, FS_CONTEXT_EXT4 };

// A reconfiguration context pins a filesystem root. A creation context
// holds the requested filesystem type and source. dup/fork share its changes.
struct linux_fscontext {
  struct file root;
  struct ext4_rw_mount *volume;
  char source[MAXPATH];
  int kind;
  int readonly; // -1 preserves the current setting.
  int failed;
};
_Static_assert(sizeof(struct linux_fscontext) <= PGSIZE, "filesystem context fits one page");

int
linux_fscontext_close(struct linux_fscontext *context)
{
  linux_metadata_put(&context->root);
  int rc = context->volume ? ext4_rw_context_put(context->volume) : 0;
  kfree(context);
  return rc;
}

static int
linux_fscontext_fd(struct linux_fscontext *context, int cloexec)
{
  struct file *file = filealloc();
  if (!file) { linux_fscontext_close(context); return -23; }
  file->type = FD_FSCONTEXT;
  file->fscontext = context;
  file->readable = file->writable = 1;
  file->status_flags = 2;
  int fd = fdalloc_from(file, 0, cloexec);
  if (fd < 0) fileclose(file);
  return fd < 0 ? -24 : fd;
}

uint64
sys_linux_fsopen(void)
{
  char type[16];
  int flags, kind;
  uint64 address;
  argaddr(0, &address);
  argint(1, &flags);
  if (flags & ~1) return -22; // FSOPEN_CLOEXEC
  if (!(myproc()->caps.effective & LINUX_CAP_SYS_ADMIN)) return -1;
  int rc = copy_user_string(address, type, sizeof(type), -36);
  if (rc) return rc;
  if (!strncmp(type, "ext2", sizeof("ext2"))) kind = FS_CONTEXT_EXT2;
  else if (!strncmp(type, "ext4", sizeof("ext4"))) kind = FS_CONTEXT_EXT4;
  else return -19;
  struct linux_fscontext *context = kalloc();
  if (!context) return -12;
  memset(context, 0, sizeof(*context));
  context->kind = kind;
  context->readonly = -1;
  return linux_fscontext_fd(context, flags & 1);
}

uint64
sys_linux_fspick(void)
{
  int dirfd, flags;
  argint(0, &dirfd);
  argint(2, &flags);
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  if (!(cred.caps & LINUX_CAP_SYS_ADMIN)) return -1;
  if (flags & ~15) return -22;
  struct linux_path_input path;
  int rc = linux_copy_path(1, &path, flags & 8);
  if (rc) return rc;
  struct linux_fscontext *context = kalloc();
  if (!context) { linux_free_path(&path); return -12; }
  memset(context, 0, sizeof(*context));
  context->readonly = -1;
  int lookup = ((flags & 2) ? LINUX_AT_SYMLINK_NOFOLLOW : 0) |
               ((flags & 8) ? LINUX_AT_EMPTY_PATH : 0);
  linux_namespace_lock();
  rc = linux_metadata_at_dac(dirfd, path.name, lookup, &context->root, &cred);
  linux_free_path(&path);
  if (rc) {
    linux_namespace_unlock();
    kfree(context);
    return rc;
  }
  struct file *root = &context->root;
  if (root->type == FD_EXT4_RW) {
    rc = ext4_rw_pick_root(root, &context->volume);
    linux_metadata_put(root);
    root->type = FD_NONE;
  } else if (root->type == FD_INODE) rc = root->ip->inum == ROOTINO ? 0 : -22;
  else rc = -95;
  linux_namespace_unlock();
  if (rc) { linux_fscontext_close(context); return rc; }
  return linux_fscontext_fd(context, flags & 1);
}

// The namespace lock serializes parameter changes across duplicated handles
// and orders their commit against mount/umount and traditional remount.
static int
linux_fscontext_command(struct linux_fscontext *context, int cmd, const char *name,
                        const char *setting)
{
  if (context->failed) return -16;
  if (cmd == 6 || cmd == 8) {
    if (context->kind == FS_CONTEXT_RECONFIGURE || context->volume) return -16;
    if (!(myproc()->caps.effective & LINUX_CAP_SYS_ADMIN)) return -1;
    int rc = context->source[0] ?
      ext4_rw_create_context(context->source, context->kind == FS_CONTEXT_EXT2,
                             context->readonly == 1, &context->volume) : -22;
    if (rc) context->failed = 1;
    return rc;
  }
  if (cmd == 7) { // FSCONFIG_CMD_RECONFIGURE
    if (context->kind != FS_CONTEXT_RECONFIGURE) return -16;
    if (!(myproc()->caps.effective & LINUX_CAP_SYS_ADMIN)) return -1;
    int rc = 0;
    if (context->volume && context->readonly >= 0)
      rc = ext4_rw_reconfigure(context->volume, context->readonly);
    else if (!context->volume && context->readonly == 1)
      rc = -95;
    if (rc) context->failed = 1;
    else context->readonly = -1;
    return rc;
  }
  if (context->kind != FS_CONTEXT_RECONFIGURE && context->volume) return -16;
  if (cmd != 0 && cmd != 1) return -95;
  if (cmd == 0) {
    if (!strncmp(name, "ro", 3)) context->readonly = 1;
    else if (!strncmp(name, "rw", 3)) context->readonly = 0;
    else return -22;
    return 0;
  }
  if (context->kind != FS_CONTEXT_RECONFIGURE && !strncmp(name, "source", 7)) {
    if (!setting[0] || context->source[0]) return -22;
    safestrcpy(context->source, setting, sizeof(context->source));
    return 0;
  }
  // These backends always use the default asynchronous superblock mode.
  if (!strncmp(name, "sync", 5) && !strncmp(setting, "false", 6)) return 0;
  return -22;
}

uint64
sys_linux_fsconfig(void)
{
  int fd, cmd, aux; uint64 key, value;
  argint(0, &fd); argint(1, &cmd); argaddr(2, &key); argaddr(3, &value); argint(4, &aux);
  if (fd < 0) return -22;
  struct file *file = proc_fdget(myproc(), fd);
  if (!file) return -9;
  int rc = -22;
  if (file->type == FD_FSCONTEXT) {
    char name[MAXPATH], setting[MAXPATH];
    if (cmd == 0 || cmd == 1) {
      if (key && !aux && (cmd == 0 ? !value : !!value)) {
        rc = copy_user_string(key, name, sizeof(name), -36);
        if (!rc && cmd == 1) rc = copy_user_string(value, setting, sizeof(setting), -36);
      }
    } else if (cmd == 2) { // FSCONFIG_SET_BINARY
      if (key && value && aux > 0 && aux <= 1048576) rc = -95;
    } else if (cmd == 3 || cmd == 4) { // FSCONFIG_SET_PATH[_EMPTY]
      if (key && value && (aux >= 0 || aux == LINUX_AT_FDCWD)) rc = -95;
    } else if (cmd == 5) { // FSCONFIG_SET_FD
      if (key && !value && aux >= 0) rc = -95;
    } else if (cmd == 6 || cmd == 7 || cmd == 8) {
      if (!key && !value && !aux) rc = 0;
    } else rc = -95;
    if (!rc) {
      linux_namespace_lock();
      rc = linux_fscontext_command(file->fscontext, cmd, name, setting);
      linux_namespace_unlock();
    }
  }
  fileclose(file);
  return rc;
}

uint64
sys_linux_fsmount(void)
{
  enum { ATTR_RDONLY = 1, ATTR_NODEV = 4, ATTR_ATIME = 0x70, ATTR_STRICTATIME = 0x20,
         ATTR_NOSYMFOLLOW = 0x200000 };
  int fd, flags, attributes;
  argint(0, &fd);
  argint(1, &flags);
  argint(2, &attributes);
  if (!(myproc()->caps.effective & LINUX_CAP_SYS_ADMIN)) return -1;
  if ((flags & ~1U) || (attributes & ~(0xffU | ATTR_NOSYMFOLLOW)) ||
      (attributes & ATTR_ATIME) > ATTR_STRICTATIME)
    return -22;
  struct file *fsfd = proc_fdget(myproc(), fd);
  if (!fsfd) return -9;

  struct files_context *files = myproc()->files;
  int rc = -22;
  int newfd = -1;
  struct file *mountfd = 0;
  if (fsfd->type != FD_FSCONTEXT) goto done;
  linux_namespace_lock();
  struct linux_fscontext *context = fsfd->fscontext;
  if (!context->volume) goto unlock;
  if (context->failed || context->kind == FS_CONTEXT_RECONFIGURE) { rc = -16; goto unlock; }
  if (attributes & ~(ATTR_RDONLY | ATTR_NODEV)) { rc = -95; goto unlock; }
  newfd = fdreserve_one(files);
  if (newfd < 0) { rc = -24; goto unlock; }
  mountfd = filealloc();
  if (!mountfd) { rc = -23; goto unlock; }
  rc = ext4_rw_stage_mount(context->volume, attributes & ATTR_RDONLY, attributes & ATTR_NODEV);
  if (!rc) {
    mountfd->type = FD_MOUNT;
    mountfd->mount_object = context->volume;
    mountfd->path_only = 1;
    mountfd->status_flags = LINUX_O_PATH;
    context->kind = FS_CONTEXT_RECONFIGURE;
    context->readonly = -1;
  }
unlock:
  linux_namespace_unlock();
  if (newfd >= 0) fdfinish_reserved(files, newfd, rc ? 0 : mountfd, flags & 1);
  if (rc && mountfd) fileclose(mountfd);
done:
  fileclose(fsfd);
  return rc ? rc : newfd;
}

uint64
sys_linux_move_mount(void)
{
  enum { FROM_EMPTY = 4, TO_SYMLINKS = 0x10, TO_EMPTY = 0x40, PATH_FLAGS = 0x77,
         SET_GROUP = 0x100, BENEATH = 0x200 };
  int fromfd, tofd, flags;
  argint(0, &fromfd);
  argint(2, &tofd);
  argint(4, &flags);
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  if (!(cred.caps & LINUX_CAP_SYS_ADMIN)) return -1;
  if ((flags & ~(PATH_FLAGS | SET_GROUP | BENEATH)) ||
      (flags & (SET_GROUP | BENEATH)) == (SET_GROUP | BENEATH))
    return -22;
  if (flags & (SET_GROUP | BENEATH)) return -95;

  struct linux_path_input from, to;
  int rc = linux_copy_path(1, &from, flags & FROM_EMPTY);
  if (rc) return rc;
  struct file *mountfd = 0;
  if (from.name[0] == '/' || fromfd == LINUX_AT_FDCWD) { rc = -95; goto free_from; }
  mountfd = proc_fdget_any(myproc(), fromfd);
  if (!mountfd) { rc = -9; goto free_from; }
  if (mountfd->type != FD_MOUNT) { rc = -95; goto free_from; }
  if (from.name[0]) {
    rc = ext4_rw_mount_member(mountfd->mount_object, from.name);
    if (!rc) rc = -22;
    goto free_from;
  }
  rc = linux_copy_path(3, &to, flags & TO_EMPTY);
  if (rc) goto free_from;
  char path[MAXPATH];
  linux_namespace_lock();
  rc = linux_resolve_at_dac(tofd, to.name[0] ? to.name : ".", path,
                            !!(flags & TO_SYMLINKS), 0, &cred);
  if (!rc) rc = ext4_rw_attach_mount(mountfd->mount_object, path);
  linux_namespace_unlock();
  linux_free_path(&to);
free_from:
  if (mountfd) fileclose(mountfd);
  linux_free_path(&from);
  return rc;
}

static int
linux_open_file_permission(struct file *f, const struct linux_dac_cred *cred, uint flags)
{
  if (linux_own_proc_fd_directory(f)) return 0;
  if ((cred->caps & LINUX_CAP_DAC_OVERRIDE) &&
      (!(flags & LINUX_O_NOATIME) || (cred->caps & LINUX_CAP_FOWNER))) return 0;
  struct linux_stat st;
  int rc = linux_file_stat(f, &st, 0);
  return rc ? rc : linux_dac_open(cred, st.uid, st.gid, st.mode, flags);
}

static int
linux_open_proc_fd(struct file *source, int flags, const struct linux_dac_cred *cred)
{
  const int create = 0x40, exclusive = 0x80, truncate = 0x200;
  const int directory = 0x10000, nofollow = 0x20000;
  if (flags & directory) return (flags & create) ? -22 : -20;
  if ((flags & (create | exclusive)) == (create | exclusive)) return -17;
  if (flags & nofollow) return -40;

  struct files_context *files = myproc()->files;
  int fd = fdreserve_one(files);
  if (fd < 0) return -24;
  struct file *f = filealloc();
  int rc = -23;
  if (f) {
    linux_memfd_get(source->memfd);
    f->memfd = source->memfd;
    f->type = FD_MEMFD;
    int mode = flags & 3;
    f->readable = mode != 1;
    f->writable = mode != 0;
    f->status_flags = mode | (flags & (LINUX_O_APPEND | LINUX_O_NONBLOCK | LINUX_O_LARGEFILE | LINUX_O_NOATIME));
    rc = linux_open_file_permission(f, cred, flags);
    if (!rc && (flags & truncate)) rc = linux_memfd_truncate(f->memfd, 0);
    if (rc) fileclose(f);
  }
  fdfinish_reserved(files, fd, rc ? 0 : f, !!(flags & LINUX_O_CLOEXEC));
  return rc ? rc : fd;
}

static uint64
linux_openat_impl(int dirfd, int flags, int permissions, uint resolve,
                  struct file **fifo, int *fifo_fd)
{
  char input[MAXPATH], path[MAXPATH];
  struct file *f;
  struct inode *ip;
  struct ext4_ro_volume volume;
  struct ext4_ro_inode inode;
  int path_error = linux_argpath(1, input);
  if (path_error) return path_error;
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  if (flags & LINUX_O_PATH) return linux_open_pathfd(dirfd, input, flags, resolve, &cred);
  if ((flags & ~LINUX_OPENAT_FLAGS) ||
      (flags & 3) == 3) return -22;
  // The full-sync bit also implies data integrity, even for raw open flags.
  if (flags & LINUX_O_SYNC) flags |= LINUX_O_DSYNC;
  int mode = flags & 3, create_flag = flags & 0x40;
  int exclusive = create_flag && (flags & 0x80), trunc = flags & 0x200;
  if (create_flag)
    permissions = linux_creation_mode(permissions);
  if (trunc && !mode) return -22;
  struct linux_proc_fd_ref fdref;
  int rc = linux_resolve_at_fdref(dirfd, input, path,
                                 !(exclusive || (flags & 0x20000)), resolve, &cred, &fdref);
  if (rc) return rc;
  if (fdref.file) {
    rc = flags & LINUX_O_DIRECT ? -22 : linux_open_proc_fd(fdref.file, flags, &cred);
    fileclose(fdref.file);
    return rc;
  }
  if (linux_virtual_path(path)) {
    int kind,pid;
    rc = linux_proc_lookup(path,&kind,&pid);
    if (rc) return rc;
    if (exclusive) return -17;
    if (flags & LINUX_O_DIRECT) return -22;
    if (linux_proc_namespace(kind) && (flags & 0x20000)) return -40;
    if (kind == PROC_EXE || kind == PROC_SELF) {
      if (flags & 0x20000) return -40; // O_NOFOLLOW rejects the link itself.
      if (kind != PROC_EXE) return -20; // SELF normally resolved to its PID dir.
      if (flags & 0x10000) return -20;
      if (mode || trunc) return -26; // Executed object is read-only text.
      f=filealloc();if(!f)return -23;
      rc=linux_proc_exe_copy(f,pid);
      if (!rc) rc = linux_open_file_permission(f, &cred, flags);
      if(rc){fileclose(f);return rc;}
      f->status_flags = flags & (LINUX_OPEN_STATUS_FLAGS & ~LINUX_O_APPEND);
      int fd=fdalloc_from(f,0,!!(flags&LINUX_O_CLOEXEC));
      if(fd<0){fileclose(f);return -24;}
      return fd;
    }
    if ((mode || trunc) && !linux_proc_writable(kind)) return -30;
    if ((flags&0x10000) && !linux_proc_is_dir(kind)) return -20;
    f=filealloc();if(!f)return -23;
    rc=linux_proc_open(f,kind,pid);
    if (!rc) rc = linux_open_file_permission(f, &cred, flags);
    if(rc){fileclose(f);return rc;}
    f->readable=mode!=1;f->writable=mode!=0;
    uint status = LINUX_OPEN_STATUS_FLAGS | 0x10000;
    if (!linux_proc_writable(kind)) status &= ~LINUX_O_APPEND;
    f->status_flags = mode | (flags & status);
    safestrcpy(f->linux_path,path,MAXPATH);
    int fd=fdalloc_from(f,0,!!(flags&LINUX_O_CLOEXEC));
    if(fd<0){fileclose(f);return -24;}
    return fd;
  }
  if (ext4_rw_covered(path)) {
    struct files_context *files = myproc()->files;
    // Reserve before final DAC checks or an open with filesystem side effects.
    int fd = fdreserve_one(files);
    if (fd < 0) return -24;

    // The namespace lock keeps an absent final entry stable while the
    // directory permission lookup runs outside the mount lock.
    if (create_flag && !(cred.caps & LINUX_CAP_DAC_OVERRIDE)) {
      struct linux_stat existing;
      rc = fdref.ext4_missing ? -2 : linux_mutation_stat(path, &existing, 0);
      if (rc == -2) rc = linux_check_create_parent(path, &cred);
      if (rc) {
        fdfinish_reserved(files, fd, 0, 0);
        return rc;
      }
    }

    f = filealloc();
    rc = f ? ext4_rw_open_resolved(path, flags, permissions, f, &cred, fdref.ext4_missing) : -23;
    if (!rc) {
      f->status_flags = mode | (flags & (LINUX_OPEN_STATUS_FLAGS | LINUX_O_DIRECT | 0x10000));
      if ((f->rw_stat.mode & 0170000) == 0010000) {
        *fifo = f;
        *fifo_fd = fd;
        return 0;
      }
      fdfinish_reserved(files, fd, f, !!(flags & LINUX_O_CLOEXEC));
      return fd;
    }
    fdfinish_reserved(files, fd, 0, 0);
    if (f) fileclose(f);
    if (rc != 1) return rc;
  }
  if (flags & LINUX_O_DIRECT) return -22;
  long fat=linux_fat_open_path(path,flags,&cred);
  if(fat!=NOFILE)return fat;
  int overlay_ok = linux_overlay_compatible(path);
  begin_op();
  ip = overlay_ok ? namei(path) : 0;
  int ext_rc = ip ? EXT4_RO_NOT_FOUND : linux_ext4_open(path, &volume, &inode);
  if (!ip && ext_rc && ext_rc != EXT4_RO_NOT_FOUND && ext_rc != EXT4_RO_NOT_DIR) {
    end_op(); return linux_metadata_error(ext_rc);
  }
  if (exclusive && (ip || !ext_rc)) {
    if (ip) iput(ip);
    end_op(); return -17;
  }
  // A lower object must pass permission checks before materialising any
  // directory or truncation shadow in the native filesystem.
  if (!ip && !ext_rc) {
    rc = linux_dac_open(&cred, inode.uid, inode.gid, inode.mode, flags);
    if (rc) { end_op(); return rc; }
  }
  if (!ip && !ext_rc && (inode.mode & 0170000) == 0040000 && !mode && overlay_ok) {
    end_op();
    if (linux_overlay_dirs(path) < 0) return -28;
    begin_op();
    if (!(ip = namei(path))) { end_op(); return -2; }
  }
  if (!ip && !ext_rc && mode && !trunc) { end_op(); return -30; }
  int created = 0;
  if (!ip && (ext_rc || (mode && trunc))) {
    if (!create_flag && ext_rc) { end_op(); return linux_metadata_error(ext_rc); }
    if (!overlay_ok) { end_op(); return -36; }
    end_op();
    if (ext_rc) {
      rc = linux_check_create_parent(path, &cred);
      if (rc) return rc;
    }
    if (linux_overlay_parent(path) < 0) return -28;
    begin_op();
    int error;
    // A writable truncation shadow represents an existing lower file.
    ip = create_linux(path, T_FILE, ext_rc ? permissions : inode.mode, exclusive, &error);
    if (!ip) { end_op(); return error; }
    created = ext_rc != 0;
    if (!ext_rc) {
      ip->uid = inode.uid;
      ip->gid = inode.gid;
      iupdate(ip);
    }
  } else if (ip) ilock(ip);
  if ((ip && ip->type == T_SYMLINK) ||
      (!ip && (inode.mode & 0170000) == 0120000)) {
    if (ip) iunlockput(ip);
    end_op(); return -40;
  }
  if (ip && ip->type == T_DIR && mode) {
    iunlockput(ip); end_op(); return -21;
  }
  if (ip && ip->type == T_DIR && ext_rc != 0)
    ext_rc = linux_ext4_open(path, &volume, &inode);
  if ((ip && (flags & 0x10000) && ip->type != T_DIR) ||
      (!ip && (flags & 0x10000) && (inode.mode & 0170000) != 0040000)) {
    if (ip) iunlockput(ip);
    end_op(); return -20;
  }
  if (!ip && (inode.mode & 0170000) != 0100000 &&
      (inode.mode & 0170000) != 0040000) { end_op(); return -95; }
  if (!ip && inode.size > 0xffffffffULL) { end_op(); return -95; }
  if (ip && !created) {
    uint inode_mode = (ip->type == T_DIR ? 0040000U : 0100000U) | ip->mode;
    rc = linux_dac_open(&cred, ip->uid, ip->gid, inode_mode, flags);
    if (rc) { iunlockput(ip); end_op(); return rc; }
  }
  if (ip && ip->type == T_SOCKET) { iunlockput(ip); end_op(); return -6; }
  if (ip && (ip->type == T_DEVICE || ip->type == T_BLOCK) &&
      (ip->major < 0 || ip->major >= NDEV)) {
    iunlockput(ip); end_op(); return -19;
  }
  if (ip && (ip->type == T_DEVICE || ip->type == T_BLOCK)) {
    int error = ip->type==T_BLOCK ? linux_block_check(ip->minor,mode) : linux_device_check(ip->major,ip->minor,mode,flags);
    if (error) { iunlockput(ip); end_op(); return error; }
  }
  if (ip && trunc && ip->mmap_refs) { iunlockput(ip); end_op(); return -16; }
  if (!(f = filealloc())) {
    if (ip) iunlockput(ip);
    end_op(); return -23;
  }
  f->off = 0;
  safestrcpy(f->linux_path, path, sizeof(f->linux_path));
  f->readable = mode != 1;
  f->writable = mode != 0;
  f->status_flags = mode | (flags & (LINUX_OPEN_STATUS_FLAGS | 0x10000));
  if (ip && ip->type == T_DIR && !ext_rc && (inode.mode & 0170000) == 0040000) {
    f->ext4_dir_valid = 1;
    f->ext4_volume = volume;
    f->ext4_inode = inode;
  }
  if (ip) {
    f->ip = ip;
    if ((ip->type == T_DEVICE || ip->type == T_BLOCK)) { f->type = FD_DEVICE; f->major = ip->major; }
    else f->type = FD_INODE;
    if (trunc && ip->type == T_FILE) itrunc(ip);
    iunlock(ip);
  } else {
    f->type = FD_EXT4;
    f->ext4_volume = volume;
    f->ext4_inode = inode;
  }
  end_op();
  if (ip && ip->type == T_FIFO) {
    *fifo = f;
    return 0;
  }
  int fd = fdalloc_from(f, 0, !!(flags & LINUX_O_CLOEXEC));
  if (fd < 0) { fileclose(f); return -24; }
  return fd;
}

static void
prepare_path(int n)
{
  uint64 address;
  argaddr(n,&address);
  linux_mmap_prepare_user(myproc(),address,MAXPATH,1);
}

struct linux_xattr_read {
  uint64 name_address;
  uint64 value_address;
  uint capacity;
  int listing;
  char *buffer;
};

static void
linux_xattr_prepare(struct linux_xattr_read *read, int listing)
{
  uint64 requested;
  read->listing = listing;
  if (!listing) {
    argaddr(1, &read->name_address);
    linux_mmap_prepare_user(myproc(), read->name_address, 256, 1);
  }
  argaddr(listing ? 1 : 2, &read->value_address);
  argaddr(listing ? 2 : 3, &requested);
  // A value fits in one ext4 block. A list can include names stored in
  // both the inode and an external attribute block. Each on-disk entry
  // has room for its supported prefix and trailing NUL in the output.
  uint limit = listing ? 2 * PGSIZE : PGSIZE;
  read->capacity = requested > limit ? limit : requested;
  read->buffer = 0;
  linux_mmap_prepare_user(myproc(), read->value_address, read->capacity, 2);
}

static int
linux_xattr_permission(struct file *f, const char *name, uint access,
                       const struct linux_dac_cred *cred)
{
  if (!strncmp(name, "trusted.", 8) && !(cred->caps & LINUX_CAP_SYS_ADMIN))
    return access == LINUX_DAC_WRITE ? -1 : -61;
  if (!strncmp(name, "security.", 9) && access == LINUX_DAC_WRITE)
    return (cred->caps & LINUX_CAP_SYS_ADMIN) ? 0 : -1;
  if (strncmp(name, "user.", 5) ||
      linux_mutation_privileged(cred)) return 0;
  struct linux_stat st;
  int rc = linux_file_stat(f, &st, 0);
  if (rc) return rc;
  return linux_dac_user_xattr(cred, st.uid, st.gid, st.mode, access);
}

static int
linux_xattr_read_file(struct file *f, struct linux_xattr_read *read,
                      const struct linux_dac_cred *cred)
{
  char name[256];
  if (!read->listing) {
    int rc = copy_user_string(read->name_address, name, sizeof(name), -34);
    if (rc) return rc;
    if (!name[0]) return -34;
  }
  if (!f->rw_mount) return -95;
  if (!read->listing) {
    int rc = linux_xattr_permission(f, name, LINUX_DAC_READ, cred);
    if (rc) return rc;
  }
  if (read->capacity) {
    read->buffer = read->capacity > PGSIZE ? ext4_user_malloc(read->capacity) : kalloc();
    if (!read->buffer) return -12;
  }
  if (read->listing)
    return ext4_rw_list_xattr(f, read->buffer, read->capacity,
                              !!(cred->caps & LINUX_CAP_SYS_ADMIN));
  return ext4_rw_get_user_xattr(f, name, read->buffer, read->capacity);
}

static uint64
linux_xattr_finish(struct linux_xattr_read *read, int rc)
{
  if (read->buffer) {
    struct proc *p = myproc();
    if (rc > 0 && copyout(p->mm->root, p->mm->sz, read->value_address,
                          read->buffer, rc) < 0)
      rc = -14;
    if (read->capacity > PGSIZE)
      ext4_user_free(read->buffer);
    else
      kfree(read->buffer);
  }
  return rc;
}

static uint64
linux_getxattr_path(int flags, int listing)
{
  char path[MAXPATH];
  struct linux_xattr_read read;
  prepare_path(0);
  int rc = linux_argpath(0, path);
  if (rc) return rc;
  linux_xattr_prepare(&read, listing);
  struct file metadata;
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  // A resolved path metadata handle pins the mount. Hold its namespace
  // stable until the inode-backed query completes.
  linux_namespace_lock();
  rc = linux_metadata_at_checked(LINUX_AT_FDCWD, path, flags, &metadata, &cred);
  if (!rc) {
    rc = linux_xattr_read_file(&metadata, &read, &cred);
    linux_metadata_put(&metadata);
  }
  linux_namespace_unlock();
  return linux_xattr_finish(&read, rc);
}

uint64 sys_linux_getxattr(void)
{
  return linux_getxattr_path(0, 0);
}

uint64 sys_linux_lgetxattr(void)
{
  return linux_getxattr_path(LINUX_AT_SYMLINK_NOFOLLOW, 0);
}

uint64 sys_linux_listxattr(void)
{
  return linux_getxattr_path(0, 1);
}

uint64 sys_linux_llistxattr(void)
{
  return linux_getxattr_path(LINUX_AT_SYMLINK_NOFOLLOW, 1);
}

static uint64
linux_getxattr_fd(int listing)
{
  int fd;
  argint(0, &fd);
  struct file *f = proc_fdget(myproc(), fd);
  if (!f) return -9;
  if (filegetflags(f) & LINUX_O_PATH) {
    fileclose(f);
    return -9;
  }
  struct linux_xattr_read read;
  linux_xattr_prepare(&read, listing);
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  linux_namespace_lock();
  int rc = linux_xattr_read_file(f, &read, &cred);
  linux_namespace_unlock();
  fileclose(f);
  return linux_xattr_finish(&read, rc);
}

uint64 sys_linux_fgetxattr(void) { return linux_getxattr_fd(0); }
uint64 sys_linux_flistxattr(void) { return linux_getxattr_fd(1); }

struct linux_xattr_change {
  char name[256];
  void *value;
  uint size;
  int flags;
  int remove;
};

static int
linux_xattr_copy_change(struct linux_xattr_change *change, int remove)
{
  struct proc *p = myproc();
  uint64 name;
  argaddr(1, &name);
  linux_mmap_prepare_user(p, name, sizeof(change->name), 1);
  int rc = copy_user_string(name, change->name, sizeof(change->name), -34);
  if (rc) return rc;
  if (!change->name[0]) return -34;
  change->remove = remove;
  if (remove) return 0;

  uint64 value, size;
  argaddr(2, &value);
  argaddr(3, &size);
  argint(4, &change->flags);
  if (change->flags & ~3) return -22;
  if (size > 65536) return -7;
  if (size > PGSIZE) return -28;
  change->size = size;
  if (!size) return 0;
  change->value = kalloc();
  if (!change->value) return -12;
  linux_mmap_prepare_user(p, value, size, 1);
  return copyin(p->mm->root, p->mm->sz, change->value, value, size) < 0 ? -14 : 0;
}

static int
linux_xattr_change_file(struct file *f, const struct linux_xattr_change *change,
                        const struct linux_dac_cred *cred)
{
  if (f->type == FD_EXT4 || f->type == FD_PROC) return -30;
  if (!f->rw_mount) return -95;
  int rc = linux_xattr_permission(f, change->name, LINUX_DAC_WRITE, cred);
  if (rc) return rc;
  uint64 now;
  rc = boot_realtime_ns(&now);
  if (rc) return rc;
  return ext4_rw_change_user_xattr(f, change->name, change->value, change->size,
                                  change->flags, change->remove, now);
}

static uint64
linux_xattr_change_path(int flags, int remove)
{
  char path[MAXPATH];
  prepare_path(0);
  int rc = linux_argpath(0, path);
  if (rc) return rc;
  struct linux_xattr_change change = {0};
  rc = linux_xattr_copy_change(&change, remove);
  if (!rc) {
    struct file metadata;
    struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
    linux_namespace_lock();
    rc = linux_metadata_at_checked(LINUX_AT_FDCWD, path, flags, &metadata, &cred);
    if (!rc) {
      rc = linux_xattr_change_file(&metadata, &change, &cred);
      linux_metadata_put(&metadata);
    }
    linux_namespace_unlock();
  }
  if (change.value) kfree(change.value);
  return rc;
}

static uint64
linux_xattr_change_fd(int remove)
{
  int fd;
  argint(0, &fd);
  struct file *f = proc_fdget(myproc(), fd);
  if (!f) return -9;
  if (filegetflags(f) & LINUX_O_PATH) {
    fileclose(f);
    return -9;
  }
  struct linux_xattr_change change = {0};
  int rc = linux_xattr_copy_change(&change, remove);
  if (!rc) {
    struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
    linux_namespace_lock();
    rc = linux_xattr_change_file(f, &change, &cred);
    linux_namespace_unlock();
  }
  if (change.value) kfree(change.value);
  fileclose(f);
  return rc;
}

uint64 sys_linux_setxattr(void)
{
  return linux_xattr_change_path(0, 0);
}

uint64 sys_linux_lsetxattr(void)
{
  return linux_xattr_change_path(LINUX_AT_SYMLINK_NOFOLLOW, 0);
}

uint64 sys_linux_fsetxattr(void)
{
  return linux_xattr_change_fd(0);
}

uint64 sys_linux_removexattr(void)
{
  return linux_xattr_change_path(0, 1);
}

uint64 sys_linux_lremovexattr(void)
{
  return linux_xattr_change_path(LINUX_AT_SYMLINK_NOFOLLOW, 1);
}

uint64 sys_linux_fremovexattr(void)
{
  return linux_xattr_change_fd(1);
}

uint64 sys_linux_chdir(void) {
  prepare_path(0);
  linux_namespace_lock(); uint64 rc = linux_chdir_impl(); linux_namespace_unlock(); return rc;
}
uint64
sys_linux_mkdirat(void)
{
  struct linux_path_input input;
  int rc = linux_copy_path(1, &input, 0);
  if (rc) return rc;
  linux_namespace_lock();
  rc = linux_mkdirat_impl(input.name);
  linux_namespace_unlock();
  linux_free_path(&input);
  return rc;
}
uint64
sys_linux_mknodat(void)
{
  prepare_path(1);
  linux_namespace_lock();
  int rc = linux_mknodat_impl();
  linux_namespace_unlock();
  return rc;
}

static int
linux_fifo_install(struct file *file, int cloexec, int fd)
{
  struct files_context *files = myproc()->files;
  if (fd < 0) fd = fdreserve_one(files);
  if (fd < 0) { fileclose(file); return -24; }

  int rc = pipe_fifo_open(file);
  fdfinish_reserved(files, fd, rc ? 0 : file, cloexec);
  if (rc) fileclose(file);
  return rc ? rc : fd;
}

static uint64
linux_openat(int dirfd, int flags, int permissions, uint resolve)
{
  prepare_path(1);
  struct file *fifo = 0;
  int fifo_fd = -1;
  linux_namespace_lock();
  uint64 result = linux_openat_impl(dirfd, flags, permissions, resolve, &fifo, &fifo_fd);
  linux_namespace_unlock();
  if (fifo) return linux_fifo_install(fifo, !!(flags & LINUX_O_CLOEXEC), fifo_fd);
  return result;
}

uint64
sys_linux_openat(void)
{
  int dirfd, flags, permissions;
  argint(0, &dirfd);
  argint(2, &flags);
  argint(3, &permissions);
  return linux_openat(dirfd, flags, permissions, 0);
}

struct linux_open_how { uint64 flags, mode, resolve; };
_Static_assert(sizeof(struct linux_open_how) == 24, "Linux open_how v0 ABI");

static int
copy_open_how(uint64 address, uint64 size, struct linux_open_how *how)
{
  if (size < sizeof(*how)) return -22;
  if (size > PGSIZE) return -7;
  if (!address || address >= TF_BANK_BASE || size > TF_BANK_BASE - address) return -14;
  struct proc *p = myproc();
  linux_mmap_prepare_user(p, address, size, 1);
  for (uint64 at = sizeof(*how); at < size;) {
    unsigned char tail[64];
    uint64 page = PGSIZE - ((address + at) & (PGSIZE - 1));
    uint n = size - at < sizeof(tail) ? size - at : sizeof(tail);
    if (page < n) n = page;
    if (copyin(p->mm->root, p->mm->sz, (char *)tail, address + at, n) < 0) return -14;
    for (uint i = 0; i < n; i++) if (tail[i]) return -7;
    at += n;
  }
  if (copyin(p->mm->root, p->mm->sz, (char *)how, address, sizeof(*how)) < 0) return -14;
  return 0;
}

uint64
sys_linux_openat2(void)
{
  enum { CREATE = 0x40, TRUNC = 0x200, DIRECTORY = 0x10000, NOFOLLOW = 0x20000 };
  const uint scoped = LINUX_RESOLVE_BENEATH | LINUX_RESOLVE_IN_ROOT;
  const uint resolve_mask = LINUX_RESOLVE_NO_XDEV | LINUX_RESOLVE_NO_MAGICLINKS |
                            LINUX_RESOLVE_NO_SYMLINKS | scoped | LINUX_RESOLVE_CACHED;
  int dirfd;
  uint64 address, size;
  argint(0, &dirfd);
  argaddr(2, &address);
  argaddr(3, &size);
  struct linux_open_how how;
  int error = copy_open_how(address, size, &how);
  if (error) return error;
  uint allowed = (how.flags & LINUX_O_PATH)
    ? LINUX_O_PATH | LINUX_O_CLOEXEC | DIRECTORY | NOFOLLOW : LINUX_OPENAT_FLAGS;
  if ((how.flags & ~(uint64)allowed) || (how.flags & 3) == 3 ||
      (how.resolve & ~(uint64)resolve_mask) || (how.resolve & scoped) == scoped ||
      (how.mode & ~07777UL) || (!(how.flags & CREATE) && how.mode) ||
      (how.flags & (CREATE | DIRECTORY)) == (CREATE | DIRECTORY))
    return -22;
  if ((how.resolve & LINUX_RESOLVE_CACHED) && (how.flags & (CREATE | TRUNC)))
    return -11;
  if (!(how.flags & LINUX_O_PATH)) how.flags |= LINUX_O_LARGEFILE;
  return linux_openat(dirfd, how.flags, how.mode, how.resolve);
}

static uint64
linux_symlinkat_impl(void)
{
  char target[MAXPATH], input[MAXPATH], path[MAXPATH];
  int dirfd, error;
  argint(1, &dirfd);
  int rc = linux_argpath(0, target);
  if (!rc) rc = linux_argpath(2, input);
  if (rc) return rc;
  if (!target[0]) return -2;
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  rc = linux_resolve_mutation(dirfd, input, path, 0, &cred);
  if (!rc) rc = linux_check_new_entry(path, &cred);
  if (rc) return rc;
  int rw = ext4_rw_symlink(target, path);
  if (rw != 1) return rw;
  struct linux_mount *m;struct fat16_node node;
  int fat=linux_fat_lookup(path,&m,&node);
  if(fat!=1){if(!fat)linux_mount_put(m);return fat==-2?-95:!fat?-17:fat;}
  if(linux_virtual_path(path))return -30;
  if (!linux_overlay_compatible(path)) return -36;
  struct ext4_ro_volume volume;
  struct ext4_ro_inode inode;
  int lower = linux_ext4_open(path, &volume, &inode);
  if (!lower) return -17;
  if (lower != EXT4_RO_NOT_FOUND && lower != EXT4_RO_NOT_DIR)
    return linux_metadata_error(lower);
  if (linux_overlay_parent(path) < 0) return -28;
  begin_op();
  struct inode *ip = create_linux(path, T_SYMLINK, 0777, 1, &error);
  if (!ip) { end_op(); return error; }
  uint length = strlen(target);
  if (writei(ip, 0, (uint64)target, 0, length) != length) {
    // Remove the just-published entry; namespace lock excludes other creators.
    iunlockput(ip);
    end_op();
    unlink_path(path, 0);
    return -28;
  }
  iunlockput(ip);
  end_op();
  return 0;
}

static int
linux_readlinkat_impl(int dirfd, const char *input, uint64 address, uint length)
{
  struct file metadata = {0};
  struct linux_proc_fd_ref fdref = {0};
  int rc;
  if (input[0]) {
    char path[MAXPATH];
    struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
    rc = linux_resolve_at_fdref(dirfd, input, path, 0, 0, &cred, &fdref);
    if (rc) return rc;
    if (ext4_rw_covered(path)) {
      char *buffer=kalloc();if(!buffer)return -12;
      uint n=length>PGSIZE?PGSIZE:length;
      int actual=ext4_rw_readlink(path,buffer,n);
      if(actual>=0 && copyout(myproc()->mm->root,myproc()->mm->sz,address,buffer,actual)<0)actual=-14;
      kfree(buffer);return actual;
    }
    if (!fdref.file) rc = linux_metadata_path(path, LINUX_AT_SYMLINK_NOFOLLOW, &metadata);
  } else {
    // Empty pathname addresses the fd itself, including an unlinked link.
    rc = linux_metadata_at(dirfd, input, LINUX_AT_SYMLINK_NOFOLLOW | LINUX_AT_EMPTY_PATH,
                           &metadata);
  }
  if (rc) return rc;
  void *buffer = kalloc();
  if (!buffer) {
    if (fdref.file) fileclose(fdref.file);
    linux_metadata_put(&metadata);
    return -12;
  }
  int actual = 0;
  if (fdref.file || (metadata.type == FD_PROC && metadata.special_kind == PROC_FD)) {
    struct file *source = fdref.file;
    // An O_PATH descriptor on the proc link follows the current slot at
    // readlink time. A pathname readlink already holds the lookup reference.
    if (!source) source = linux_proc_fd_get(metadata.special_pid, metadata.proc_link_fd);
    if (!source) rc = -2;
    else {
      actual = source->type == FD_MEMFD ? linux_memfd_readlink(source->memfd, buffer, length) :
                                        linux_proc_file_readlink(source, buffer, length);
      if (actual < 0) rc = actual;
      fileclose(source);
    }
  } else if (metadata.type == FD_INODE) {
    ilock(metadata.ip);
    if (metadata.ip->type != T_SYMLINK) rc = -22;
    else {
      uint n = metadata.ip->size;
      if (n > PGSIZE) n = PGSIZE;
      if (n > length) n = length;
      actual = readi(metadata.ip, 0, (uint64)buffer, 0, n);
      if (actual != n) rc = -5;
    }
    iunlock(metadata.ip);
  } else if(metadata.type==FD_EXT4_RW) {
    actual=ext4_rw_readlink_file(&metadata,buffer,length>PGSIZE?PGSIZE:length);
    if(actual<0)rc=actual;
  } else if (metadata.type == FD_EXT4) {
    if ((metadata.ext4_inode.mode & 0170000) != 0120000) rc = -22;
    else {
      uint n = length > PGSIZE ? PGSIZE : length, got = 0;
      void *scratch = kalloc();
      if (!scratch) rc = -12;
      else {
        int e = ext4_ro_readlink(&metadata.ext4_volume, &metadata.ext4_inode,
                                 buffer, n, scratch, &got);
        rc = e ? linux_metadata_error(e) : 0;
        actual = got;
        kfree(scratch);
      }
    }
  } else if (metadata.type == FD_PROC) {
    uint n = length > PGSIZE ? PGSIZE : length;
    actual = linux_proc_readlink(metadata.special_kind, metadata.special_pid, buffer, n);
    if (actual < 0) rc = actual;
  } else rc = -22;
  if (!input[0] && rc == -22) rc = -2;
  if (!rc && copyout(myproc()->mm->root, myproc()->mm->sz, address, buffer, actual) < 0)
    rc = -14;
  kfree(buffer);
  linux_metadata_put(&metadata);
  return rc ? rc : actual;
}

static int
path_is_below(const char *path, const char *directory)
{
  int n = strlen(directory);
  return !strncmp(path, directory, n) && (!path[n] || path[n] == '/');
}

static int
linux_check_rename(const char *old, const char *new, int flags,
                   const struct linux_dac_cred *cred)
{
  if (linux_mutation_privileged(cred)) return 0;
  struct linux_stat source, target, old_parent, new_parent;
  int rc = linux_mutation_stat(old, &source, 0);
  if (rc) return rc;
  int to = linux_mutation_stat(new, &target, 0);
  if (to && to != -2) return to;
  if (!to && flags) return -17;
  if (!to && source.dev == target.dev && source.ino == target.ino) return 0;
  rc = linux_check_delete(old, &source, &old_parent, cred);
  if (!rc)
    rc = to ? linux_mutation_parent(new, &new_parent, cred) :
              linux_check_delete(new, &target, &new_parent, cred);
  if (!rc && (source.mode & 0170000) == 0040000 &&
      (old_parent.dev != new_parent.dev || old_parent.ino != new_parent.ino))
    rc = linux_dac_permission(cred, source.uid, source.gid, source.mode, LINUX_DAC_WRITE);
  return rc;
}

static int
rename_path(char *old, char *new, int flags, const struct linux_dac_cred *cred)
{
  if (!strncmp(old, "/", 2) || !strncmp(new, "/", 2)) return -16;
  if(linux_mount_protected(old)||linux_mount_protected(new))return -16;
  int permission = linux_check_rename(old, new, flags, cred);
  if (permission) return permission;
  int rw=ext4_rw_rename(old,new,flags);if(rw!=1)return rw;
  struct linux_mount *om=0,*nm=0;struct fat16_node node;
  int a=linux_fat_lookup(old,&om,&node),b=linux_fat_lookup(new,&nm,&node);
  if(!a)linux_mount_put(om);
  if(!b)linux_mount_put(nm);
  if(a!=1||b!=1)return (a==1||b==1)?-18:-95;
  if (linux_virtual_path(old) || linux_virtual_path(new)) return -30;
  if (!linux_overlay_compatible(old) || !linux_overlay_compatible(new)) return -36;
  struct ext4_ro_volume volume;
  struct ext4_ro_inode lower;
  begin_op();
  struct inode *ip = namei(old);
  end_op();
  if (!ip) {
    int e = linux_ext4_open(old, &volume, &lower);
    return !e ? -18 : linux_metadata_error(e);
  }
  begin_op(); iput(ip); end_op();
  // Moving a merged lower directory would lose its lower children. Neither
  // copy-up nor whiteouts are part of this writable overlay contract.
  int e = linux_ext4_open(old, &volume, &lower);
  if (!e) return -30;
  if (e != EXT4_RO_NOT_FOUND && e != EXT4_RO_NOT_DIR) return linux_metadata_error(e);
  e = linux_ext4_open(new, &volume, &lower);
  if (!e) return -18;
  if (e != EXT4_RO_NOT_FOUND && e != EXT4_RO_NOT_DIR) return linux_metadata_error(e);
  if (!strncmp(old, new, MAXPATH)) return flags ? -17 : 0;
  int rc = 0;
  char oname[DIRSIZ], nname[DIRSIZ];
  struct inode *op = 0, *np = 0, *src = 0, *dst = 0;
  uint oldoff = 0, newoff = 0;
  if (linux_overlay_parent(new) < 0) return -28;
  begin_op();
  op = nameiparent(old, oname);
  np = nameiparent(new, nname);
  if (!op || !np) { rc = -2; goto done; }
  // Mutators are namespace-serialised. Readers acquire one inode at a time.
  ilock(op);
  if (np != op) ilock(np);
  if (!op->nlink || !np->nlink) { rc = -2; goto parents; }
  src = dirlookup(op, oname, &oldoff);
  dst = dirlookup(np, nname, &newoff);
  if (!src) { rc = -2; goto parents; }
  if (flags && dst) { rc = -17; goto parents; }
  if (src == dst) goto parents;
  if (src == op || src == np || dst == op || dst == np) { rc = -22; goto parents; }
  ilock(src);
  if (new[strlen(new)-1] == '/' && src->type != T_DIR) { rc = -20; goto source; }
  if (src->type == T_DIR && path_is_below(new, old)) { rc = -22; goto source; }
  if (dst) {
    ilock(dst);
    if (src->type == T_DIR && dst->type != T_DIR) rc = -20;
    else if (src->type != T_DIR && dst->type == T_DIR) rc = -21;
    else if (dst->type == T_DIR && !isdirempty(dst)) rc = -39;
    if (rc) goto target;
  }
  if (src->type == T_DIR && op != np && !dst && np->nlink >= NLINK_MAX) {
    rc = -31; goto target;
  }
  rc = filerebasepaths(old, new, 0);
  if (!rc) rc = linux_cwd_rebase(old, new, 0);
  if (rc) goto target;
  struct dirent entry;
  if (!dst) {
    // This is the only potentially allocating write. If it fails, the source
    // and target names and link counts remain unchanged.
    if (dirlink(np, nname, src->inum) < 0) { rc = -28; goto target; }
  } else {
    memset(&entry, 0, sizeof(entry));
    entry.inum = src->inum;
    strncpy(entry.name, nname, DIRSIZ);
    if (writei(np, 0, (uint64)&entry, newoff, sizeof(entry)) != sizeof(entry))
      panic("rename target"); // existing, aligned directory block
  }
  memset(&entry, 0, sizeof(entry));
  if (writei(op, 0, (uint64)&entry, oldoff, sizeof(entry)) != sizeof(entry))
    panic("rename source");
  if (src->type == T_DIR && op != np) {
    struct inode *parent = dirlookup(src, "..", &oldoff);
    if (!parent || parent != op) panic("rename parent");
    iput(parent);
    memset(&entry, 0, sizeof(entry));
    entry.inum = np->inum;
    strncpy(entry.name, "..", DIRSIZ);
    if (writei(src, 0, (uint64)&entry, oldoff, sizeof(entry)) != sizeof(entry))
      panic("rename dotdot");
    op->nlink--;
    np->nlink++;
    iupdate(op);
    iupdate(np);
  }
  if (dst) {
    if (dst->type == T_DIR) { np->nlink--; iupdate(np); }
    dst->nlink--;
    iupdate(dst);
  }
  iupdate(src);
  filerebasepaths(old, new, 1);
  linux_cwd_rebase(old, new, 1);
 target:
  if (dst) iunlock(dst);
 source:
  iunlock(src);
 parents:
  if (np != op) iunlock(np);
  iunlock(op);
 done:
  if (dst) iput(dst);
  if (src) iput(src);
  if (np) iput(np);
  if (op) iput(op);
  end_op();
  return rc;
}

static uint64
linux_renameat_impl(int with_flags)
{
  int oldfd, newfd, flags = 0;
  char oldinput[MAXPATH], newinput[MAXPATH], old[MAXPATH], new[MAXPATH];
  argint(0, &oldfd); argint(2, &newfd);
  if (with_flags) argint(4, &flags);
  if (flags & ~1) return -22;
  int rc = linux_argpath(1, oldinput);
  if (!rc) rc = linux_argpath(3, newinput);
  if (rc) return rc;
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  rc = linux_resolve_mutation(oldfd, oldinput, old, -1, &cred);
  if (!rc) rc = linux_resolve_mutation(newfd, newinput, new, -1, &cred);
  if (!rc && (linux_final_dot(oldinput) || linux_final_dot(newinput))) return -16;
  return rc ? rc : rename_path(old, new, flags, &cred);
}

static int
linux_linkat_impl(const char *oldinput, const char *newinput, int new_error, int flags)
{
  int oldfd, newfd;
  char old[MAXPATH], new[MAXPATH];
  argint(0, &oldfd); argint(2, &newfd);
  if (!oldinput[0] && (flags & LINUX_AT_EMPTY_PATH)) return -95;
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  int rc = linux_resolve_mutation(oldfd, oldinput, old, !!(flags & LINUX_AT_SYMLINK_FOLLOW), &cred);
  if (rc) return rc;

  struct file metadata;
  rc = linux_metadata_at(LINUX_AT_FDCWD, old, LINUX_AT_SYMLINK_NOFOLLOW, &metadata);
  if (rc) return rc;
  int type = metadata.type;
  linux_metadata_put(&metadata);

  // Linux looks up the old operand before consuming errors from the new one.
  if (new_error) return new_error;
  rc = linux_resolve_mutation(newfd, newinput, new, -1, &cred);
  if (rc) return rc;
  rc = linux_metadata_at(LINUX_AT_FDCWD, new, LINUX_AT_SYMLINK_NOFOLLOW, &metadata);
  if (!rc) { linux_metadata_put(&metadata); return -17; }
  if (rc != -2) return rc;
  if (new[strlen(new)-1] == '/') return -2;
  rc = linux_check_create_parent(new, &cred);
  if (rc) return rc;

  rc = ext4_rw_link(old, new);
  if (rc != 1) return rc;
  struct linux_mount *mount;
  struct fat16_node node;
  int fat = linux_fat_lookup(new, &mount, &node);
  if (!fat) linux_mount_put(mount);
  if (type == FD_FAT || fat != 1) return type == FD_FAT && fat != 1 ? -95 : -18;
  if (type != FD_INODE && type != FD_DEVICE) return -18;
  if (!linux_overlay_compatible(new)) return -36;
  if (linux_overlay_parent(new) < 0) return -28;
  return native_link_paths(old, new);
}

uint64
sys_linux_linkat(void)
{
  int flags;
  argint(4, &flags);
  if (flags & ~(LINUX_AT_SYMLINK_FOLLOW | LINUX_AT_EMPTY_PATH)) return -22;
  struct linux_path_input old, new;
  int rc = linux_copy_path(1, &old, flags & LINUX_AT_EMPTY_PATH);
  if (rc) return rc;
  int new_error = linux_copy_path(3, &new, 0);
  linux_namespace_lock();
  rc = linux_linkat_impl(old.name, new.name, new_error, flags);
  linux_namespace_unlock();
  linux_free_path(&new);
  linux_free_path(&old);
  return rc;
}

uint64 sys_linux_symlinkat(void) {
  prepare_path(0);prepare_path(2);
  linux_namespace_lock(); uint64 rc = linux_symlinkat_impl(); linux_namespace_unlock(); return rc;
}
uint64
sys_linux_readlinkat(void)
{
  int dirfd, length;
  uint64 address;
  argint(0, &dirfd);
  argaddr(2, &address);
  argint(3, &length);
  if (length <= 0) return -22;
  struct linux_path_input input;
  int rc = linux_copy_path(1, &input, 1);
  if (rc) return rc;
  linux_mmap_prepare_user(myproc(), address, length > PGSIZE ? PGSIZE : length, 2);
  linux_namespace_lock();
  rc = linux_readlinkat_impl(dirfd, input.name, address, length);
  linux_namespace_unlock();
  linux_free_path(&input);
  return rc;
}
uint64 sys_linux_renameat(void) {
  prepare_path(1);prepare_path(3);
  linux_namespace_lock(); uint64 rc = linux_renameat_impl(0); linux_namespace_unlock(); return rc;
}
uint64 sys_linux_renameat2(void) {
  prepare_path(1);prepare_path(3);
  linux_namespace_lock(); uint64 rc = linux_renameat_impl(1); linux_namespace_unlock(); return rc;
}

static uint64
native_open_impl(void)
{
  char path[MAXPATH];
  int fd, omode;
  struct file *f;
  struct inode *ip;
  int n;

  argint(1, &omode);
  if ((n = argstr(0, path, MAXPATH)) < 0)
    return -1;

  if(native_path_hidden(path))return -1;
  char absolute[MAXPATH];int cached_path=linux_abspath(path,absolute)==0;
  begin_op();

  if (omode & O_CREATE) {
    ip = create(path, T_FILE, 0, 0);
    if (ip == 0) {
      end_op();
      return -1;
    }
  } else {
    if ((ip = namei(path)) == 0) {
      end_op();
      return -1;
    }
    ilock(ip);
    if (ip->type == T_DIR && omode != O_RDONLY) {
      iunlockput(ip);
      end_op();
      return -1;
    }
  }

  if ((ip->type == T_DEVICE || ip->type == T_BLOCK) &&
      (ip->type==T_BLOCK ? linux_block_check(ip->minor,omode&3) : linux_device_check(ip->major,ip->minor,omode&3,0))) {
    iunlockput(ip);
    end_op();
    return -1;
  }

  if (ip->type == T_SOCKET || ((omode & O_TRUNC) && ip->mmap_refs)) {
    iunlockput(ip);
    end_op();
    return -1;
  }

  if ((f = filealloc()) == 0) {
    iunlockput(ip);
    end_op();
    return -1;
  }

  if ((ip->type == T_DEVICE || ip->type == T_BLOCK)) {
    f->type = FD_DEVICE;
    f->major = ip->major;
  } else {
    f->type = FD_INODE;
    f->off = 0;
  }
  if(cached_path)safestrcpy(f->linux_path,absolute,MAXPATH);
  f->ip = ip;
  f->readable = !(omode & O_WRONLY);
  f->writable = (omode & O_WRONLY) || (omode & O_RDWR);
  f->status_flags = omode & 3; // native O_TRUNC is not Linux O_APPEND

  if ((omode & O_TRUNC) && ip->type == T_FILE) {
    itrunc(ip);
  }

  iunlock(ip);
  end_op();

  if (ip->type == T_FIFO) {
    fd = linux_fifo_install(f, 0, -1);
    return fd < 0 ? -1 : fd;
  }
  fd = fdalloc(f);
  if (fd < 0) { fileclose(f); return -1; }
  return fd;
}

static uint64
native_mkdir_impl(void)
{
  char path[MAXPATH];
  struct inode *ip;

  if(argstr(0,path,MAXPATH)<0 || native_path_hidden(path))return -1;
  begin_op();
  if ((ip = create(path, T_DIR, 0, 0)) == 0) {
    end_op();
    return -1;
  }
  iunlockput(ip);
  end_op();
  return 0;
}

static uint64
native_mknod_impl(void)
{
  struct inode *ip;
  char path[MAXPATH];
  int major, minor;

  if(argstr(0,path,MAXPATH)<0 || native_path_hidden(path))return -1;
  begin_op();
  argint(1, &major);
  argint(2, &minor);
  if ((ip = create(path, major==LINUX_BLOCK_MAJOR?T_BLOCK:T_DEVICE, major, minor)) == 0) {
    end_op();
    return -1;
  }
  // Raw backing volumes are owned by the initial root task.
  if (ip->type == T_BLOCK) {
    ip->mode = 0600;
    iupdate(ip);
  }
  iunlockput(ip);
  end_op();
  return 0;
}

// Reconstruct only for the Linux cache; the native inode cwd remains valid
// even when its total absolute path exceeds MAXPATH (e.g. the existing iref).
// Caller owns a transaction and namespace lock. No directory lock is nested.
static int
native_cwd_path(struct inode *start, char *out)
{
  out[0] = 0;
  struct inode *ip = idup(start);
  for (int depth = 0; depth < 200; depth++) {
    if (ip->dev == ROOTDEV && ip->inum == ROOTINO) {
      iput(ip);
      if (!out[0]) safestrcpy(out, "/", MAXPATH);
      return 0;
    }
    ilock(ip);
    struct inode *parent = dirlookup(ip, "..", 0);
    iunlock(ip);
    if (!parent || parent == ip) {
      if (parent) iput(parent);
      iput(ip); return -2;
    }
    char name[DIRSIZ+1]; name[0] = 0;
    ilock(parent);
    struct dirent entry;
    for (uint off = 2*sizeof(entry); off < parent->size; off += sizeof(entry)) {
      if (readi(parent,0,(uint64)&entry,off,sizeof(entry)) != sizeof(entry)) break;
      if (entry.inum == ip->inum) {
        memmove(name,entry.name,DIRSIZ);name[DIRSIZ]=0;break;
      }
    }
    iunlock(parent);
    iput(ip); ip = parent;
    if (!name[0]) { iput(ip); return -2; }
    uint n = strlen(name), tail = strlen(out);
    if (n+1+tail >= MAXPATH) { iput(ip); return -36; }
    memmove(out+n+1,out,tail+1);out[0]='/';memmove(out+1,name,n);
  }
  iput(ip);return -40;
}

static int
linux_fchdir_file(struct file *f)
{
  char path[MAXPATH];
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  if (f->type == FD_INODE) {
    begin_op();
    ilock(f->ip);
    int rc = f->ip->type == T_DIR ?
      linux_dac_permission(&cred, f->ip->uid, f->ip->gid, 0040000U | f->ip->mode,
                           LINUX_DAC_EXEC) : -20;
    int linked = f->ip->nlink != 0;
    iunlock(f->ip);
    if (!rc) {
      // Even an unlinked directory remains a valid cwd. Its held inode
      // makes getcwd and relative creation detect the missing name.
      int named = linked ? native_cwd_path(f->ip, path) : filegetpath(f, path);
      linux_install_cwd(named == 0 ? path : 0, CWD_NATIVE, idup(f->ip), 0, 0, 0, 0);
    }
    end_op();
    return rc;
  }
  if (filegetpath(f, path) < 0) return -20;
  if (f->type == FD_EXT4_RW) {
    if ((f->rw_stat.mode & 0170000) != 0040000) return -20;
    struct ext4_rw_stat st;
    int rc = ext4_rw_stat(f, &st);
    // An open directory may have lost its name. The p3 cwd model
    // records a detached directory with inode zero and retains its mount.
    if (rc) {
      if ((rc != -116 && rc != -2) || linux_dac_search_cred(&cred)) return rc;
    } else {
      int error = linux_dac_permission(&cred, st.uid, st.gid, st.mode, LINUX_DAC_EXEC);
      if (error) return error;
    }
    linux_install_cwd(path, CWD_EXT4_RW, 0, 0, 0, rc || !st.nlink ? 0 : st.ino, f->rw_mount);
  } else if (f->type == FD_FAT) {
    if (!(f->fat_node.attr & FAT16_ATTR_DIRECTORY)) return -20;
    int rc = linux_dac_permission(&cred, 0, linux_mount_gid(f->mount),
                                  linux_fat_mode(&f->fat_node), LINUX_DAC_EXEC);
    if (rc) return rc;
    // An open FAT entry blocks unlink. The cwd takes its own mount pin.
    linux_mount_get(f->mount);
    linux_install_cwd(path, CWD_FAT, 0, f->mount, f->fat_node.entry_offset, 0, 0);
  } else if (f->type == FD_PROC) {
    if (!linux_proc_is_dir(f->special_kind)) return -20;
    int kind, pid;
    int rc = linux_proc_lookup(path, &kind, &pid);
    if (rc) return rc;
    if (kind != f->special_kind || pid != f->special_pid) return -2;
    if (linux_dac_search_cred(&cred)) {
      struct linux_stat st;
      rc = linux_file_stat(f, &st, 0);
      if (rc) return rc;
      rc = linux_dac_permission(&cred, st.uid, st.gid, st.mode, LINUX_DAC_EXEC);
      if (rc) return rc;
    }
    linux_install_cwd(path, CWD_PROC, 0, 0, 0, 0, 0);
  } else if (f->type == FD_EXT4) {
    struct ext4_ro_inode *inode = &f->ext4_inode;
    if ((inode->mode & 0170000) != 0040000) return -20;
    int rc = linux_dac_permission(&cred, inode->uid, inode->gid, inode->mode, LINUX_DAC_EXEC);
    if (rc) return rc;
    linux_install_cwd(path, CWD_EXT4_RO, 0, 0, 0, 0, 0);
  } else {
    return -20;
  }
  return 0;
}

uint64
sys_linux_fchdir(void)
{
  int fd;
  argint(0, &fd);
  struct file *f = proc_fdget_any(myproc(), fd);
  if (!f) return -9;
  linux_namespace_lock();
  int rc = linux_fchdir_file(f);
  linux_namespace_unlock();
  fileclose(f);
  return rc;
}

static uint64
native_chdir_impl(void)
{
  char input[MAXPATH], path[MAXPATH];
  struct inode *ip;
  if (argstr(0, input, sizeof(input)) < 0 || native_path_hidden(input)) return -1;
  begin_op();
  if ((ip = namei(input)) == 0) { end_op(); return -1; }
  ilock(ip);
  if (ip->type != T_DIR) { iunlockput(ip); end_op(); return -1; }
  iunlock(ip);
  int cached = native_cwd_path(ip, path) == 0;
  linux_install_cwd(cached ? path : 0, CWD_NATIVE, ip, 0, 0, 0, 0);
  end_op();
  return 0;
}

static uint64
exec_common(int with_env, int at)
{
  char path[MAXPATH], *argv[MAXARG], *envp[MAXARG];
  int i;
  uint64 uargv, uenvp = 0, uarg;
  uint64 upath;
  int error, dirfd = LINUX_AT_FDCWD, flags = 0;

  memset(argv, 0, sizeof(argv));
  memset(envp, 0, sizeof(envp));
  if (at) {
    argint(0, &dirfd);
    argint(4, &flags);
  }
  argaddr(at, &upath);
  argaddr(at + 1, &uargv);
  if (with_env)
    argaddr(at + 2, &uenvp);
  error = copy_user_string(upath, path, sizeof(path), -36);
  if (error) goto out;
  if (flags & ~(LINUX_AT_EMPTY_PATH | LINUX_AT_SYMLINK_NOFOLLOW)) {
    error = -22;
    goto out;
  }
  int linux_abi = myproc()->syscall_abi == ABI_LINUX;
  for (i = 0; uargv || !linux_abi; i++) {
    if (i >= NELEM(argv)) {
      error = -7;
      goto out;
    }
    if (uargv > ~(uint64)0 - sizeof(uint64) * i ||
        fetchaddr(uargv + sizeof(uint64) * i, (uint64 *)&uarg) < 0) {
      error = -14;
      goto out;
    }
    if (uarg == 0) {
      argv[i] = 0;
      break;
    }
    argv[i] = kalloc();
    if (argv[i] == 0) { error = -12; goto out; }
    error = copy_user_string(uarg, argv[i], PGSIZE, -7);
    if (error) goto out;
  }
  // Linux starts an image with an empty argv[0] even for a null vector.
  if (linux_abi && !argv[0]) {
    argv[0] = kalloc();
    if (argv[0] == 0) { error = -12; goto out; }
    argv[0][0] = 0;
  }

  if (uenvp) {
    for (i = 0;; i++) {
      if (i >= NELEM(envp)) { error = -7; goto out; }
      if (uenvp > ~(uint64)0 - sizeof(uint64) * i ||
          fetchaddr(uenvp + sizeof(uint64) * i, &uarg) < 0) {
        error = -14;
        goto out;
      }
      if (uarg == 0)
        break;
      envp[i] = kalloc();
      if (envp[i] == 0) { error = -12; goto out; }
      error = copy_user_string(uarg, envp[i], PGSIZE, -7);
      if (error) goto out;
    }
  }
  if (at) {
    error = kexecat(dirfd, path, argv, envp, flags);
    goto out;
  }
  char absolute[MAXPATH];
  char *exec_path = path;
  if (!linux_abi && path[0] != '/' && native_path_hidden(path)) {
    error = -13;
    goto out;
  }
  struct linux_dac_cred cred = linux_fs_dac_cred(myproc());
  // The checked exec path must traverse the original operands under the
  // namespace lock, including components later removed by normalization.
  if (!linux_dac_search_cred(&cred) && (linux_abi || path[0] == '/')) {
    error = linux_abspath(path, absolute);
    if (error) goto out;
    exec_path = absolute;
  }
  // Keep the existing normalized operand contract for ordinary paths and
  // scripts. A proc executable magic link alone retains its pre-expansion
  // operand rather than exposing resolver-generated /proc/PID/exe in auxv.
  char *execfn = exec_path;
  if (!strncmp(exec_path, "/proc/", 6)) {
    int kind, pid;
    if (!linux_proc_lookup(exec_path, &kind, &pid) && kind == PROC_EXE)
      execfn = path;
  }
  error = kexec(exec_path, argv, envp, execfn);

out:
  for (i = 0; i < NELEM(argv) && argv[i]; i++)
    kfree(argv[i]);
  for (i = 0; i < NELEM(envp) && envp[i]; i++)
    kfree(envp[i]);
  return error;
}

uint64
sys_exec(void)
{
  long rc = exec_common(0, 0);
  return rc < 0 ? -1 : rc;
}

uint64
sys_execve(void)
{
  long rc = exec_common(1, 0);
  return rc < 0 ? -1 : rc;
}

uint64
sys_linux_execve(void)
{
  return exec_common(1, 0);
}

uint64
sys_linux_execveat(void)
{
  return exec_common(1, 1);
}

static int
pipe_common(int cloexec, uint status_flags)
{
  uint64 fdarray; // user pointer to array of two integers
  struct file *rf, *wf;
  int fd[2];
  struct proc *p = myproc();

  argaddr(0, &fdarray);
  int error = pipealloc(&rf, &wf, status_flags, p->syscall_abi == ABI_LINUX);
  if (error < 0)
    return error;
  error = proc_fdreserve_pair(p, fd);
  if (error < 0) goto failed;
  // Keep both OFDs private while copying the descriptor numbers. No close or
  // dup can reuse reserved slots, so an EFAULT never rolls back a newer binding.
  if (copyout(p->mm->root, p->mm->sz, fdarray, (char *)fd, sizeof(fd)) < 0) {
    proc_fdrelease_pair(p, fd);
    error = -14;
    goto failed;
  }
  proc_fdpublish_pair(p, fd, rf, wf, cloexec);
  return 0;
failed:
  fileclose(rf);
  fileclose(wf);
  return error;
}

uint64
sys_pipe(void)
{
  return pipe_common(0, 0) < 0 ? -1 : 0;
}

uint64
sys_linux_pipe2(void)
{
  int flags;
  argint(1, &flags);
  if (flags & ~(LINUX_O_CLOEXEC | LINUX_O_NONBLOCK | LINUX_O_DIRECT)) return -22;
  return pipe_common(!!(flags & LINUX_O_CLOEXEC), flags & (LINUX_O_NONBLOCK | LINUX_O_DIRECT));
}

uint64 sys_link(void) {
  linux_namespace_lock(); uint64 rc = native_link_impl(); linux_namespace_unlock(); return rc;
}

uint64 sys_unlink(void) {
  linux_namespace_lock(); uint64 rc = native_unlink_impl(); linux_namespace_unlock(); return rc;
}

uint64 sys_open(void) {
  linux_namespace_lock(); uint64 rc = native_open_impl(); linux_namespace_unlock(); return rc;
}

uint64 sys_mkdir(void) {
  linux_namespace_lock(); uint64 rc = native_mkdir_impl(); linux_namespace_unlock(); return rc;
}

uint64 sys_mknod(void) {
  linux_namespace_lock(); uint64 rc = native_mknod_impl(); linux_namespace_unlock(); return rc;
}

uint64 sys_chdir(void) {
  linux_namespace_lock(); uint64 rc = native_chdir_impl(); linux_namespace_unlock(); return rc;
}

uint64
sys_linux_unlinkat(void)
{
  int flags;
  argint(2, &flags);
  if (flags & ~0x200) return -22;
  struct linux_path_input input;
  int rc = linux_copy_path(1, &input, 0);
  if (rc) return rc;
  linux_namespace_lock();
  rc = linux_unlinkat_impl(input.name, flags);
  linux_namespace_unlock();
  linux_free_path(&input);
  return rc;
}

static int
linux_namespace_ioctl(int kind, uint request, uint64 address)
{
  enum { NS_GET_USERNS = 0xb701, NS_GET_PARENT, NS_GET_NSTYPE, NS_GET_OWNER_UID };
  enum { CLONE_NEWUTS = 0x04000000, CLONE_NEWUSER = 0x10000000, CLONE_NEWPID = 0x20000000 };
  switch (request) {
  case NS_GET_USERNS: {
    if (kind == PROC_NS_USER) return -1; // The initial user namespace has no owner above it.
    struct file *owner = filealloc();
    if (!owner) return -23;
    int result = linux_proc_open(owner, PROC_NS_USER, 0);
    if (!result) {
      int fd = fdalloc_from(owner, 0, 1);
      if (fd >= 0) return fd;
      result = -24;
    }
    fileclose(owner);
    return result;
  }
  case NS_GET_PARENT:
    return kind == PROC_NS_UTS ? -22 : -1;
  case NS_GET_NSTYPE:
    return kind == PROC_NS_USER ? CLONE_NEWUSER : kind == PROC_NS_PID ? CLONE_NEWPID : CLONE_NEWUTS;
  case NS_GET_OWNER_UID: {
    if (kind != PROC_NS_USER) return -22;
    uint uid = 0;
    return either_copyout(1, address, &uid, sizeof(uid)) < 0 ? -14 : 0;
  }
  default:
    return -25;
  }
}

uint64 sys_linux_ioctl(void)
{
  enum { LINUX_FIONREAD = 0x541b, LINUX_FS_IOC_GETFLAGS = 0x80086601U };
  struct proc *p = myproc();
  struct file *f;
  int fd, request;
  uint64 address;
  argint(0,&fd);argint(1,&request);argaddr(2,&address);
  if ((f=proc_fdget(p,fd))==0) return -9;
  int rc = -25;
  if (f->type == FD_DEVICE) {
    int minor = file_device_minor(f);
    if (f->major == LINUX_BLOCK_MAJOR) rc = linux_block_ioctl(minor, (uint)request, address);
    else rc = linux_device_ioctl(f->major, minor, (uint)request, address);
  } else if ((uint)request == LINUX_FS_IOC_GETFLAGS && ext4_rw_file_inode_flags(f)) {
    struct ext4_rw_stat stat;
    rc = ext4_rw_stat(f, &stat);
    if (!rc) {
      // Internal extent and index flags may be read using the Linux mask.
      uint flags = stat.flags & 0x000bdfffU;
      linux_mmap_prepare_user(p, address, sizeof(flags), 2);
      if (copyout(p->mm->root, p->mm->sz, address, (char *)&flags, sizeof(flags)))
        rc = -14;
    }
  } else if (f->type == FD_PERF) {
    rc = linux_perf_ioctl(f->perf, (uint)request, address);
  } else if (f->type == FD_SOCKET) {
    rc = linux_socket_ioctl((uint)request, address);
  } else if (f->type == FD_PROC && linux_proc_namespace(f->special_kind)) {
    rc = linux_namespace_ioctl(f->special_kind, (uint)request, address);
  } else if ((f->type == FD_PIPE || f->type == FD_INOTIFY) && request == LINUX_FIONREAD) {
    int count = f->type == FD_PIPE ? pipe_unread_bytes(f->pipe) : linux_inotify_unread(f->inotify);
    rc = copyout(p->mm->root, p->mm->sz, address, (char *)&count, sizeof(count)) < 0 ? -14 : 0;
  }
  fileclose(f);
  return rc;
}

struct linux_statfs {
  long type,bsize;
  uint64 blocks,bfree,bavail,files,ffree;
  int fsid[2];
  long namelen,frsize,flags,spare[4];
};
_Static_assert(sizeof(struct linux_statfs)==120,"Linux LP64 statfs ABI");

static int linux_file_statfs(struct file *f,struct linux_statfs *out)
{
  memset(out,0,sizeof(*out));out->flags=32;
  if(f->type==FD_PROC) {
    if (linux_proc_namespace(f->special_kind) && !f->special_pid) {
      out->type = 0x6e736673; // NSFS_MAGIC
      out->bsize = out->frsize = PGSIZE;
      out->fsid[0] = 9;
      return 0;
    }
    int sysfs = linux_sysfs_kind(f->special_kind);
    out->type=sysfs ? 0x62656572 : 0x9fa0;
    out->bsize=out->frsize=PGSIZE;out->namelen=255;out->flags|=1;
    out->fsid[0]=sysfs ? 8 : 3;return 0;
  }
  if (f->type == FD_PIPE && !f->ip && !f->rw_handle) {
    out->type = 0x50495045; // PIPEFS_MAGIC
    out->bsize = out->frsize = PGSIZE;
    out->namelen = 255;
    return 0;
  }
  // Special nodes report the filesystem that carries their inode.
  if(f->rw_mount) {
    struct ext4_rw_space space;int rc=ext4_rw_space(f,&space);if(rc)return rc;
    out->type=0xef53;out->bsize=out->frsize=space.block_size;out->blocks=space.blocks;
    out->bfree=out->bavail=space.free;out->files=space.files;out->ffree=space.ffree;
    if (ext4_rw_file_readonly(f)) out->flags |= 1;
    if (ext4_rw_file_nodev(f)) out->flags |= 4; // ST_NODEV
    out->namelen=254;out->fsid[0]=ext4_rw_file_dev(f);return 0;
  }
  if(f->type==FD_FAT) {
    linux_mount_lock(f->mount);struct fat16_space space;
    int rc=fat16_statfs(linux_mount_volume(f->mount),&space);
    if(!rc) {
      out->type=0x4d44;out->bsize=out->frsize=space.cluster_bytes;
      out->blocks=space.total_clusters;out->bfree=out->bavail=space.free_clusters;
      out->namelen=12;out->fsid[0]=4;
      if(!linux_mount_volume(f->mount)->io.write)out->flags|=1;
    }
    linux_mount_unlock(f->mount);return rc;
  }
  if(f->type!=FD_INODE&&f->type!=FD_EXT4&&f->type!=FD_DEVICE&&
     !(f->type==FD_PIPE&&f->ip))return -95;
  // The finite native/lower union is a single root namespace. Space available
  // for creating files comes from its real writable native filesystem.
  struct native_space space;int rc=native_statfs(&space);if(rc)return rc;
  out->type=FSMAGIC;out->bsize=out->frsize=BSIZE;out->namelen=DIRSIZ;
  out->blocks=space.blocks;out->bfree=out->bavail=space.free_blocks;
  out->files=space.inodes;out->ffree=space.free_inodes;out->fsid[0]=ROOTDEV;
  return 0;
}
uint64 sys_linux_statfs(void)
{
  char path[MAXPATH];uint64 address;argaddr(1,&address);
  int path_error = linux_argpath(0, path);
  if (path_error) return path_error;
  struct file metadata;int rc=linux_metadata_at_user(LINUX_AT_FDCWD,path,0,&metadata);if(rc)return rc;
  struct linux_statfs out;rc=linux_file_statfs(&metadata,&out);linux_metadata_put(&metadata);
  if(rc)return rc;
  return copyout(myproc()->mm->root,myproc()->mm->sz,address,(char *)&out,sizeof(out))<0?-14:0;
}
uint64 sys_linux_fstatfs(void)
{
  int fd;uint64 address;argint(0,&fd);argaddr(1,&address);
  struct file *f=proc_fdget_any(myproc(),fd);if(!f)return -9;
  struct linux_statfs out;int rc=linux_file_statfs(f,&out);fileclose(f);if(rc)return rc;
  return copyout(myproc()->mm->root,myproc()->mm->sz,address,(char *)&out,sizeof(out))<0?-14:0;
}

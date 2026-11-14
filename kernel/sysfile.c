//
// File-system system calls.
// Mostly argument checking, since we don't trust
// user code, and calls into file.c and fs.c.
//

#include "types.h"
#include "arch.h"
#include "defs.h"
#include "param.h"
#include "stat.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "ext4_ro.h"
#include "fcntl.h"

// Fetch the nth word-sized system call argument as a file descriptor
// and return both the descriptor and the corresponding struct file.
static int
argfd(int n, int *pfd, struct file **pf)
{
  int fd;
  struct file *f;

  argint(n, &fd);
  if (fd < 0 || fd >= NOFILE || (f = myproc()->ofile[fd]) == 0)
    return -1;
  if (pfd)
    *pfd = fd;
  if (pf)
    *pf = f;
  return 0;
}

static int
linux_resolve_at(int dirfd, const char *input, char *path)
{
  if (input[0] == '/' || dirfd == -100)
    return linux_abspath(input, path);
  struct proc *p = myproc();
  if (dirfd < 0 || dirfd >= NOFILE || !p->ofile[dirfd]) return -9;
  struct file *f = p->ofile[dirfd];
  if (!f->linux_path[0]) return -20;
  int isdir = 0;
  if (f->type == FD_INODE) {
    ilock(f->ip);
    isdir = f->ip->type == T_DIR;
    iunlock(f->ip);
  } else if (f->type == FD_EXT4) {
    isdir = (f->ext4_inode.mode & 0xf000U) == 0x4000U;
  }
  if (!isdir) return -20;
  return linux_abspath_from(f->linux_path, input, path);
}

// Allocate a file descriptor for the given file.
// Takes over file reference from caller on success.
static int
fdalloc(struct file *f)
{
  int fd;
  struct proc *p = myproc();

  for (fd = 0; fd < NOFILE; fd++) {
    if (p->ofile[fd] == 0) {
      p->ofile[fd] = f;
      return fd;
    }
  }
  return -1;
}

uint64
sys_dup(void)
{
  struct file *f;
  int fd;

  if (argfd(0, 0, &f) < 0)
    return -1;
  if ((fd = fdalloc(f)) < 0)
    return -1;
  filedup(f);
  return fd;
}

uint64
sys_linux_fcntl(void)
{
  int fd, cmd;
  uint64 arg;
  argint(0, &fd); argint(1, &cmd); argaddr(2, &arg);
  struct proc *p = myproc();
  if (fd < 0 || fd >= NOFILE || !p->ofile[fd]) return -9;
  struct file *f = p->ofile[fd];
  if (cmd == 0 || cmd == 1030) {
    if (arg >= NOFILE) return -22;
    for (int i = arg; i < NOFILE; i++) {
      if (!p->ofile[i]) { p->ofile[i] = filedup(f); return i; }
    }
    return -24;
  }
  if (cmd == 1) return 0; // F_GETFD
  if (cmd == 2) return 0; // F_SETFD; close-on-exec tracking is not yet supported
  if (cmd == 3) return f->readable && f->writable ? 2 : f->writable ? 1 : 0;
  if (cmd == 4) return 0; // F_SETFL; no mutable status flags yet
  return -22;
}

uint64
sys_read(void)
{
  struct file *f;
  int n;
  uint64 p;

  argaddr(1, &p);
  argint(2, &n);
  if (argfd(0, 0, &f) < 0)
    return -1;
  return fileread(f, p, n);
}

uint64
sys_write(void)
{
  struct file *f;
  int n;
  uint64 p;

  argaddr(1, &p);
  argint(2, &n);
  if (argfd(0, 0, &f) < 0)
    return -1;

  return filewrite(f, p, n);
}

struct linux_dirent64 {
  uint64 ino;
  long off;
  ushort reclen;
  uchar type;
  char name[256];
};

uint64
sys_linux_getdents64(void)
{
  struct file *f;
  uint64 addr, count;
  argaddr(1, &addr); argaddr(2, &count);
  if (argfd(0, 0, &f) < 0) return -9;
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
    uint next = f->off;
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
    if (copyout(myproc()->pagetable, myproc()->sz, addr + written,
                (char *)&entry, entry.reclen) < 0) { error = -14; break; }
    written += entry.reclen;
    f->off = next;
  }
  releasesleep(&f->ext4_lock);
  kfree(scratch);
  return written ? written : error;
}

uint64
sys_linux_read(void)
{
  struct file *f;
  uint64 addr, count;
  argaddr(1, &addr); argaddr(2, &count);
  if (argfd(0, 0, &f) < 0 || !f->readable) return -9;
  if (count > 0x7ffff000ULL) count = 0x7ffff000ULL;
  if (!count) return 0;
  if (addr > ~(uint64)0 - count) return -14;
  int n = fileread(f, addr, (int)count);
  return n < 0 ? -5 : n;
}

uint64
sys_linux_close(void)
{
  int fd;
  struct file *f;
  if (argfd(0, &fd, &f) < 0) return -9;
  myproc()->ofile[fd] = 0;
  fileclose(f);
  return 0;
}

uint64
sys_linux_dup(void)
{
  struct file *f;
  if (argfd(0, 0, &f) < 0) return -9;
  int fd = fdalloc(f);
  if (fd < 0) return -24;
  filedup(f);
  return fd;
}

uint64
sys_linux_dup3(void)
{
  int oldfd, newfd, flags;
  struct file *f;
  argint(1, &newfd); argint(2, &flags);
  if (argfd(0, &oldfd, &f) < 0) return -9;
  if (newfd < 0 || newfd >= NOFILE) return -9;
  if (oldfd == newfd || flags != 0) return -22;
  struct proc *p = myproc();
  struct file *old = p->ofile[newfd];
  p->ofile[newfd] = filedup(f);
  if (old) fileclose(old);
  return newfd;
}

uint64
sys_linux_write(void)
{
  struct file *f;
  uint64 addr, count;
  argaddr(1, &addr);
  argaddr(2, &count);
  if (argfd(0, 0, &f) < 0 || !f->writable) return -9;
  if (count > 0x7ffff000ULL) count = 0x7ffff000ULL;
  if (!count) return 0;
  if (addr > ~(uint64)0 - count) return -14;
  int n = filewrite(f, addr, (int)count);
  return n < 0 ? -5 : n == 0 ? -14 : n;
}

// Transfer file data directly into a pipe in bounded kernel buffers.
uint64
sys_linux_sendfile(void)
{
  int outfd, infd;
  uint64 offset_ptr, count;
  argint(0, &outfd); argint(1, &infd);
  argaddr(2, &offset_ptr); argaddr(3, &count);
  struct file *out, *in;
  if (argfd(0, 0, &out) < 0 || argfd(1, 0, &in) < 0 ||
      !out->writable || !in->readable) return -9;
  if (out->type != FD_PIPE ||
      (in->type != FD_EXT4 && in->type != FD_INODE)) return -22;
  if (count > 0x7ffff000ULL) count = 0x7ffff000ULL;
  if (!count) return 0;
  uint64 pos = in->off;
  if (offset_ptr) {
    if (copyin(myproc()->pagetable, myproc()->sz,
               (char *)&pos, offset_ptr, sizeof(pos)) < 0) return -14;
  }
  if (pos > 0xffffffffULL) return -22;
  char *data = kalloc(), *scratch = kalloc();
  if (!data || !scratch) {
    if (data) kfree(data);
    if (scratch) kfree(scratch);
    return -12;
  }
  uint64 done = 0;
  int error = 0;
  while (done < count) {
    uint chunk = count - done < PGSIZE ? count - done : PGSIZE;
    uint actual = 0;
    if (in->type == FD_EXT4) {
      acquiresleep(&in->ext4_lock);
      error = ext4_ro_pread(&in->ext4_volume, &in->ext4_inode,
                            pos, data, chunk, scratch, &actual);
      releasesleep(&in->ext4_lock);
    } else {
      ilock(in->ip);
      int n = readi(in->ip, 0, (uint64)data, pos, chunk);
      iunlock(in->ip);
      if (n < 0) error = -1;
      else actual = n;
    }
    if (error || !actual) break;
    int n = pipewrite_kernel(out->pipe, data, actual);
    if (n < 0) { error = -1; break; }
    done += n;
    pos += n;
    if ((uint)n < actual || actual < chunk) break;
  }
  kfree(data); kfree(scratch);
  if (offset_ptr) {
    if (copyout(myproc()->pagetable, myproc()->sz,
                offset_ptr, (char *)&pos, sizeof(pos)) < 0)
      return done ? done : -14;
  } else in->off = pos;
  return done ? done : error ? -5 : 0;
}

struct linux_pollfd { int fd; short events, revents; };
uint64
sys_linux_ppoll(void)
{
  uint64 ptr, nfds, timeout, sigmask;
  argaddr(0, &ptr); argaddr(1, &nfds);
  argaddr(2, &timeout); argaddr(3, &sigmask);
  if (nfds != 1 || timeout || sigmask) return -38;
  struct proc *p = myproc();
  struct linux_pollfd poll;
  if (copyin(p->pagetable, p->sz, (char *)&poll, ptr, sizeof(poll)) < 0)
    return -14;
  if (poll.fd < 0 || poll.fd >= NOFILE || !p->ofile[poll.fd]) {
    poll.revents = 0x20; // POLLNVAL
  } else {
    struct file *f = p->ofile[poll.fd];
    if (f->type != FD_PIPE || !(poll.events & 1)) return -38;
    int ready = pipepoll_read(f->pipe);
    if (ready < 0) return -4;
    poll.revents = ready;
  }
  if (copyout(p->pagetable, p->sz, ptr, (char *)&poll, sizeof(poll)) < 0)
    return -14;
  return poll.revents ? 1 : 0;
}

// Linux iovec 是两个 64 位字段；先复制并验证所有描述符再产生输出。
struct linux_iovec {
  uint64 base;
  uint64 len;
};

uint64
sys_linux_writev(void)
{
  struct proc *p = myproc();
  struct file *f;
  struct linux_iovec *pages[4] = {0};
  uint64 addr, sum = 0, done = 0;
  int count, allocated = 0;
  long result = 0;
  argaddr(1, &addr);
  argint(2, &count);
  if (argfd(0, 0, &f) < 0 || !f->writable)
    return -9; // EBADF
  if (count < 0 || count > 1024)
    return -22; // EINVAL
  if (count == 0)
    return 0;
  // 文件和管道的错误与部分写语义尚未统一，不能假装完整支持。
  if (f->type != FD_DEVICE || f->major != CONSOLE)
    return -38; // ENOSYS
  if (addr > ~(uint64)0 - (uint64)count * sizeof(struct linux_iovec))
    return -14; // EFAULT
  for (int i = 0; i < count; i++) {
    int page = i / (PGSIZE / sizeof(struct linux_iovec));
    int slot = i % (PGSIZE / sizeof(struct linux_iovec));
    if (!pages[page]) {
      pages[page] = (struct linux_iovec *)kalloc();
      if (!pages[page]) { result = -12; goto out; } // ENOMEM
      allocated++;
    }
    struct linux_iovec *v = &pages[page][slot];
    if (copyin(p->pagetable, p->sz, (char *)v,
               addr + (uint64)i * sizeof(*v), sizeof(*v)) < 0) {
      result = -14; goto out;
    }
    if (v->len > 0x7fffffffffffffffULL - sum) {
      result = -22; goto out;
    }
    sum += v->len;
  }
  // Linux 将单次读写限制在 MAX_RW_COUNT，超过时返回实际写入量。
  if (sum > 0x7ffff000ULL)
    sum = 0x7ffff000ULL;
  for (int i = 0; i < count && done < sum; i++) {
    struct linux_iovec *v = &pages[i / (PGSIZE / sizeof(*v))]
                                  [i % (PGSIZE / sizeof(*v))];
    uint64 len = v->len < sum - done ? v->len : sum - done;
    if (!len)
      continue;
    if (v->base > ~(uint64)0 - len) {
      result = done ? (long)done : -14; goto out;
    }
    int n = filewrite(f, v->base, (int)len);
    if (n <= 0) {
      result = done ? (long)done : (n == 0 ? -14 : -5); // EFAULT/EIO
      goto out;
    }
    done += n;
    if ((uint64)n != len)
      break;
  }
  result = done;
out:
  for (int i = 0; i < allocated; i++)
    kfree(pages[i]);
  return result;
}

uint64
sys_close(void)
{
  int fd;
  struct file *f;

  if (argfd(0, &fd, &f) < 0)
    return -1;
  myproc()->ofile[fd] = 0;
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

static int linux_file_stat(struct file *f,struct linux_stat *st)
{
  memset(st,0,sizeof(*st));
  if (f->type == FD_EXT4) {
    struct ext4_ro_inode *in = &f->ext4_inode;
    st->dev = 2; st->ino = in->number; st->mode = in->mode; st->nlink = in->links;
    st->uid = in->uid; st->gid = in->gid; st->size = in->size;
    st->blksize = 4096; st->blocks = in->blocks;
    st->atime = in->atime; st->mtime = in->mtime; st->ctime = in->ctime;
  } else if (f->type == FD_INODE || f->type == FD_DEVICE) {
    ilock(f->ip);
    st->dev = f->ip->dev; st->ino = f->ip->inum; st->nlink = f->ip->nlink;
    st->mode = (f->ip->type == T_DIR ? 0040000 :
               f->ip->type == T_DEVICE ? 0020000 : 0100000) | 0777;
    st->size = f->ip->size; st->blksize = BSIZE;
    st->blocks = (f->ip->size + 511) / 512;
    iunlock(f->ip);
  } else if (f->type == FD_PIPE) {
    st->mode = 0010000 | 0600; st->nlink = 1; st->blksize = PGSIZE;
  } else return -9;
  return 0;
}
uint64 sys_linux_fstat(void)
{
  struct file *f;uint64 addr;argaddr(1,&addr);
  if(argfd(0,0,&f)<0)return -9;
  struct linux_stat st;int rc=linux_file_stat(f,&st);if(rc)return rc;
  struct proc *p=myproc();
  return copyout(p->pagetable,p->sz,addr,(char *)&st,sizeof(st))<0?-14:0;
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
uint64 sys_linux_statx(void)
{
  int dirfd,flags,mask;uint64 address;char input[MAXPATH],path[MAXPATH];
  argint(0,&dirfd);argint(2,&flags);argint(3,&mask);argaddr(4,&address);
  if(flags&~(0x100|0x800|0x1000|0x6000) || (flags&0x6000)==0x6000 || (uint)mask&0x80000000U)return -22;
  if(flags&(0x100|0x2000))return -95;
  if(argstr(1,input,sizeof(input))<0)return -14;
  struct linux_stat st;int rc,external=0;
  if(!input[0]) {
    struct proc *p=myproc();
    if(!(flags&0x1000))return -2;
    if(dirfd<0 || dirfd>=NOFILE || !p->ofile[dirfd])return -9;
    struct file *f=p->ofile[dirfd];external=f->type==FD_EXT4;
    rc=linux_file_stat(f,&st);
  } else {
    rc=linux_resolve_at(dirfd,input,path);if(rc)return rc;
    struct file metadata;memset(&metadata,0,sizeof(metadata));
    begin_op();
    struct inode *ip=linux_overlay_compatible(path)?namei(path):0;
    if(ip){metadata.type=FD_INODE;metadata.ip=ip;}
    else {
      metadata.type=FD_EXT4;external=1;
      rc=linux_ext4_open(path,&metadata.ext4_volume,&metadata.ext4_inode);
      if(rc){end_op();return -2;}
    }
    rc=linux_file_stat(&metadata,&st);
    if(ip)iput(ip);
    end_op();
  }
  if(rc)return rc;
  struct linux_statx sx;memset(&sx,0,sizeof(sx));
  sx.mask=external?0x7ff:0x71f;sx.blksize=st.blksize;
  sx.nlink=st.nlink;sx.uid=st.uid;sx.gid=st.gid;sx.mode=st.mode;
  sx.ino=st.ino;sx.size=st.size;sx.blocks=st.blocks;
  sx.atime.sec=st.atime;sx.mtime.sec=st.mtime;sx.ctime.sec=st.ctime;
  sx.dev_minor=st.dev;
  struct proc *p=myproc();
  return copyout(p->pagetable,p->sz,address,(char *)&sx,sizeof(sx))<0?-14:0;
}

uint64
sys_fstat(void)
{
  struct file *f;
  uint64 st; // user pointer to struct stat

  argaddr(1, &st);
  if (argfd(0, 0, &f) < 0)
    return -1;
  return filestat(f, st);
}

// Create the path new as a link to the same inode as old.
uint64
sys_link(void)
{
  char name[DIRSIZ], new[MAXPATH], old[MAXPATH];
  struct inode *dp, *ip;

  if (argstr(0, old, MAXPATH) < 0 || argstr(1, new, MAXPATH) < 0)
    return -1;

  begin_op();
  if ((ip = namei(old)) == 0) {
    end_op();
    return -1;
  }

  ilock(ip);
  if (ip->type == T_DIR) {
    iunlockput(ip);
    end_op();
    return -1;
  }

  if (ip->nlink >= NLINK_MAX) {
    iunlockput(ip);
    end_op();
    return -1;
  }

  ip->nlink++;
  iupdate(ip);
  iunlock(ip);

  if ((dp = nameiparent(new, name)) == 0)
    goto bad;
  ilock(dp);
  // dp may have been unlinked while we resolved it; linking into an
  // orphaned directory leaks ip (itrunc discards the record without
  // dropping ip->nlink).  create() has the same guard.
  if (dp->nlink == 0) {
    iunlockput(dp);
    goto bad;
  }
  if (dp->dev != ip->dev || dirlink(dp, name, ip->inum) < 0) {
    iunlockput(dp);
    goto bad;
  }
  iunlockput(dp);
  iput(ip);

  end_op();

  return 0;

bad:
  ilock(ip);
  ip->nlink--;
  iupdate(ip);
  iunlockput(ip);
  end_op();
  return -1;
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

uint64
sys_unlink(void)
{
  char path[MAXPATH];
  if (argstr(0, path, sizeof(path)) < 0) return -1;
  return unlink_path(path, -1);
}

uint64
sys_linux_unlinkat(void)
{
  char input[MAXPATH], path[MAXPATH];
  int dirfd, flags;
  argint(0, &dirfd); argint(2, &flags);
  if (flags & ~0x200) return -22;
  if (argstr(1, input, sizeof(input)) < 0) return -14;
  int rc = linux_resolve_at(dirfd, input, path);
  if (rc) return rc;
  struct ext4_ro_volume volume;
  struct ext4_ro_inode inode;
  if (linux_ext4_open(path, &volume, &inode) == 0) return -30;
  if (!linux_overlay_compatible(path)) return -36;
  rc = unlink_path(path, flags);
  return rc == -1 ? -2 : rc;
}

static struct inode *
create(char *path, short type, short major, short minor)
{
  struct inode *ip, *dp;
  char name[DIRSIZ];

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
    if (type == T_FILE && (ip->type == T_FILE || ip->type == T_DEVICE))
      return ip;
    iunlockput(ip);
    return 0;
  }

  if ((ip = ialloc(dp->dev, type)) == 0) {
    iunlockput(dp);
    return 0;
  }

  ilock(ip);
  ip->major = major;
  ip->minor = minor;
  ip->nlink = 1;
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

// Materialise directory ancestors in the writable xv6 overlay, after the
// corresponding directory was validated in the read-only image.
static int
linux_overlay_dirs(char *path)
{
  char work[MAXPATH];
  safestrcpy(work, path, sizeof(work));
  for (char *s = work + 1;; s++) {
    if (*s != '/' && *s != 0) continue;
    char saved = *s;
    *s = 0;
    struct inode *ip = namei(work);
    if (!ip) {
      ip = create(work, T_DIR, 0, 0);
      if (!ip) return -1;
    } else {
      ilock(ip);
      if (ip->type != T_DIR) {
        iunlockput(ip);
        return -1;
      }
    }
    iunlockput(ip);
    *s = saved;
    if (!saved) break;
  }
  return 0;
}

uint64
sys_linux_chdir(void)
{
  char input[MAXPATH], path[MAXPATH];
  struct ext4_ro_volume volume;
  struct ext4_ro_inode inode;
  if (argstr(0, input, sizeof(input)) < 0) return -14;
  int rc = linux_abspath(input, path);
  if (rc) return rc;
  if (!linux_overlay_compatible(path)) return -36;
  begin_op();
  struct inode *ip = namei(path);
  if (ip) {
    ilock(ip);
    int isdir = ip->type == T_DIR;
    iunlockput(ip);
    if (!isdir) { end_op(); return -20; }
  } else {
    rc = linux_ext4_open(path, &volume, &inode);
    if (rc || (inode.mode & 0xf000U) != 0x4000U) {
      end_op();
      return rc ? -2 : -20;
    }
    if (linux_overlay_dirs(path) < 0) { end_op(); return -5; }
  }
  end_op();
  safestrcpy(myproc()->linux_cwd, path, MAXPATH);
  return 0;
}

uint64
sys_linux_mkdirat(void)
{
  char input[MAXPATH], path[MAXPATH];
  int dirfd;
  struct ext4_ro_volume volume;
  struct ext4_ro_inode inode;
  argint(0, &dirfd);
  if (argstr(1, input, sizeof(input)) < 0) return -14;
  int rc = linux_resolve_at(dirfd, input, path);
  if (rc) return rc;
  if (!linux_overlay_compatible(path)) return -36;
  begin_op();
  struct inode *ip = namei(path);
  if (ip) { iput(ip); end_op(); return -17; }
  if (linux_ext4_open(path, &volume, &inode) == 0) { end_op(); return -17; }
  ip = create(path, T_DIR, 0, 0);
  if (!ip) { end_op(); return -2; }
  iunlockput(ip);
  end_op();
  return 0;
}

uint64
sys_linux_getcwd(void)
{
  uint64 addr, size;
  argaddr(0, &addr); argaddr(1, &size);
  struct proc *p = myproc();
  uint len = strlen(p->linux_cwd) + 1;
  if (size < len) return -34;
  if (copyout(p->pagetable, p->sz, addr, p->linux_cwd, len) < 0) return -14;
  return len;
}

uint64
sys_linux_openat(void)
{
  char input[MAXPATH], path[MAXPATH];
  int dirfd, flags;
  struct file *f;
  struct inode *ip;
  struct ext4_ro_volume volume;
  struct ext4_ro_inode inode;
  argint(0, &dirfd); argint(2, &flags);
  if (argstr(1, input, sizeof(input)) < 0) return -14;
  int rc = linux_resolve_at(dirfd, input, path);
  if (rc) return rc;
  // O_RDONLY/O_WRONLY/O_RDWR, O_CREAT, O_EXCL, O_TRUNC, O_DIRECTORY.
  if ((flags & ~0x982c3) || (flags & 3) == 3) return -22;
  int mode = flags & 3;
  int create_flag = flags & 0x40;
  int exclusive = flags & 0x80;
  int trunc = flags & 0x200;
  if (trunc && !mode) return -22;
  int overlay_ok = linux_overlay_compatible(path);
  begin_op();
  ip = overlay_ok ? namei(path) : 0;
  int ext_rc = ip ? EXT4_RO_NOT_FOUND : linux_ext4_open(path, &volume, &inode);
  if (create_flag && exclusive && (ip || !ext_rc)) {
    if (ip) iput(ip);
    end_op(); return -17;
  }
  if (!ip && !ext_rc && (inode.mode & 0xf000U) == 0x4000U && !mode && overlay_ok) {
    if (linux_overlay_dirs(path) < 0 || !(ip = namei(path))) {
      end_op(); return -5;
    }
  }
  if (!ip && !ext_rc && mode && !trunc) {
    end_op(); return -30; // copy-up is not yet supported
  }
  if (!ip && (ext_rc || (mode && trunc))) {
    if (!create_flag && ext_rc) { end_op(); return -2; }
    if (!overlay_ok) { end_op(); return -36; }
    ip = create(path, T_FILE, 0, 0);
    if (!ip) { end_op(); return -2; }
  } else if (ip) {
    ilock(ip);
  }
  if (ip && ip->type == T_DIR && mode) {
    iunlockput(ip); end_op(); return -21;
  }
  if (ip && ip->type == T_DIR && ext_rc != 0)
    ext_rc = linux_ext4_open(path, &volume, &inode);
  if (ip && (flags & 0x10000) && ip->type != T_DIR) {
    iunlockput(ip); end_op(); return -20;
  }
  if (!ip && (flags & 0x10000) && (inode.mode & 0xf000U) != 0x4000U) {
    end_op(); return -20;
  }
  if (!ip && (inode.mode & 0xf000U) != 0x8000U &&
      (inode.mode & 0xf000U) != 0x4000U) {
    end_op(); return -95;
  }
  if (!ip && inode.size > 0xffffffffULL) { end_op(); return -95; }
  if (!(f = filealloc())) {
    if (ip) iunlockput(ip);
    end_op(); return -23;
  }
  int fd = fdalloc(f);
  if (fd < 0) {
    fileclose(f);
    if (ip) iunlockput(ip);
    end_op(); return -24;
  }
  f->off = 0;
  safestrcpy(f->linux_path, path, sizeof(f->linux_path));
  f->readable = mode != 1;
  f->writable = mode != 0;
  if (ip && ip->type == T_DIR && !ext_rc && (inode.mode & 0xf000U) == 0x4000U) {
    f->ext4_dir_valid = 1;
    f->ext4_volume = volume;
    f->ext4_inode = inode;
  }
  if (ip) {
    f->ip = ip;
    if (ip->type == T_DEVICE) { f->type = FD_DEVICE; f->major = ip->major; }
    else f->type = FD_INODE;
    if (trunc && ip->type == T_FILE) itrunc(ip);
    iunlock(ip);
  } else {
    f->type = FD_EXT4;
    f->ext4_volume = volume;
    f->ext4_inode = inode;
  }
  end_op();
  return fd;
}

uint64
sys_open(void)
{
  char path[MAXPATH];
  int fd, omode;
  struct file *f;
  struct inode *ip;
  int n;

  argint(1, &omode);
  if ((n = argstr(0, path, MAXPATH)) < 0)
    return -1;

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

  if (ip->type == T_DEVICE && (ip->major < 0 || ip->major >= NDEV)) {
    iunlockput(ip);
    end_op();
    return -1;
  }

  if ((f = filealloc()) == 0 || (fd = fdalloc(f)) < 0) {
    if (f)
      fileclose(f);
    iunlockput(ip);
    end_op();
    return -1;
  }

  if (ip->type == T_DEVICE) {
    f->type = FD_DEVICE;
    f->major = ip->major;
  } else {
    f->type = FD_INODE;
    f->off = 0;
  }
  f->ip = ip;
  f->readable = !(omode & O_WRONLY);
  f->writable = (omode & O_WRONLY) || (omode & O_RDWR);

  if ((omode & O_TRUNC) && ip->type == T_FILE) {
    itrunc(ip);
  }

  iunlock(ip);
  end_op();

  return fd;
}

uint64
sys_mkdir(void)
{
  char path[MAXPATH];
  struct inode *ip;

  begin_op();
  if (argstr(0, path, MAXPATH) < 0 || (ip = create(path, T_DIR, 0, 0)) == 0) {
    end_op();
    return -1;
  }
  iunlockput(ip);
  end_op();
  return 0;
}

uint64
sys_mknod(void)
{
  struct inode *ip;
  char path[MAXPATH];
  int major, minor;

  begin_op();
  argint(1, &major);
  argint(2, &minor);
  if ((argstr(0, path, MAXPATH)) < 0 ||
      (ip = create(path, T_DEVICE, major, minor)) == 0) {
    end_op();
    return -1;
  }
  iunlockput(ip);
  end_op();
  return 0;
}

uint64
sys_chdir(void)
{
  char path[MAXPATH];
  struct inode *ip;
  struct proc *p = myproc();

  begin_op();
  if (argstr(0, path, MAXPATH) < 0 || (ip = namei(path)) == 0) {
    end_op();
    return -1;
  }
  ilock(ip);
  if (ip->type != T_DIR) {
    iunlockput(ip);
    end_op();
    return -1;
  }
  iunlock(ip);
  iput(p->cwd);
  end_op();
  p->cwd = ip;
  return 0;
}

static uint64
exec_common(int with_env)
{
  char path[MAXPATH], *argv[MAXARG], *envp[MAXARG];
  int i;
  uint64 uargv, uenvp = 0, uarg;

  argaddr(1, &uargv);
  if (with_env)
    argaddr(2, &uenvp);
  if (argstr(0, path, MAXPATH) < 0) {
    return -1;
  }
  memset(argv, 0, sizeof(argv));
  memset(envp, 0, sizeof(envp));
  for (i = 0;; i++) {
    if (i >= NELEM(argv)) {
      goto bad;
    }
    if (uargv > ~(uint64)0 - sizeof(uint64) * i ||
        fetchaddr(uargv + sizeof(uint64) * i, (uint64 *)&uarg) < 0) {
      goto bad;
    }
    if (uarg == 0) {
      argv[i] = 0;
      break;
    }
    argv[i] = kalloc();
    if (argv[i] == 0)
      goto bad;
    if (fetchstr(uarg, argv[i], PGSIZE) < 0)
      goto bad;
  }

  if (uenvp) {
    for (i = 0;; i++) {
      if (i >= NELEM(envp) || uenvp > ~(uint64)0 - sizeof(uint64) * i ||
          fetchaddr(uenvp + sizeof(uint64) * i, &uarg) < 0)
        goto bad;
      if (uarg == 0)
        break;
      envp[i] = kalloc();
      if (envp[i] == 0 || fetchstr(uarg, envp[i], PGSIZE) < 0)
        goto bad;
    }
  }
  char absolute[MAXPATH];
  char *exec_path = path;
  if (myproc()->syscall_abi == ABI_LINUX) {
    if (linux_abspath(path, absolute) < 0) goto bad;
    exec_path = absolute;
  }
  int ret = kexec(exec_path, argv, envp);
  for (i = 0; i < NELEM(argv) && argv[i]; i++)
    kfree(argv[i]);
  for (i = 0; i < NELEM(envp) && envp[i]; i++)
    kfree(envp[i]);
  return ret;

bad:
  for (i = 0; i < NELEM(argv) && argv[i]; i++)
    kfree(argv[i]);
  for (i = 0; i < NELEM(envp) && envp[i]; i++)
    kfree(envp[i]);
  return -1;
}

uint64
sys_exec(void)
{
  return exec_common(0);
}

uint64
sys_execve(void)
{
  return exec_common(1);
}

uint64
sys_linux_execve(void)
{
  long rc = exec_common(1);
  return rc < 0 ? -2 : rc;
}

uint64
sys_pipe(void)
{
  uint64 fdarray; // user pointer to array of two integers
  struct file *rf, *wf;
  int fd0, fd1;
  struct proc *p = myproc();

  argaddr(0, &fdarray);
  if (pipealloc(&rf, &wf) < 0)
    return -1;
  fd0 = -1;
  if ((fd0 = fdalloc(rf)) < 0 || (fd1 = fdalloc(wf)) < 0) {
    if (fd0 >= 0)
      p->ofile[fd0] = 0;
    fileclose(rf);
    fileclose(wf);
    return -1;
  }
  if (copyout(p->pagetable, p->sz, fdarray, (char *)&fd0, sizeof(fd0)) < 0 ||
      copyout(p->pagetable, p->sz, fdarray + sizeof(fd0), (char *)&fd1,
              sizeof(fd1)) < 0) {
    p->ofile[fd0] = 0;
    p->ofile[fd1] = 0;
    fileclose(rf);
    fileclose(wf);
    return -1;
  }
  return 0;
}

uint64
sys_linux_pipe2(void)
{
  int flags;
  argint(1, &flags);
  if (flags) return -22;
  return (long)sys_pipe() < 0 ? -24 : 0;
}

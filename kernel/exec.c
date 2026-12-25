#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "arch.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "elf.h"
#include "sleeplock.h"
#include "fs.h"
#include "stat.h"
#include "file.h"
#include "ext4_ro.h"
#include "virtio_ro.h"
#include "linux_mount.h"
#include "linux_dac.h"
#include "linux_system.h"
#include "futex.h"
#include "page.h"
#include "disk.h"
#include "fcntl.h"

struct execfile {
  struct inode *ip;
  struct file *rw;
  int native_op;
  struct ext4_ro_volume volume;
  struct ext4_ro_inode inode;
  union {
    void *scratch;  // Owned by the read-only ext4 handle.
    uchar *prefix;  // Borrowed while a writable-ext4 object is exec-pinned.
  };
  uint prefix_len;
  uint64 size;
  char path[MAXPATH]; // Display name only; native/EXT4 identity is held above.
};

// Canonical Linux paths only. Check virtual backends before reserving native
// log space: FAT unmount may acquire that space while holding its I/O lock.
static int
exec_backend_check(char *path, int nofollow)
{
  if (!strncmp(path, "/proc", 5) && (!path[5] || path[5] == '/')) {
    int kind, pid, rc = linux_proc_lookup(path, &kind, &pid);
    if (rc) return rc;
    if (nofollow && (kind == PROC_EXE || kind == PROC_SELF)) return -40;
    return kind == PROC_EXE ? 0 : -13;
  }
  struct linux_mount *mount;
  struct fat16_node node;
  int fat = linux_fat_lookup(path, &mount, &node);
  if (fat != 1) {
    if (!fat) linux_mount_put(mount);
    return fat ? fat : -13;
  }
  return 0;
}

static int
execfile_readable(const struct execfile *f, const struct linux_dac_cred *cred)
{
  if (cred->caps & (LINUX_CAP_DAC_OVERRIDE | LINUX_CAP_DAC_READ_SEARCH)) return 1;
  if (f->ip)
    return !linux_dac_permission(cred, f->ip->uid, f->ip->gid, 0100000U | f->ip->mode,
                                 LINUX_DAC_READ);
  if (f->rw) {
    struct ext4_rw_stat stat;
    return !ext4_rw_stat(f->rw, &stat) &&
           !linux_dac_permission(cred, stat.uid, stat.gid, stat.mode, LINUX_DAC_READ);
  }
  return !linux_dac_permission(cred, f->inode.uid, f->inode.gid, f->inode.mode, LINUX_DAC_READ);
}

// A held file identifies the object even if its name has been removed or
// replaced. The returned execfile owns its own storage and write exclusion.
static int
execopen_file(struct execfile *f, struct file *source, int from_fd, const struct linux_dac_cred *cred)
{
  filegetpath(source, f->path);
  if (source->type == FD_EXT4_RW) {
    struct file *rw = from_fd ? filealloc() : filedup(source);
    if (!rw) return -23;
    struct ext4_rw_stat st;
    int rc = from_fd ? ext4_rw_exec_from_fd(source, rw, cred) : ext4_rw_exec_pin(rw, cred);
    if (!rc) rc = ext4_rw_stat(rw, &st);
    if (!rc && st.size > 0xffffffffULL) rc = -27;
    if (rc) {
      fileclose(rw);
      return rc;
    }
    f->rw = rw;
    f->size = st.size;
    return 0;
  }
  if (source->type == FD_INODE) {
    if (from_fd && source->writable) return -26;
    begin_op();
    struct inode *ip = idup(source->ip);
    ilock(ip);
    int rc = 0;
    if (ip->type == T_SYMLINK) rc = -40;
    else if (ip->type != T_FILE) rc = -13;
    else rc = linux_dac_exec_permission(cred, ip->uid, ip->gid, 0100000U | ip->mode);
    if (rc) {
      iunlockput(ip);
      end_op();
      return rc;
    }
    f->ip = ip;
    f->native_op = 1;
    f->size = ip->size;
    return 0;
  }
  if (source->type == FD_PROC &&
      (source->special_kind == PROC_EXE || source->special_kind == PROC_SELF))
    return -40;
  if (source->type != FD_EXT4) return -13;
  uint mode = source->ext4_inode.mode;
  if ((mode & 0170000) == 0120000) return -40;
  int rc = linux_dac_exec_permission(cred, source->ext4_inode.uid, source->ext4_inode.gid, mode);
  if (rc) return rc;
  if (source->ext4_inode.size > 0xffffffffULL) return -27;
  if (!(f->scratch = kalloc())) return -12;
  f->volume = source->ext4_volume;
  f->inode = source->ext4_inode;
  f->size = f->inode.size;
  return 0;
}

static int
execopen(struct execfile *f, char *path, int nofollow, const struct linux_dac_cred *cred)
{
  memset(f, 0, sizeof(*f));
  if (!strncmp(path, "/proc", 5) && (!path[5] || path[5] == '/')) {
    int kind, pid, rc = linux_proc_lookup(path, &kind, &pid);
    if (rc || kind != PROC_EXE) return rc ? rc : -13;
    struct file *source;
    rc = linux_proc_exe_get(pid, &source);
    if (rc) return rc;
    rc = execopen_file(f, source, 0, cred);
    fileclose(source);
    return rc;
  }
  if (path[0] == '/') safestrcpy(f->path, path, sizeof(f->path));
  if (path[0]=='/' && ext4_rw_covered(path)) {
    struct file *rw=filealloc();if(!rw)return -23;
    int rc=ext4_rw_open_path(path,0,0,rw);struct ext4_rw_stat st;
    if(!rc)rc=ext4_rw_exec_pin(rw,cred);
    if(!rc)rc=ext4_rw_stat(rw,&st);
    if(!rc && st.size>0xffffffffULL)rc=-27;
    if(rc){fileclose(rw);return rc==1?-2:rc;}
    f->rw=rw;f->size=st.size;return 0;
  }
  int linux_path = myproc()->syscall_abi == ABI_LINUX ||
                   strncmp(path, "/musl/", 6) == 0 ||
                   strncmp(path, "/glibc/", 7) == 0;
  if (!linux_path || linux_overlay_compatible(path)) {
    begin_op();f->native_op=1;f->ip=namei(path);
  }
  if (f->ip) {
    ilock(f->ip);
    int rc = f->ip->type == T_FILE ?
      linux_dac_exec_permission(cred, f->ip->uid, f->ip->gid, 0100000U | f->ip->mode) :
      (nofollow && f->ip->type == T_SYMLINK ? -40 : -13);
    if (rc) {
      iunlockput(f->ip);
      f->ip = 0;
      end_op();f->native_op=0;
      return rc;
    }
    f->size = f->ip->size;
    return 0;
  }
  if(f->native_op){end_op();f->native_op=0;}
  if (path[0] != '/') return -2;
  if (!virtio_ro_available()) return virtio_ro_present() ? -5 : -2;
  if (!(f->scratch = kalloc())) return -12;
  f->volume.read = virtio_ro_read;
  f->volume.capacity = virtio_ro_capacity();
  int rc = ext4_ro_geometry_read_scratch(virtio_ro_read, 0, f->volume.capacity,
                                       &f->volume.geometry, f->scratch);
  if (!rc) rc = ext4_ro_open(&f->volume, path, f->scratch, &f->inode);
  int error = 0;
  if (rc) {
    error = rc == EXT4_RO_NOT_FOUND ? -2 : rc == EXT4_RO_NOT_DIR ? -20 :
            rc == EXT4_RO_UNSUPPORTED ? -95 : -5;
  } else if (nofollow && (f->inode.mode & 0170000) == 0120000) {
    error = -40;
  } else {
    error = linux_dac_exec_permission(cred, f->inode.uid, f->inode.gid, f->inode.mode);
    if (!error && f->inode.size > 0xffffffffULL) error = -27;
  }
  if (error) {
    kfree(f->scratch);
    f->scratch = 0;
    return error;
  }
  f->size = f->inode.size;
  return 0;
}

// The candidate is allocated before any old-image mutation. A file reference
// pins native inode storage across unlink/rename; immutable ext4 keeps its real
// volume/inode. This consumes the existing NFILE budget, never an unbounded pool.
static struct file *
execpin(struct execfile *source)
{
  if(source->rw)return filedup(source->rw);
  struct file *pin = filealloc();
  if (!pin) return 0;
  if (source->ip) { pin->type = FD_INODE; pin->ip = idup(source->ip); }
  else {
    pin->type = FD_EXT4;
    pin->ext4_volume = source->volume;
    pin->ext4_inode = source->inode;
  }
  pin->readable = 1;
  safestrcpy(pin->linux_path, source->path, sizeof(pin->linux_path));
  return pin;
}

static void
execclose(struct execfile *f)
{
  if (f->ip) iunlockput(f->ip);
  if(f->native_op)end_op();
  if (f->rw) fileclose(f->rw);
  else if (f->scratch) kfree(f->scratch);
  f->ip = 0;
  f->native_op=0;f->rw=0;
  f->scratch = 0;
  f->prefix_len = 0;
}

static int
execread(struct execfile *f, uint64 dst, uint off, uint len)
{
  unsigned int actual;
  if (f->ip) return readi(f->ip, 0, dst, off, len);
  if (f->rw) {
    if (f->prefix_len && off <= f->prefix_len && len <= f->prefix_len - off) {
      memmove((void *)dst, f->prefix + off, len);
      return len;
    }
    if (f->prefix && !off && !f->prefix_len && len &&
        len <= DISK_SECTOR_SIZE && len <= f->size) {
      uint fill = f->size < DISK_SECTOR_SIZE ? f->size : DISK_SECTOR_SIZE;
      int received = ext4_rw_read_at(f->rw, 0, f->prefix, fill);
      if (received < 0) return received;
      uint copied = (uint)received < len ? (uint)received : len;
      memmove((void *)dst, f->prefix, copied);
      if ((uint)received == fill) f->prefix_len = fill;
      else f->prefix = 0;
      return copied;
    }
    return ext4_rw_read_at(f->rw, off, (void *)dst, len);
  }
  if (ext4_ro_pread(&f->volume, &f->inode, off, (void *)dst, len,
                    f->scratch, &actual)) return -1;
  return actual;
}

static int load_segment(pagetable_t, struct execfile *, const struct proghdr *,
                        uint64 *, int);
static int loadinterp(pagetable_t, char *, uint64 *, uint64 *, uint64 *, uchar *,
                      const struct linux_dac_cred *, int *);

#define EXEC_SCRIPT_LEVELS 4
#define EXEC_SCRIPT_HEADER 256
struct exec_script {
  char script[MAXPATH];
  char interpreter[MAXPATH];
  char resolved[MAXPATH];
  char line[EXEC_SCRIPT_HEADER];
};
struct exec_scripts {
  char *argv[MAXARG];
  uint depth;
  struct exec_script entry[EXEC_SCRIPT_LEVELS];
};
_Static_assert(sizeof(struct exec_scripts) <= PGSIZE, "bounded script argv storage");

// Retain each script's strings until the final image has copied argv. The
// optional remainder is one argument, including any internal spaces/tabs.
static int
script_args(struct exec_scripts *scripts, struct execfile *file,
            char *operand, char **argv)
{
  if (scripts->depth == EXEC_SCRIPT_LEVELS) return -40;
  struct exec_script *s = &scripts->entry[scripts->depth];
  uint size = file->size < EXEC_SCRIPT_HEADER ? file->size : EXEC_SCRIPT_HEADER;
  if (execread(file, (uint64)s->line, 0, size) != size) return -5;
  uint end = 0;
  while (end < size && s->line[end] != '\n') {
    if (!s->line[end]) return -8;
    end++;
  }
  // Do not execute a truncated interpreter or optional argument.
  if (end == size && size == EXEC_SCRIPT_HEADER) return -8;
  s->line[end] = 0;
  while (end && (s->line[end - 1] == ' ' || s->line[end - 1] == '\t'))
    s->line[--end] = 0;
  uint start = 2;
  while (start < end && (s->line[start] == ' ' || s->line[start] == '\t')) start++;
  uint stop = start;
  while (stop < end && s->line[stop] != ' ' && s->line[stop] != '\t') stop++;
  if (stop == start) return -8;
  if (stop - start >= MAXPATH || strlen(operand) >= MAXPATH) return -36;
  memmove(s->interpreter, s->line + start, stop - start);
  s->interpreter[stop - start] = 0;
  safestrcpy(s->script, operand, sizeof(s->script));
  while (stop < end && (s->line[stop] == ' ' || s->line[stop] == '\t')) stop++;
  char *optional = stop < end ? s->line + stop : 0;
  uint argc = 0;
  while (argc < MAXARG && argv[argc]) argc++;
  if (argc == MAXARG) return -7;
  uint tail = argc ? argc - 1 : 0, prefix = optional ? 3 : 2;
  if (prefix + tail >= MAXARG) return -7;
  if (!scripts->depth)
    for (uint i = 0; i <= argc; i++) scripts->argv[i] = argv[i];
  for (uint i = tail; i; i--) scripts->argv[prefix + i - 1] = scripts->argv[i];
  scripts->argv[0] = s->interpreter;
  if (optional) scripts->argv[1] = optional;
  scripts->argv[prefix - 1] = s->script;
  scripts->argv[prefix + tail] = 0;
  scripts->depth++;
  return 0;
}

// map ELF permissions to PTE permission bits.
int
flags2perm(int flags)
{
  int perm = 0;
  if (flags & 0x1)
    perm = PTE_X;
  if (flags & 0x2)
    perm |= PTE_W;
  return perm;
}

struct exec_at {
  struct file *source;
  int fd;
  int flags;
  int cloexec;
};

static void
execfd_operand(char *out, int fd, const char *path)
{
  char digits[12];
  uint n = 0;
  do {
    digits[n++] = '0' + fd % 10;
    fd /= 10;
  } while (fd);
  memmove(out, "/dev/fd/", 8);
  out += 8;
  while (n) *out++ = digits[--n];
  if (*path) *out++ = '/';
  safestrcpy(out, path, MAXPATH);
}

static int
exec_image(char *path, char **argv, char **envp, char *execfn, struct exec_at *at)
{
  char *s, *last;
  int i, nclosing = 0;
  uint64 argc, envc, sz = 0, sp;
  // Executable reads, including the interpreter, finish before argv/envp.
  union {
    uchar prefix[DISK_SECTOR_SIZE];
    struct {
      uint64 argv[MAXARG], envp[MAXARG];
    };
  } work;
  uint64 stackbase, off, phdr = 0, bias = 0, interp_base = 0, entry, new_a1 = 0;
  uint64 load_end = 0;
  uint stack_pages = USERSTACK;
  uint64 stack_bytes = USERSTACK * PGSIZE;
  int linux_stack = 0, entry_ok = 0, has_interp = 0, has_dynamic = 0;
  int error = -8;
  char interp[MAXPATH];
  struct elfhdr elf;
  enum syscall_abi new_abi;
  struct execfile file = {0};
  struct proghdr ph;
  pagetable_t pagetable = 0;
  struct mm_context *newmm = 0, *oldmm;
  int group_prepared = 0, old_vm_locked = 0;
  struct linux_sighand *new_sighand = 0;
  struct files_context *new_files = 0, *old_files;
  struct file **closing = 0;
  _Static_assert(NOFILE * sizeof(struct file *) <= PGSIZE,
                 "exec close list fits one page");
  struct proc *p = myproc();
  struct linux_dac_cred cred = linux_fs_dac_cred(p);
  int secure_exec = p->uids.real != p->uids.effective || p->gids.real != p->gids.effective;
  int forbid_dump = 0;
  struct exec_scripts *scripts = 0;
  struct file *new_exe = 0;
  char canonical[MAXPATH], fdname[MAXPATH + 1 + 12 + 8];

  linux_namespace_lock();
  int opened;
  if (at && at->source && !*path) {
    opened = execopen_file(&file, at->source, 1, &cred);
  } else {
    int nofollow = at && (at->flags & LINUX_AT_SYMLINK_NOFOLLOW);
    char *opened_path = path;
    opened = 0;
    if (at) {
      opened = at->source ?
        linux_resolve_from_fd_dac(at->source, path, canonical, !nofollow, &cred) :
        linux_resolve_at_dac(LINUX_AT_FDCWD, path, canonical, !nofollow, 0, &cred);
      opened_path = canonical;
    } else if (linux_dac_search_cred(&cred)) {
      // Search the original spelling and hold namespace identity until open.
      opened = linux_resolve_at_dac(LINUX_AT_FDCWD, path, canonical, 1, 0, &cred);
      opened_path = canonical;
      if (!opened && strncmp(canonical, "/proc/", 6)) execfn = canonical;
    } else if (path[0] != '/' && linux_abspath(path, canonical) == 0) {
      // A native path whose cwd cannot be represented still executes.
      opened_path = canonical;
    }
    if (!opened) opened = exec_backend_check(opened_path, nofollow);
    if (!opened) opened = execopen(&file, opened_path, nofollow, &cred);
  }
  linux_namespace_unlock();
  if (opened) return opened;

  if (at && at->source) {
    execfd_operand(fdname, at->fd, path);
    execfn = fdname;
  }
  char *operand = execfn;
  for (;;) {
    if (file.rw) file.prefix = work.prefix;
    uint size = file.size < sizeof(elf) ? file.size : sizeof(elf);
    if (size && execread(&file, (uint64)&elf, 0, size) != size) {
      error = -5;
      goto bad;
    }
    if (size < 2 || ((char *)&elf)[0] != '#' || ((char *)&elf)[1] != '!') break;
    if (at && at->source) {
      // A shebang interpreter must reopen /dev/fd/N or /dev/fd/N/path.
      // This kernel has no executable descriptor links at that path.
      error = at->cloexec ? -2 : -95;
      goto bad;
    }
    if (!scripts) {
      scripts = kalloc();
      if (!scripts) { error = -12; goto bad; }
      memset(scripts, 0, sizeof(*scripts));
    }
    int rc = script_args(scripts, &file, operand, argv);
    if (rc) { error = rc; goto bad; }
    struct exec_script *next = &scripts->entry[scripts->depth - 1];
    execclose(&file);
    linux_namespace_lock();
    rc = linux_resolve_at_dac(LINUX_AT_FDCWD, next->interpreter, next->resolved, 1, 0, &cred);
    if (!rc) rc = exec_backend_check(next->resolved, 0);
    if (rc) { linux_namespace_unlock(); error = rc; goto bad; }
    rc = execopen(&file, next->resolved, 0, &cred);
    linux_namespace_unlock();
    if (rc) { error = rc; goto bad; }
    path = next->resolved;
    operand = next->interpreter;
    argv = scripts->argv;
  }
  if (file.size < sizeof(elf)) goto bad;

  // Is this really an ELF file?
  if (elf.magic != ELF_MAGIC || elf.elf[0] != 2 || elf.elf[1] != 1 ||
      elf.elf[2] != 1 || (elf.type != 2 && elf.type != 3) ||
      elf.machine != ELF_MACHINE || elf.version != 1)
    goto bad;
  // readi 使用 uint 偏移；以 inode 的 uint 文件长度界定全部范围，
  // 先做减法检查，避免表长乘加溢出及隐式截断。
  if (elf.ehsize != sizeof(elf) || elf.phentsize != sizeof(ph) ||
      elf.phnum == 0 || elf.phoff > file.size ||
      elf.phnum > (file.size - elf.phoff) / sizeof(ph))
    goto bad;
  // 私有标记仅供 xv6 与旧测试；标准 SYSV/Linux ELF 明确使用 Linux ABI。
  if (elf.elf[3] == 0xff && elf.elf[4] == 1)
    new_abi = ABI_XV6;
  else if (elf.elf[3] == 0xff && elf.elf[4] == 2)
    new_abi = ABI_LINUX;
  else if ((elf.elf[3] == 0 || elf.elf[3] == 3) && elf.elf[4] == 0) {
    new_abi = ABI_LINUX;
    linux_stack = 1;
  } else
    goto bad;

  // Native user programs can invoke interfaces that have no Linux DAC gate.
  if (p->syscall_abi == ABI_LINUX && new_abi == ABI_XV6 &&
      (p->uids.real || p->uids.effective || p->uids.saved || p->uids.filesystem ||
       (p->caps.effective & LINUX_CAP_INITIAL) != LINUX_CAP_INITIAL)) {
    error = -13;
    goto bad;
  }

  if (elf.type == 3) {
    if (!linux_stack)
      goto bad;
    // Keep the existing fixed ET_DYN bias; sparse LOADs retain ELF addresses.
    bias = 0x200000;
  }
  uint64 user_top=new_abi==ABI_LINUX?SIGTRAMP:TF_BANK_BASE;
  if (elf.entry > user_top - bias)
    goto bad;
  entry = elf.entry + bias;

  if(linux_stack) {
    proc_signal_lock();stack_bytes=p->group->limits.stack.current;proc_signal_unlock();
    if(!stack_bytes){error=-7;goto bad;}
    // Preserve the Linux rlimit in the task group. The loader's reserved
    // stack is still bounded, including when the configured limit is infinity.
    uint64 stack_capacity = (uint64)LINUX_USERSTACK * PGSIZE;
    if (stack_bytes > stack_capacity) stack_bytes = stack_capacity;
    stack_pages=PGROUNDUP(stack_bytes)/PGSIZE;
  }
  if ((pagetable = proc_pagetable(p)) == 0) {
    error = -12;
    goto bad;
  }
  if(new_abi==ABI_LINUX &&
     mappages(pagetable,SIGTRAMP,PGSIZE,linux_signal_page(),PTE_R|PTE_X|PTE_U)<0) {
    error = -12;
    goto bad;
  }

  // Load program into memory.
  for (i = 0, off = elf.phoff; i < elf.phnum; i++, off += sizeof(ph)) {
    if (execread(&file, (uint64)&ph, (uint)off, sizeof(ph)) != sizeof(ph)) {
      error = -5;
      goto bad;
    }
    if (ph.type == ELF_PROG_INTERP) {
      if (!linux_stack || has_interp || ph.filesz < 2 ||
          ph.filesz > sizeof(interp) || ph.off > file.size ||
          ph.filesz > file.size - ph.off)
        goto bad;
      if (execread(&file, (uint64)interp, (uint)ph.off, (uint)ph.filesz) != ph.filesz) {
        error = -5;
        goto bad;
      }
      if (interp[0] != '/' || interp[ph.filesz - 1] != 0 ||
          strlen(interp) != ph.filesz - 1)
        goto bad;
      has_interp = 1;
      continue;
    }
    if (ph.type == ELF_PROG_DYNAMIC) {
      has_dynamic = 1;
      continue;
    }
    if (ph.type != ELF_PROG_LOAD)
      continue;
    // 文件段必须完整落在文件及 readi 的 32 位可表达范围内。
    if (ph.off > file.size || ph.filesz > file.size - ph.off ||
        ph.memsz < ph.filesz)
      goto bad;
    if (ph.vaddr > user_top - bias)
      goto bad;
    ph.vaddr += bias;
    // 为保护页与用户栈保留空间，避免加法溢出或越过用户空间。
    if (ph.vaddr > user_top - (stack_pages + 1) * PGSIZE ||
        ph.memsz > user_top - (stack_pages + 1) * PGSIZE - ph.vaddr)
      goto bad;
    if (!linux_stack && ph.vaddr % PGSIZE != 0)
      goto bad;
    if (linux_stack) {
      // 支持文件和虚拟地址同页偏移，但仍拒绝共享页和无序段。
      if (PGROUNDDOWN(ph.vaddr) < PGROUNDUP(load_end) ||
          ph.vaddr % PGSIZE != ph.off % PGSIZE ||
          (ph.align > 1 && ((ph.align & (ph.align - 1)) ||
                           ((ph.vaddr - ph.off) & (ph.align - 1)))))
        goto bad;
      uint64 table_size = (uint64)elf.phnum * sizeof(ph);
      if (elf.phoff >= ph.off && elf.phoff - ph.off <= ph.filesz &&
          table_size <= ph.filesz - (elf.phoff - ph.off))
        phdr = ph.vaddr + (elf.phoff - ph.off);
      if ((ph.flags & ELF_PROG_FLAG_EXEC) && entry >= ph.vaddr &&
          entry - ph.vaddr < ph.memsz)
        entry_ok = 1;
      load_end = ph.vaddr + ph.memsz;
      // An empty LOAD establishes no mapping or stack/heap high-water mark.
      if (!ph.memsz)
        continue;
    }
    int loaded = load_segment(pagetable, &file, &ph, &sz, linux_stack);
    if (loaded < 0) {
      error = loaded;
      goto bad;
    }
  }
  if ((linux_stack && (!phdr || !entry_ok)) ||
      (has_dynamic && !has_interp) || (elf.type == 3 && !has_interp))
    goto bad;
  if (new_abi == ABI_LINUX) forbid_dump = !execfile_readable(&file, &cred);
  new_exe = execpin(&file);
  if (!new_exe) { error = -23; goto bad; }
  execclose(&file);
  uint64 program_entry = entry;
  if (has_interp) {
    // The competition image places its glibc runtime under /glibc rather than
    // at root. This explicit image layout alias applies only to its test trees;
    // all other executable and interpreter paths retain exact lookup semantics.
    char *interp_path = interp;
    if ((strncmp(file.path, "/musl/", 6) == 0 ||
         strncmp(file.path, "/glibc/", 7) == 0) &&
        strncmp(interp, LINUX_INTERP, sizeof(LINUX_INTERP)) == 0)
      interp_path = LINUX_INTERP_IMAGE;
    // No inode or log reservation may span namespace/FAT path resolution.
    // resolve_from first copies its input, so interp may also be the output.
    linux_namespace_lock();
    int rc = linux_resolve_at_dac(LINUX_AT_FDCWD, interp_path, interp, 1, 0, &cred);
    if (!rc) rc = exec_backend_check(interp, 0);
    if (rc) { linux_namespace_unlock(); error = rc; goto bad; }
    rc = loadinterp(pagetable, interp, &sz, &interp_base, &entry, work.prefix, &cred, &forbid_dump);
    linux_namespace_unlock();
    if (rc < 0) {
      error = rc;
      goto bad;
    }
  }

  p = myproc();

  // Both ABIs keep the original guard and virtual stack bounds. Linux
  // commits only the pages used for argv, envp and auxv before publication.
  sz = PGROUNDUP(sz);
  uint64 stack_top = sz + (stack_pages + 1) * PGSIZE;
  uint64 initial_top = linux_stack ? sz + PGSIZE : stack_top;
  if (!uvmalloc(pagetable, sz, initial_top, PTE_W)) {
    error = -12;
    goto bad;
  }
  uvmclear(pagetable, sz);
  sz = stack_top;
  if (linux_stack && uvm_stack_reserve(pagetable, initial_top, stack_top)) {
    error = -12;
    goto bad;
  }
  int (*stack_copy)(pagetable_t, uint64, uint64, char *, uint64) =
    linux_stack ? uvm_stack_copyout : copyout;
  sp = sz;
  stackbase = sp - stack_bytes;

  // Copy argument strings into new stack, remember their
  // addresses in work.argv[].
  error = -7;
  for (argc = 0; argv[argc]; argc++) {
    if (argc >= MAXARG - 1) goto bad;
    sp -= strlen(argv[argc]) + 1;
    sp -= sp % 16; // riscv sp must be 16-byte aligned
    if (sp < stackbase)
      goto bad;
    if (stack_copy(pagetable, sz, sp, argv[argc], strlen(argv[argc]) + 1) < 0) {
      if (linux_stack) error = -12;
      goto bad;
    }
    work.argv[argc] = sp;
  }
  work.argv[argc] = 0;

  if (linux_stack) {
    for (envc = 0; envp[envc]; envc++) {
      if (envc >= MAXARG - 1)
        goto bad;
      sp -= strlen(envp[envc]) + 1;
      if (sp < stackbase) goto bad;
      if (uvm_stack_copyout(pagetable, sz, sp, envp[envc], strlen(envp[envc]) + 1) < 0) {
        error = -12;
        goto bad;
      }
      work.envp[envc] = sp;
    }
    sp -= strlen(execfn) + 1;
    if (sp < stackbase) goto bad;
    if (uvm_stack_copyout(pagetable, sz, sp, execfn, strlen(execfn) + 1) < 0) {
      error = -12;
      goto bad;
    }
    uint64 execfn = sp;
    // The kernel boot seed never enters userspace. Each attempt consumes a
    // fresh block, even if later stack construction or old-map writeback fails.
    uchar random[16];
    sp = (sp - sizeof(random)) & ~15ULL;
    if (sp < stackbase) goto bad;
    if (exec_random(random) < 0) { error = -5; goto bad; }
    int random_copy = uvm_stack_copyout(pagetable, sz, sp, (char *)random, sizeof(random));
    for (uint j = 0; j < sizeof(random); j++) ((volatile uchar *)random)[j] = 0;
    if (random_copy < 0) {
      error = -12;
      goto bad;
    }
    uint64 random_addr = sp;
    uint64 words[2 * MAXARG + 34];
    int n = 0;
    words[n++] = argc;
    for (i = 0; i < argc; i++) words[n++] = work.argv[i];
    words[n++] = 0;
    for (i = 0; i < envc; i++) words[n++] = work.envp[i];
    words[n++] = 0;
    words[n++] = 3; words[n++] = phdr;             // AT_PHDR
    words[n++] = 4; words[n++] = sizeof(ph);       // AT_PHENT
    words[n++] = 5; words[n++] = elf.phnum;        // AT_PHNUM
    words[n++] = 6; words[n++] = PGSIZE;           // AT_PAGESZ
    words[n++] = 7; words[n++] = interp_base;      // AT_BASE
    words[n++] = 9; words[n++] = program_entry;     // AT_ENTRY
    // Execute with the existing real and effective IDs; the saved IDs change
    // when the new image commits.
    words[n++] = 11; words[n++] = p->uids.real;    // AT_UID
    words[n++] = 12; words[n++] = p->uids.effective; // AT_EUID
    words[n++] = 13; words[n++] = p->gids.real;     // AT_GID
    words[n++] = 14; words[n++] = p->gids.effective; // AT_EGID
    words[n++] = 23; words[n++] = secure_exec;     // AT_SECURE
    words[n++] = 25; words[n++] = random_addr;      // AT_RANDOM (16 bytes)
    words[n++] = 31; words[n++] = execfn;          // AT_EXECFN
    words[n++] = 33; words[n++] = SIGTRAMP;         // AT_SYSINFO_EHDR
    words[n++] = 0; words[n++] = 0;                // AT_NULL
    sp = (sp - n * sizeof(uint64)) & ~15ULL;
    if (sp < stackbase) goto bad;
    if (uvm_stack_copyout(pagetable, sz, sp, (char *)words, n * sizeof(uint64)) < 0) {
      error = -12;
      goto bad;
    }
    new_a1 = 0;
  } else {
    // xv6 和旧私有探针沿用 a0/a1 入口约定。
    sp -= (argc + 1) * sizeof(uint64);
    sp -= sp % 16;
    if (sp < stackbase ||
        copyout(pagetable, sz, sp, (char *)work.argv, (argc + 1) * sizeof(uint64)) < 0)
      goto bad;
    new_a1 = sp;
  }

  // All fallible image construction is complete. A failed mapping writeback
  // leaves the old address space intact, and the new image is discarded.
  newmm = mm_alloc();
  if (!newmm) { error = -12; goto bad; }
  // Abort is cookie-checked and harmless when another exec owns the group.
  // Also unwind our preparation if a fatal request interrupts its wait.
  group_prepared = 1;
  error = proc_group_exec_prepare(p);
  if (error) goto bad;
  if (linux_signal_exec_prepare(p,&new_sighand) < 0) { error = -12; goto bad; }
  // Snapshot a shared descriptor table without changing its slots or flags.
  // Until all preparation succeeds, a failed exec still uses the old table.
  if (proc_files_exec_prepare(p, &new_files) < 0) { error = -12; goto bad; }
  // The descriptor limit also bounds this temporary list. Keep it off the
  // kernel stack while ext4 and interrupt handlers use their own frames.
  closing = kalloc();
  if (!closing) { error = -12; goto bad; }

  // Peers are parked at safe return boundaries before acquiring the VM
  // transaction: a peer may itself be completing a VM operation. The lock
  // also stabilizes VMA structure against independent groups sharing this mm.
  oldmm = p->mm;
  mm_vm_lock(oldmm);
  mm_user_pause(oldmm);
  old_vm_locked = 1;
  if (linux_mmap_exec_prepare(p) < 0) { error = -5; goto bad; }

  // This is the irreversible point. All errno-producing image/writeback work
  // has finished. Peers now perform real exit/clear-TID and retire off-CPU.
  int robust_tid = proc_tid(p); // de_thread can replace this visible TID.
  error = proc_group_exec_commit(p);
  if (error) goto bad;
  linux_wait_reset(p);
  p->set_child_tid = 0;
  linux_robust_exit(p, robust_tid);
  linux_clear_child_tid(p);
  linux_mmap_exec_release(p);

  push_off();
  old_files = proc_files_exec_commit(p, new_files);
  new_files = 0;
  linux_signal_exec(p, new_abi == ABI_LINUX, new_sighand);
  new_sighand = 0;

  // No fallible image work remains. Only detach slots here: last OFD release
  // may sleep, so defer it until the mm switch and live-count update finish.
  nclosing = proc_fdtake_cloexec(p, closing);

  // Save program name for debugging.
  for (last = s = execfn; *s; s++)
    if (*s == '/')
      last = s + 1;
  acquire(&p->lock);
  safestrcpy(p->name, last, sizeof(p->name));
  release(&p->lock);

  // Commit to the user image.
  p->trapframe->a1 = new_a1;
  arch_icache_sync();
  memset(p->trapframe->fregs, 0, sizeof(p->trapframe->fregs));
  p->trapframe->fcsr = 0;
  p->trapframe->fp_live = 0;
#if defined(__loongarch__)
  p->trapframe->fcc = 0;
#endif
  // A task's supervisor trapframe slot must leave the old shared table before
  // its proc slot can eventually be reused by another owner of that table.
  mm_trapframe_unmap(oldmm, proc_trapframe_va(p));
  aspace_leave(oldmm);
  aspace_init(newmm,pagetable);
  newmm->sz=sz;newmm->linux_brk_min=sz;newmm->linux_brk=sz;
  if(linux_stack)newmm->linux_stack_min=sz-(uint64)stack_pages*PGSIZE;
  mm_publish_vm(newmm,new_abi==ABI_LINUX);
  acquire(&p->lock);
  struct linux_uids ids = p->uids;
  struct linux_caps caps = p->caps;
  if (new_abi == ABI_LINUX) {
    linux_uids_exec(&ids, &caps);
    if (secure_exec || forbid_dump || p->uids.filesystem != ids.filesystem ||
        p->gids.filesystem != p->gids.effective)
      mm_set_dumpable(newmm, 0);
  } else {
    ids.saved = ids.filesystem = ids.effective;
  }
  if (p->uids.filesystem != ids.filesystem || p->gids.filesystem != p->gids.effective)
    p->parent_death_signal = 0;
  p->mm=newmm;
  // Publish the ABI, credentials and new address space together.
  p->syscall_abi=new_abi;
  p->gids.saved = p->gids.filesystem = p->gids.effective;
  p->uids = ids;
  p->caps = caps;
  release(&p->lock);
  aspace_enter(p->mm,p);
  newmm=0;
  p->trapframe->epc = entry;     // 动态程序先进入解释器
  p->trapframe->sp = sp;         // initial stack pointer
  pop_off();
  mm_user_resume(oldmm);
  mm_vm_unlock(oldmm);
  old_vm_locked = 0;
  mm_put(oldmm);
  proc_vfork_exec(p);
  for (i = 0; i < nclosing; i++) fileclose(closing[i]);
  kfree(closing);
  proc_files_exec_discard(old_files);
  struct file *old_exe = p->exe_file;
  p->exe_file = new_exe;
  new_exe = 0;
  if (old_exe) fileclose(old_exe);
  proc_group_exec_finish(p);
  group_prepared = 0;

  // syscall() writes this into the new image's a0. Standard ELF takes argc
  // from its stack; a0 is the optional rtld finalizer and must start null.
  // Native xv6 and old private Linux probes still pass argc/argv in a0/a1.
  // The new root already carried its final VM snapshot at publication.
  if (scripts) kfree(scripts);
  return linux_stack ? 0 : argc;

bad:
  if (old_vm_locked) {
    mm_user_resume(p->mm);
    mm_vm_unlock(p->mm);
  }
  if (group_prepared) proc_group_exec_abort(p);
  if (pagetable)
    uvmfree_final(pagetable, sz);
  if (newmm) { mm_live_put(newmm); mm_put(newmm); }
  linux_signal_exec_discard(new_sighand);
  execclose(&file);
  // Dropping the snapshot's last OFD references may sleep in inode teardown.
  proc_files_exec_discard(new_files);
  if (new_exe) fileclose(new_exe);
  if (closing) kfree(closing);
  if (scripts) kfree(scripts);
  return error;
}

// 在主程序之后加载独立解释器；execfile管理所选后端的事务/pin。
int
kexec(char *path, char **argv, char **envp, char *execfn)
{
  return exec_image(path, argv, envp, execfn, 0);
}

int
kexecat(int fd, char *path, char **argv, char **envp, int flags)
{
  if (!*path) {
    if (!(flags & LINUX_AT_EMPTY_PATH)) return -2;
    if (fd == LINUX_AT_FDCWD) return -13; // The current directory is not executable.
  }
  struct exec_at at = { .fd = fd, .flags = flags };
  if (*path != '/' && fd != LINUX_AT_FDCWD) {
    at.source = proc_fdget_cloexec(myproc(), fd, &at.cloexec);
    if (!at.source) return -9;
  }
  int rc = exec_image(path, argv, envp, path, &at);
  if (at.source) fileclose(at.source);
  return rc;
}

static int
loadinterp(pagetable_t pt, char *path, uint64 *sz, uint64 *base, uint64 *entry,
           uchar *prefix, const struct linux_dac_cred *cred, int *forbid_dump)
{
  struct execfile file = {0};
  struct elfhdr elf;
  struct proghdr ph;
  int found = 0, ok = -8;
  uint64 load_end = *sz;
  int rc = execopen(&file, path, 0, cred);
  if (rc < 0) return rc;
  if (!*forbid_dump) *forbid_dump = !execfile_readable(&file, cred);
  if (file.rw) file.prefix = prefix;
  if (file.size < sizeof(elf)) goto out;
  if (execread(&file, (uint64)&elf, 0, sizeof(elf)) != sizeof(elf)) {
    ok = -5;
    goto out;
  }
  if (elf.magic != ELF_MAGIC || elf.elf[0] != 2 || elf.elf[1] != 1 ||
      elf.elf[2] != 1 || (elf.elf[3] != 0 && elf.elf[3] != 3) ||
      elf.elf[4] != 0 || elf.type != 3 || elf.machine != ELF_MACHINE ||
      elf.version != 1 || elf.ehsize != sizeof(elf) ||
      elf.phentsize != sizeof(ph) || elf.phnum == 0 ||
      elf.phoff > file.size ||
      elf.phnum > (file.size - elf.phoff) / sizeof(ph))
    goto out;
  if (*sz > SIGTRAMP - 0x400000)
    goto out;
  *base = ((*sz + 0x1fffff) & ~0x1fffffULL) + 0x200000;
  if (elf.entry > SIGTRAMP - *base)
    goto out;
  *entry = *base + elf.entry;
  for (int i = 0; i < elf.phnum; i++) {
    uint64 off = elf.phoff + (uint64)i * sizeof(ph);
    if (execread(&file, (uint64)&ph, (uint)off, sizeof(ph)) != sizeof(ph)) {
      ok = -5;
      goto out;
    }
    if (ph.type == ELF_PROG_INTERP)
      goto out;
    if (ph.type != ELF_PROG_LOAD)
      continue;
    if (ph.off > file.size || ph.filesz > file.size - ph.off ||
        ph.memsz < ph.filesz || ph.vaddr > SIGTRAMP - *base)
      goto out;
    ph.vaddr += *base;
    if (ph.vaddr > SIGTRAMP - (LINUX_USERSTACK + 1) * PGSIZE ||
        ph.memsz > SIGTRAMP - (LINUX_USERSTACK + 1) * PGSIZE - ph.vaddr ||
        ph.vaddr % PGSIZE != ph.off % PGSIZE ||
        PGROUNDDOWN(ph.vaddr) < PGROUNDUP(load_end) ||
        (ph.align > 1 && ((ph.align & (ph.align - 1)) ||
                          ((ph.vaddr - ph.off) & (ph.align - 1)))))
      goto out;
    if ((ph.flags & ELF_PROG_FLAG_EXEC) && *entry >= ph.vaddr &&
        *entry - ph.vaddr < ph.memsz)
      found = 1;
    load_end = ph.vaddr + ph.memsz;
    if (!ph.memsz)
      continue;
    int loaded = load_segment(pt, &file, &ph, sz, 1);
    if (loaded < 0) {
      ok = loaded;
      goto out;
    }
  }
  if (found)
    ok = 0;
out:
  execclose(&file);
  return ok;
}

// Read a segment into private, unpublished pages.
static int loadseg(pagetable_t, uint64, struct execfile *, uint, uint);

static int
load_readonly_segment(pagetable_t root, struct execfile *file,
                      const struct proghdr *ph, uint64 *sz, int perm)
{
  uint64 data_end = ph->vaddr + ph->filesz;
  uint64 end = ph->vaddr + ph->memsz;
  for (uint64 va = PGROUNDDOWN(ph->vaddr); va < end; va += PGSIZE) {
    uint64 start = va < ph->vaddr ? ph->vaddr : va;
    uint64 limit = va + PGSIZE < data_end ? va + PGSIZE : data_end;
    uint64 bytes = limit > start ? limit - start : 0;
    uint64 offset = ph->off + start - ph->vaddr;
    void *page = 0;
    if (bytes == PGSIZE) {
      unsigned long long disk_offset;
      int rc = ext4_ro_data_block(&file->volume, &file->inode, offset,
                                   file->scratch, &disk_offset);
      if (!rc) rc = virtio_ro_get_page(disk_offset, &page);
      if (rc < 0) return -5;
    }
    if (!page) {
      if (page_alloc(0, PAGE_ZERO, &page)) return -12;
      if (bytes && execread(file, (uint64)page + start - va, offset, bytes) != bytes) {
        kfree(page);
        return -5;
      }
    }
    if (mappages(root, va, PGSIZE, (uint64)page, PTE_R | PTE_U | perm)) {
      kfree(page);
      return -12;
    }
    // The caller can unwind the last mapped page even if the next read fails.
    *sz = va + PGSIZE < end ? va + PGSIZE : end;
  }
  return 0;
}

static int
load_segment(pagetable_t root, struct execfile *file, const struct proghdr *ph,
             uint64 *sz, int linux_stack)
{
  int perm = flags2perm(ph->flags);
  // Only standard Linux images have COW-capable LOAD leaves. The cache page
  // stays immutable even if mprotect later grants this mapping private writes.
  if (linux_stack && !(perm & PTE_W) && file->volume.read == virtio_ro_read) {
    _Static_assert(PGSIZE == 4096, "ext4 cache blocks must match user pages");
    return load_readonly_segment(root, file, ph, sz, perm);
  }
  // Only standard Linux ELF uses sparse LOADs; keep the native ABI layout.
  uint64 first = linux_stack ? PGROUNDDOWN(ph->vaddr) : *sz;
  uint64 next = uvmalloc(root, first, ph->vaddr + ph->memsz, perm);
  if (!next) return -12;
  *sz = next;
  return loadseg(root, ph->vaddr, file, ph->off, ph->filesz) < 0 ? -5 : 0;
}

// 读取未必页对齐的文件段；目标页必须已经映射。
// Returns 0 on success, -1 on failure.
static int
loadseg(pagetable_t pagetable, uint64 va, struct execfile *file, uint offset,
        uint sz)
{
  uint i, n;
  uint64 pa;

  for (i = 0; i < sz; i += n) {
    uint64 addr = va + i;
    pa = walkaddr(pagetable, addr);
    if (pa == 0)
      panic("loadseg: address should exist");
    n = PGSIZE - (addr % PGSIZE);
    if (sz - i < n)
      n = sz - i;
    if (execread(file, pa + (addr % PGSIZE), offset + i, n) != n)
      return -1;
  }

  return 0;
}

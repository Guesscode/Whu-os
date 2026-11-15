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
#include "file.h"
#include "ext4_ro.h"
#include "virtio_ro.h"

// Each read-only ext4 executable handle owns a scratch page.
struct execfile {
  struct inode *ip;
  struct ext4_ro_volume volume;
  struct ext4_ro_inode inode;
  void *scratch;
  uint64 size;
};

static int
execopen(struct execfile *f, char *path)
{
  memset(f, 0, sizeof(*f));
  int linux_path = myproc()->syscall_abi == ABI_LINUX ||
                   strncmp(path, "/musl/", 6) == 0 ||
                   strncmp(path, "/glibc/", 7) == 0;
  if ((!linux_path || linux_overlay_compatible(path)) &&
      (f->ip = namei(path)) != 0) {
    ilock(f->ip);
    f->size = f->ip->size;
    return 0;
  }
  if (path[0] != '/' || !virtio_ro_available() || !(f->scratch = kalloc()))
    return -1;
  f->volume.read = virtio_ro_read;
  f->volume.capacity = virtio_ro_capacity();
  if (ext4_ro_geometry_read_scratch(virtio_ro_read, 0, f->volume.capacity,
                                    &f->volume.geometry, f->scratch) ||
      ext4_ro_open(&f->volume, path, f->scratch, &f->inode) ||
      (f->inode.mode & 0xf000U) != 0x8000U || f->inode.size > 0xffffffffULL) {
    kfree(f->scratch);
    f->scratch = 0;
    return -1;
  }
  f->size = f->inode.size;
  return 0;
}

static void
execclose(struct execfile *f)
{
  if (f->ip) iunlockput(f->ip);
  if (f->scratch) kfree(f->scratch);
  f->ip = 0;
  f->scratch = 0;
}

static int
execread(struct execfile *f, uint64 dst, uint off, uint len)
{
  unsigned int actual;
  if (f->ip) return readi(f->ip, 0, dst, off, len);
  if (ext4_ro_pread(&f->volume, &f->inode, off, (void *)dst, len,
                    f->scratch, &actual)) return -1;
  return actual;
}

static int loadseg(pde_t *, uint64, struct execfile *, uint, uint);
static int loadinterp(pagetable_t, char *, uint64 *, uint64 *, uint64 *);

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

//
// the implementation of the exec() system call
//
int
kexec(char *path, char **argv, char **envp)
{
  char *s, *last;
  int i;
  uint64 argc, envc, sz = 0, sp, ustack[MAXARG], envstack[MAXARG];
  uint64 stackbase, off, phdr = 0, bias = 0, interp_base = 0, entry, new_a1 = 0;
  uint64 load_end = 0;
  uint stack_pages = USERSTACK;
  int linux_stack = 0, entry_ok = 0, has_interp = 0, has_dynamic = 0;
  int in_op = 1;
  char interp[MAXPATH];
  struct elfhdr elf;
  enum syscall_abi new_abi;
  struct execfile file = {0};
  struct proghdr ph;
  pagetable_t pagetable = 0, oldpagetable;
  struct proc *p = myproc();

  begin_op();

  // Open the executable file.
  if (execopen(&file, path) < 0) {
    end_op();
    return -1;
  }

  // Read the ELF header.
  if (execread(&file, (uint64)&elf, 0, sizeof(elf)) != sizeof(elf))
    goto bad;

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

  if (elf.type == 3) {
    if (!linux_stack)
      goto bad;
    // Keep the existing fixed ET_DYN bias; sparse LOADs retain ELF addresses.
    bias = 0x200000;
  }
  uint64 user_top=new_abi==ABI_LINUX?SIGTRAMP:TRAPFRAME;
  if (elf.entry > user_top - bias)
    goto bad;
  entry = elf.entry + bias;

  stack_pages=linux_stack?LINUX_USERSTACK:USERSTACK;
  if ((pagetable = proc_pagetable(p)) == 0)
    goto bad;
  if(new_abi==ABI_LINUX &&
     mappages(pagetable,SIGTRAMP,PGSIZE,linux_signal_page(),PTE_R|PTE_X|PTE_U)<0)
    goto bad;

  // Load program into memory.
  for (i = 0, off = elf.phoff; i < elf.phnum; i++, off += sizeof(ph)) {
    if (execread(&file, (uint64)&ph, (uint)off, sizeof(ph)) != sizeof(ph))
      goto bad;
    if (ph.type == ELF_PROG_INTERP) {
      if (!linux_stack || has_interp || ph.filesz < 2 ||
          ph.filesz > sizeof(interp) || ph.off > file.size ||
          ph.filesz > file.size - ph.off ||
          execread(&file, (uint64)interp, (uint)ph.off, (uint)ph.filesz) != ph.filesz)
        goto bad;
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
    uint64 sz1;
    // Only standard Linux ELF uses sparse LOADs; keep the native ABI layout.
    uint64 first = linux_stack ? PGROUNDDOWN(ph.vaddr) : sz;
    if ((sz1 = uvmalloc(pagetable, first, ph.vaddr + ph.memsz,
                        flags2perm(ph.flags))) == 0)
      goto bad;
    sz = sz1;
    if (loadseg(pagetable, ph.vaddr, &file, (uint)ph.off, (uint)ph.filesz) < 0)
      goto bad;
  }
  if ((linux_stack && (!phdr || !entry_ok)) ||
      (has_dynamic && !has_interp) || (elf.type == 3 && !has_interp))
    goto bad;
  execclose(&file);
  uint64 program_entry = entry;
  if (has_interp) {
    // The competition image places its glibc runtime under /glibc rather than
    // at root. This explicit image layout alias applies only to its test trees;
    // all other executable and interpreter paths retain exact lookup semantics.
    char *interp_path = interp;
    if ((strncmp(path, "/musl/", 6) == 0 || strncmp(path, "/glibc/", 7) == 0) &&
        strncmp(interp, LINUX_INTERP, sizeof(LINUX_INTERP)) == 0)
      interp_path = LINUX_INTERP_IMAGE;
    if (loadinterp(pagetable, interp_path, &sz, &interp_base, &entry) < 0)
      goto bad;
  }
  end_op();
  in_op = 0;

  p = myproc();
  uint64 oldsz = p->sz;

  // Allocate some pages at the next page boundary.
  // Make the first inaccessible as a stack guard.
  // Use the rest as the user stack.
  sz = PGROUNDUP(sz);
  uint64 sz1;
  if ((sz1 = uvmalloc(pagetable, sz, sz + (stack_pages + 1) * PGSIZE, PTE_W)) ==
      0)
    goto bad;
  sz = sz1;
  uvmclear(pagetable, sz - (stack_pages + 1) * PGSIZE);
  sp = sz;
  stackbase = sp - stack_pages * PGSIZE;

  // Copy argument strings into new stack, remember their
  // addresses in ustack[].
  for (argc = 0; argv[argc]; argc++) {
    sp -= strlen(argv[argc]) + 1;
    sp -= sp % 16; // riscv sp must be 16-byte aligned
    if (sp < stackbase)
      goto bad;
    if (copyout(pagetable, sz, sp, argv[argc], strlen(argv[argc]) + 1) < 0)
      goto bad;
    ustack[argc] = sp;
  }
  ustack[argc] = 0;

  if (linux_stack) {
    for (envc = 0; envp[envc]; envc++) {
      if (envc >= MAXARG - 1)
        goto bad;
      sp -= strlen(envp[envc]) + 1;
      if (sp < stackbase ||
          copyout(pagetable, sz, sp, envp[envc], strlen(envp[envc]) + 1) < 0)
        goto bad;
      envstack[envc] = sp;
    }
    sp -= strlen(path) + 1;
    if (sp < stackbase || copyout(pagetable, sz, sp, path, strlen(path) + 1) < 0)
      goto bad;
    uint64 execfn = sp;
    // The kernel boot seed never enters userspace. Each attempt consumes a
    // fresh block, even if later stack construction or old-map writeback fails.
    uchar random[16];
    sp = (sp - sizeof(random)) & ~15ULL;
    if (sp < stackbase || exec_random(random) < 0)
      goto bad;
    int random_copy = copyout(pagetable, sz, sp, (char *)random, sizeof(random));
    for (uint j = 0; j < sizeof(random); j++) ((volatile uchar *)random)[j] = 0;
    if (random_copy < 0)
      goto bad;
    uint64 random_addr = sp;
    uint64 words[2 * MAXARG + 32];
    int n = 0;
    words[n++] = argc;
    for (i = 0; i < argc; i++) words[n++] = ustack[i];
    words[n++] = 0;
    for (i = 0; i < envc; i++) words[n++] = envstack[i];
    words[n++] = 0;
    // Only values backed by actual mappings and the firmware seed are supplied.
    words[n++] = 3; words[n++] = phdr;             // AT_PHDR
    words[n++] = 4; words[n++] = sizeof(ph);       // AT_PHENT
    words[n++] = 5; words[n++] = elf.phnum;        // AT_PHNUM
    words[n++] = 6; words[n++] = PGSIZE;           // AT_PAGESZ
    words[n++] = 7; words[n++] = interp_base;      // AT_BASE
    words[n++] = 9; words[n++] = program_entry;     // AT_ENTRY
    words[n++] = 25; words[n++] = random_addr;      // AT_RANDOM (16 bytes)
    words[n++] = 31; words[n++] = execfn;          // AT_EXECFN
    words[n++] = 0; words[n++] = 0;                // AT_NULL
    sp = (sp - n * sizeof(uint64)) & ~15ULL;
    if (sp < stackbase || copyout(pagetable, sz, sp, (char *)words,
                                  n * sizeof(uint64)) < 0)
      goto bad;
    new_a1 = 0;
  } else {
    // xv6 和旧私有探针沿用 a0/a1 入口约定。
    sp -= (argc + 1) * sizeof(uint64);
    sp -= sp % 16;
    if (sp < stackbase ||
        copyout(pagetable, sz, sp, (char *)ustack, (argc + 1) * sizeof(uint64)) < 0)
      goto bad;
    new_a1 = sp;
  }

  // All fallible image construction is complete. A failed mapping writeback
  // leaves the old address space intact, and the new image is discarded.
  if (linux_mmap_clear(p, 1) < 0) goto bad;

  p->set_child_tid = p->clear_child_tid = 0;
  linux_signal_exec(p, new_abi == ABI_LINUX);

  // No fallible image work remains. Failed exec must preserve these fds;
  // successful exec closes them for native, private and standard ELF alike.
  for (i = 0; i < NOFILE; i++) {
    if (p->ofile[i] && p->cloexec[i]) {
      struct file *f = p->ofile[i];
      p->ofile[i] = 0;
      p->cloexec[i] = 0;
      fileclose(f);
    }
  }

  // Save program name for debugging.
  for (last = s = path; *s; s++)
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
#if defined(__loongarch__)
  p->trapframe->fcc = 0;
#endif
  oldpagetable = p->pagetable;
  push_off();
  aspace_leave(&p->mm);
  p->pagetable = pagetable;
  aspace_init(&p->mm,pagetable);
  aspace_enter(&p->mm);
  pop_off();
  // 只有新镜像提交成功时才切换 ABI。
  p->syscall_abi = new_abi;
  p->sz = sz;
  p->linux_brk_min = sz;
  p->linux_brk = sz;
  p->trapframe->epc = entry;     // 动态程序先进入解释器
  p->trapframe->sp = sp;         // initial stack pointer
  proc_freepagetable(oldpagetable, oldsz);

  // syscall() writes this into the new image's a0. Standard ELF takes argc
  // from its stack; a0 is the optional rtld finalizer and must start null.
  // Native xv6 and old private Linux probes still pass argc/argv in a0/a1.
  proc_publish_vm(p);
  return linux_stack ? 0 : argc;

bad:
  if (pagetable)
    proc_freepagetable(pagetable, sz);
  execclose(&file);
  if (in_op)
    end_op();
  return -1;
}

// 在主程序之后加载独立解释器；调用者持有文件系统事务。
static int
loadinterp(pagetable_t pt, char *path, uint64 *sz, uint64 *base, uint64 *entry)
{
  struct execfile file = {0};
  struct elfhdr elf;
  struct proghdr ph;
  int found = 0, ok = -1;
  uint64 load_end = *sz;
  if (execopen(&file, path) < 0)
    return -1;
  if (execread(&file, (uint64)&elf, 0, sizeof(elf)) != sizeof(elf) ||
      elf.magic != ELF_MAGIC || elf.elf[0] != 2 || elf.elf[1] != 1 ||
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
    if (execread(&file, (uint64)&ph, (uint)off, sizeof(ph)) != sizeof(ph))
      goto out;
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
    uint64 next = uvmalloc(pt, PGROUNDDOWN(ph.vaddr), ph.vaddr + ph.memsz,
                          flags2perm(ph.flags));
    if (!next)
      goto out;
    *sz = next;
    if (loadseg(pt, ph.vaddr, &file, (uint)ph.off, (uint)ph.filesz) < 0)
      goto out;
  }
  if (found)
    ok = 0;
out:
  execclose(&file);
  return ok;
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

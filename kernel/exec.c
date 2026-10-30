#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "elf.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"

static int loadseg(pde_t *, uint64, struct inode *, uint, uint);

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
  uint64 stackbase, off, phdr = 0;
  int linux_stack = 0, entry_ok = 0;
  struct elfhdr elf;
  enum syscall_abi new_abi;
  struct inode *ip;
  struct proghdr ph;
  pagetable_t pagetable = 0, oldpagetable;
  struct proc *p = myproc();

  begin_op();

  // Open the executable file.
  if ((ip = namei(path)) == 0) {
    end_op();
    return -1;
  }
  ilock(ip);

  // Read the ELF header.
  if (readi(ip, 0, (uint64)&elf, 0, sizeof(elf)) != sizeof(elf))
    goto bad;

  // Is this really an ELF file?
  if (elf.magic != ELF_MAGIC || elf.elf[0] != 2 || elf.elf[1] != 1 ||
      elf.elf[2] != 1 || elf.type != 2 ||
      elf.machine != 243 || elf.version != 1)
    goto bad;
  // readi 使用 uint 偏移；以 inode 的 uint 文件长度界定全部范围，
  // 先做减法检查，避免表长乘加溢出及隐式截断。
  if (elf.ehsize != sizeof(elf) || elf.phentsize != sizeof(ph) ||
      elf.phnum == 0 || elf.phoff > ip->size ||
      elf.phnum > ((uint64)ip->size - elf.phoff) / sizeof(ph))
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

  if ((pagetable = proc_pagetable(p)) == 0)
    goto bad;

  // Load program into memory.
  for (i = 0, off = elf.phoff; i < elf.phnum; i++, off += sizeof(ph)) {
    if (readi(ip, 0, (uint64)&ph, (uint)off, sizeof(ph)) != sizeof(ph))
      goto bad;
    // 不支持动态解释器；不能把动态 Linux ELF 当作静态测试镜像。
    if (ph.type == ELF_PROG_INTERP || ph.type == ELF_PROG_DYNAMIC)
      goto bad;
    if (ph.type != ELF_PROG_LOAD)
      continue;
    // 文件段必须完整落在文件及 readi 的 32 位可表达范围内。
    if (ph.off > ip->size || ph.filesz > (uint64)ip->size - ph.off ||
        ph.memsz < ph.filesz)
      goto bad;
    // 为保护页与用户栈保留空间，避免加法溢出或越过用户空间。
    if (ph.vaddr > TRAPFRAME - (USERSTACK + 1) * PGSIZE ||
        ph.memsz > TRAPFRAME - (USERSTACK + 1) * PGSIZE - ph.vaddr)
      goto bad;
    if (ph.vaddr % PGSIZE != 0)
      goto bad;
    if (linux_stack) {
      // 暂不支持共享页、无序段和非页对齐段，避免权限误合并。
      if (ph.vaddr < PGROUNDUP(sz) || ph.off % PGSIZE != 0)
        goto bad;
      uint64 table_size = (uint64)elf.phnum * sizeof(ph);
      if (elf.phoff >= ph.off && elf.phoff - ph.off <= ph.filesz &&
          table_size <= ph.filesz - (elf.phoff - ph.off))
        phdr = ph.vaddr + (elf.phoff - ph.off);
      if ((ph.flags & ELF_PROG_FLAG_EXEC) && elf.entry >= ph.vaddr &&
          elf.entry - ph.vaddr < ph.memsz)
        entry_ok = 1;
    }
    uint64 sz1;
    if ((sz1 = uvmalloc(pagetable, sz, ph.vaddr + ph.memsz,
                        flags2perm(ph.flags))) == 0)
      goto bad;
    sz = sz1;
    if (loadseg(pagetable, ph.vaddr, ip, (uint)ph.off, (uint)ph.filesz) < 0)
      goto bad;
  }
  if (linux_stack && (!phdr || !entry_ok))
    goto bad;
  iunlockput(ip);
  end_op();
  ip = 0;

  p = myproc();
  uint64 oldsz = p->sz;

  // Allocate some pages at the next page boundary.
  // Make the first inaccessible as a stack guard.
  // Use the rest as the user stack.
  sz = PGROUNDUP(sz);
  uint64 sz1;
  if ((sz1 = uvmalloc(pagetable, sz, sz + (USERSTACK + 1) * PGSIZE, PTE_W)) ==
      0)
    goto bad;
  sz = sz1;
  uvmclear(pagetable, sz - (USERSTACK + 1) * PGSIZE);
  sp = sz;
  stackbase = sp - USERSTACK * PGSIZE;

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
    uint64 words[2 * MAXARG + 32];
    int n = 0;
    words[n++] = argc;
    for (i = 0; i < argc; i++) words[n++] = ustack[i];
    words[n++] = 0;
    for (i = 0; i < envc; i++) words[n++] = envstack[i];
    words[n++] = 0;
    // 仅提供已有确定值的 auxv；不伪造随机数或硬件能力。
    words[n++] = 3; words[n++] = phdr;             // AT_PHDR
    words[n++] = 4; words[n++] = sizeof(ph);       // AT_PHENT
    words[n++] = 5; words[n++] = elf.phnum;        // AT_PHNUM
    words[n++] = 6; words[n++] = PGSIZE;           // AT_PAGESZ
    words[n++] = 7; words[n++] = 0;                // AT_BASE
    words[n++] = 9; words[n++] = elf.entry;        // AT_ENTRY
    words[n++] = 31; words[n++] = execfn;          // AT_EXECFN
    words[n++] = 0; words[n++] = 0;                // AT_NULL
    sp = (sp - n * sizeof(uint64)) & ~15ULL;
    if (sp < stackbase || copyout(pagetable, sz, sp, (char *)words,
                                  n * sizeof(uint64)) < 0)
      goto bad;
    p->trapframe->a1 = 0;
  } else {
    // xv6 和旧私有探针沿用 a0/a1 入口约定。
    sp -= (argc + 1) * sizeof(uint64);
    sp -= sp % 16;
    if (sp < stackbase ||
        copyout(pagetable, sz, sp, (char *)ustack, (argc + 1) * sizeof(uint64)) < 0)
      goto bad;
    p->trapframe->a1 = sp;
  }

  // Save program name for debugging.
  for (last = s = path; *s; s++)
    if (*s == '/')
      last = s + 1;
  safestrcpy(p->name, last, sizeof(p->name));

  // Commit to the user image.
  oldpagetable = p->pagetable;
  p->pagetable = pagetable;
  // 只有新镜像提交成功时才切换 ABI。
  p->syscall_abi = new_abi;
  p->sz = sz;
  p->trapframe->epc = elf.entry; // initial program counter = ulib.c:start()
  p->trapframe->sp = sp;         // initial stack pointer
  proc_freepagetable(oldpagetable, oldsz);

  return argc; // this ends up in a0, the first argument to main(argc, argv)

bad:
  if (pagetable)
    proc_freepagetable(pagetable, sz);
  if (ip) {
    iunlockput(ip);
    end_op();
  }
  return -1;
}

// Load an ELF program segment into pagetable at virtual address va.
// va must be page-aligned
// and the pages from va to va+sz must already be mapped.
// Returns 0 on success, -1 on failure.
static int
loadseg(pagetable_t pagetable, uint64 va, struct inode *ip, uint offset,
        uint sz)
{
  uint i, n;
  uint64 pa;

  for (i = 0; i < sz; i += PGSIZE) {
    pa = walkaddr(pagetable, va + i);
    if (pa == 0)
      panic("loadseg: address should exist");
    if (sz - i < PGSIZE)
      n = sz - i;
    else
      n = PGSIZE;
    if (readi(ip, 0, (uint64)pa, offset + i, n) != n)
      return -1;
  }

  return 0;
}

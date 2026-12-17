#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "arch.h"
#include "irq.h"
#include "linux_poll.h"
#include "linux_device.h"
#include "linux_socket.h"
#include "syscall.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "boot/boot.h"


extern char trampoline[], uservec[];

// in kernelvec.S, calls kerneltrap().
void kernelvec();

extern int devintr();

// set up to take exceptions and traps while in the kernel.
void
trapinithart(void)
{
  w_stvec((uint64)kernelvec);
  arch_timer_init();
}

// Called from the trampoline with IRQs masked and user FP state still live.
static int
ready_syscall_entry(void)
{
  w_stvec((uint64)kernelvec);
  struct proc *p = myproc();
  int ready = -1;
  if (!proc_sched_preempt()) {
    uint64 nr = p->trapframe->a7;
    if (nr == LINUX_SYS_getpid) ready = proc_tgid(p);
    else if (nr == LINUX_SYS_getppid) ready = proc_parent_tgid(p);
    else if (nr == LINUX_SYS_brk) ready = linux_brk_user_ready(p);
    else if (nr == LINUX_SYS_clock_gettime || nr == LINUX_SYS_gettimeofday)
      ready = linux_clock_user_ready(p);
    else if (nr == LINUX_SYS_gettid) ready = proc_tid(p);
    else if (nr == LINUX_SYS_rt_sigaction || nr == LINUX_SYS_rt_sigprocmask)
      ready = linux_signal_user_ready(p);
    else if (nr == LINUX_SYS_pselect6) ready = linux_pselect_user_ready(p);
    else if (nr == LINUX_SYS_fstat || nr == LINUX_SYS_lseek ||
             nr == LINUX_SYS_newfstatat || nr == LINUX_SYS_statx)
      ready = linux_file_user_ready(p, nr);
    else if (nr == LINUX_SYS_pread64) ready = linux_read_cached_ready(p, 1);
    else if (p->trapframe->a2 <= PGSIZE) {
      ready = linux_device_user_ready(p, nr == LINUX_SYS_write);
      if (ready < 0 && nr == LINUX_SYS_read)
        ready = linux_read_cached_ready(p, 0);
    } else ready = linux_socket_user_ready(p, nr == LINUX_SYS_write);
  }
  if (ready >= 0)
    w_stvec(TRAMPOLINE + (uservec - trampoline));
  return ready;
}

//
// handle an interrupt, exception, or system call from user space.
// called from, and returns to, trampoline.S
//
void
usertrap(void)
{
  int which_dev = 0;

  if ((r_sstatus() & SSTATUS_SPP) != 0)
    panic("usertrap: not from user mode");

  // send interrupts and exceptions to kerneltrap(),
  // since we're now in the kernel.
  w_stvec((uint64)kernelvec); //DOC: kernelvec

  struct proc *p = myproc();
  // Atomic before any PT lock: a shootdown owner may be waiting for us.
  if (p->trapframe->clock_writes) {
    // Only the uninterrupted single-hart path can have deferred writes.
    // Publish them before a timer, syscall, or fault can run other kernel code.
    p->mm->copy_seq += p->trapframe->clock_writes;
    p->trapframe->clock_writes = 0;
  }
  mm_user_leave(p->mm);

  // save user program counter.
  p->trapframe->epc = r_sepc();
  uint64 cause = r_scause(), fault_address = r_stval();
  int fault_result = 0;

  if (cause == 8) {
    // system call

    if (killed(p))
      kexit(-1);

    // sepc points to the ecall instruction,
    // but we want to return to the next instruction.
    p->trapframe->epc += 4;

    // an interrupt will change sepc, scause, and sstatus,
    // so enable only now that we're done with those registers.
    intr_on();

    syscall();
  } else if ((which_dev = devintr()) != 0) {
    // ok
  } else if ((cause == 15 || cause == 13 || cause == 12) &&
             (fault_result=vmfault_user(p, fault_address,
                                        cause == 12 ? 4 : cause == 13 ? 1 : 2)) > 0) {
    // The requested page is now resident with its original permissions.
  } else {
    printk("usertrap(): unexpected scause 0x%lx pid=%d\n", cause, p->pid);
    printk("            sepc=0x%lx stval=0x%lx\n", p->trapframe->epc, fault_address);
    if (p->syscall_abi == ABI_LINUX) {
      uint64 address = p->trapframe->epc;
      int sig = 4, code = 4; // ILL_ILLTRP for an unknown user trap
      if (cause == 0 || cause == 4 || cause == 6) { sig = 7; code = 1; }
      else if (cause == 1 || cause == 5 || cause == 7) { sig = 11; code = 2; }
      else if (cause == 2) { sig = 4; code = 1; }
      else if (cause == 3) { sig = 5; code = 1; }
      else if (cause == 12 || cause == 13 || cause == 15) {
        address = fault_address; sig = 11; code = 1;
        mm_pt_lock(p->mm);
        pte_t *pte = address < MAXVA ? walk(p->mm->root, address, 0) : 0;
        if (pte && (*pte & PTE_V) && (pte_is_user(*pte) || (*pte & PTE_NONE)))
          code = 2;
        mm_pt_unlock(p->mm);
        uint access = cause == 12 ? 4 : cause == 15 ? 2 : 1;
        int mapped_signal = linux_mmap_fault_signal(p, address, access);
        if (mapped_signal) { sig = mapped_signal; code = 2; }
        if (fault_result < 0) { sig = 7; code = 2; }
      }
      linux_signal_force(p, sig, code, address);
    } else setkilled(p);
  }

  if (killed(p))
    kexit(-1);

  // give up the CPU if this is a timer interrupt.
  if (which_dev == 2)
    proc_sched_timer_yield();
  else
    proc_sched_user_preempt();

  prepare_return();

}

//
// set up trapframe and control registers for a return to user space
//
void
prepare_return(void)
{
  struct proc *p = myproc();

  linux_prepare_user_return(p);
  mm_user_enter(p->mm);
  struct trapframe *tf = p->trapframe;
  // Switching roots always flushes. A generation change also covers edits
  // made while this hart was in supervisor mode with the same root.
  uint64 generation = __atomic_load_n(&p->mm->generation, __ATOMIC_ACQUIRE);
  if (tf->user_tlb_generation != generation) {
    arch_tlb_flush_local_all();
    tf->user_tlb_generation = generation;
  }
  tf->clock_hz = 0;
  tf->ready_syscall = boot_info.cpu_count == 1 && p->syscall_abi == ABI_LINUX &&
      p->group->phase == GROUP_RUNNING && !p->group->stop_requested &&
      !p->killed && !p->exec_die && !p->exec_interrupt && !p->exec_parked &&
      !p->exec_restore_stopped && !p->signals.syscall_active &&
      !p->signals.restore_mask && !((p->signals.pending | p->group->pending) &
                                   ~p->signals.blocked) ? (uint64)ready_syscall_entry : 0;
  if (tf->ready_syscall && tf->clock_page && tf->clock_page < SIGTRAMP) {
    // Interrupts are off after admission. On one hart this PTE and the
    // return-work state cannot change until the next full trap.
    pte_t *pte = walk(p->mm->root, tf->clock_page, 0);
    uint64 required = PTE_V | PTE_U | PTE_R | PTE_W | PTE_A | PTE_D;
    if (pte && (*pte & (required | PTE_COW | PTE_NONE)) == required) {
      // Every task root includes the supervisor direct map. The same
      // single-hart admission that pins the PTE also pins this alias.
      tf->clock_alias_delta = pa_to_kva(PTE2PA(*pte)) - tf->clock_page;
      tf->clock_hz = clock_frequency();
    }
  }
  // All RV roots share the supervisor-only kernel half. A task owns
  // its trapframe until retirement off the CPU, including across exec.
  uint64 slot = boot_info.cpu_count == 1 ? (uint64)tf : proc_trapframe_va(p);
  asm volatile("csrw sscratch, %0" :: "r"(slot) : "memory");

  // send syscalls, interrupts, and exceptions to uservec in trampoline.S
  uint64 trampoline_uservec = TRAMPOLINE + (uservec - trampoline);
  w_stvec(trampoline_uservec);

  // set up trapframe values that uservec will need when
  // the process next traps into the kernel.
  p->trapframe->kernel_sp = p->kstack + KSTACK_PAGES * PGSIZE; // kernel stack top
  p->trapframe->kernel_trap = (uint64)usertrap;
  p->trapframe->kernel_hartid = r_tp(); // hartid for cpuid()

  // set up the registers that trampoline.S's sret will use
  // to get to user space.

  // set S Previous Privilege mode to User.
  unsigned long x = r_sstatus();
  x &= ~SSTATUS_SPP; // clear SPP to 0 for user mode
  x |= SSTATUS_SPIE; // enable interrupts in user mode
  w_sstatus(x);

  // set S Exception Program Counter to the saved user pc.
  w_sepc(p->trapframe->epc);
}

// interrupts and exceptions from kernel code go here via kernelvec,
// on whatever the current kernel stack is.
void
kerneltrap()
{
  int which_dev = 0;
  uint64 sepc = r_sepc();
  uint64 sstatus = r_sstatus();
  uint64 scause = r_scause();

  if ((sstatus & SSTATUS_SPP) == 0)
    panic("kerneltrap: not from supervisor mode");
  if (intr_get() != 0)
    panic("kerneltrap: interrupts enabled");

  if ((which_dev = devintr()) == 0) {
    // interrupt or trap from an unknown source
    printk("scause=0x%lx sepc=0x%lx stval=0x%lx\n", scause, r_sepc(),
           r_stval());
    panic("kerneltrap");
  }

  // give up the CPU if this is a timer interrupt.
  if (which_dev == 2 && myproc() != 0)
    proc_sched_timer_yield();
  else if (proc_sched_preempt())
    yield();

  // the yield() may have caused some traps to occur,
  // so restore trap registers for use by kernelvec.S's sepc instruction.
  w_sepc(sepc);
  w_sstatus(sstatus);
}

void
clockintr(void)
{
  boot_clock_tick(!(r_sstatus() & SSTATUS_SPP));
}

// check if it's an external interrupt or software interrupt,
// and handle it.
// returns 2 if timer interrupt,
// 1 if other device,
// 0 if not recognized.
int
devintr()
{
  uint64 scause = r_scause();

  if (scause == 0x8000000000000009L) {
    // this is a supervisor external interrupt, via PLIC.

    // irq indicates which device interrupted.
    int irq = platform_irq_claim();

    if(irq && !irq_dispatch(irq))printk("unexpected interrupt irq=%d\n",irq);

    // the PLIC allows each device to raise at most one
    // interrupt at a time; tell the PLIC the device is
    // now allowed to interrupt again.
    if (irq)
      platform_irq_complete(irq);

    return 1;
  } else if (scause == 0x8000000000000001UL) {
    arch_ipi_ack();
    return 1;
  } else if (scause == 0x8000000000000005L) {
    // timer interrupt.
    clockintr();
    return 2;
  } else {
    return 0;
  }
}

void arch_user_return(void)
{
  extern char userret[];
  prepare_return();
  uint64 address=TRAMPOLINE+(userret-trampoline);
  ((void (*)(void))address)();
  panic("user return returned");
}

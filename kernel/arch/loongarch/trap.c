#include "kernel/arch.h"
#include "kernel/param.h"
#include "kernel/memlayout.h"
#include "kernel/spinlock.h"
#include "kernel/proc.h"
#include "kernel/defs.h"
#include "kernel/boot/boot.h"
#include "kernel/irq.h"
#include "kernel/syscall.h"
#include "kernel/linux_device.h"
#include "kernel/linux_poll.h"
#include "kernel/linux_socket.h"

extern char uservec[],kernelvec[],handle_tlbr[];
void trapinithart(void)
{
  la_set_eentry((uint64)kernelvec);
  la_set_tlbrentry(kva_to_pa((uint64)handle_tlbr));
  la_set_merrentry((uint64)kernelvec);
  arch_timer_init();
}
static int devintr(uint64 status)
{
  if((status>>16)&0x3f)return 0;
  if(status&(1UL<<11)){boot_clock_tick((la_prmd()&3)==3);return 2;}
  if(status&(1UL<<12)){arch_ipi_ack();return 1;}
  if(status&0x3fc) {
    int irq=platform_irq_claim();
    if(irq && !irq_dispatch(irq))printk("unexpected external IRQ %d\n",irq);
    if(irq)platform_irq_complete(irq);
    return 1;
  }
  // ECODE=0 已确定是异步中断。进入后设备可以撤销 pending，不能把空快照
  // 当成同步故障；尤其其它 CPU 写 UART THR 时可能撤销已接受的 THRE。
  return 1;
}
void loongarch_trap_selftest(void)
{
  if(devintr(0)!=1 || devintr((0xbUL<<16)|(1UL<<11)|(1UL<<12)|4)!=0)
    panic("LoongArch interrupt classification selftest");
  printk("BOOT-SELFTEST: spurious IRQ classification PASS\n");
}
// uservec has saved all registers and entered with interrupts masked.
// The current ASID and mm admission stay valid until we let another
// context run. An unsuccessful operation must leave no visible changes.
static int
user_ready(struct proc *p)
{
  struct trapframe *tf = p->trapframe;
  uint64 nr = tf->a7;
  if (nr != LINUX_SYS_getpid && nr != LINUX_SYS_getppid && nr != LINUX_SYS_gettid &&
      nr != LINUX_SYS_read && nr != LINUX_SYS_write && nr != LINUX_SYS_pselect6 &&
      nr != LINUX_SYS_rt_sigaction && nr != LINUX_SYS_rt_sigprocmask &&
      nr != LINUX_SYS_fstat && nr != LINUX_SYS_lseek && nr != LINUX_SYS_pread64 &&
      nr != LINUX_SYS_newfstatat && nr != LINUX_SYS_statx)
    return -1;
  if (p->syscall_abi != ABI_LINUX || p->group->phase != GROUP_RUNNING ||
      p->group->stop_requested || p->killed || p->exec_die || p->exec_interrupt ||
      p->exec_parked || p->exec_restore_stopped || p->signals.syscall_active ||
      p->signals.restore_mask || ((p->signals.pending | p->group->pending) &
                                  ~p->signals.blocked) || proc_sched_preempt())
    return -1;
  if (nr == LINUX_SYS_getpid) return proc_tgid(p);
  if (nr == LINUX_SYS_getppid) return proc_parent_tgid(p);
  if (nr == LINUX_SYS_gettid) return proc_tid(p);
  if (nr == LINUX_SYS_rt_sigaction || nr == LINUX_SYS_rt_sigprocmask)
    return linux_signal_user_ready(p);
  if (nr == LINUX_SYS_pselect6) return linux_pselect_user_ready(p);
  if (nr == LINUX_SYS_fstat || nr == LINUX_SYS_lseek ||
      nr == LINUX_SYS_newfstatat || nr == LINUX_SYS_statx)
    return linux_file_user_ready(p, nr);
  if (nr == LINUX_SYS_pread64) return linux_read_cached_ready(p, 1);
  if (tf->a2 <= PGSIZE) {
    int ready = linux_device_user_ready(p, nr == LINUX_SYS_write);
    if (ready < 0 && nr == LINUX_SYS_read)
      ready = linux_read_cached_ready(p, 0);
    return ready;
  }
  return linux_socket_user_ready(p, nr == LINUX_SYS_write);
}

void usertrap(void)
{
  if((la_prmd()&3)!=3)panic("usertrap: previous PLV is not user");
  la_set_eentry((uint64)kernelvec);
  struct proc *p=myproc();
  uint64 status=la_estat();
  uint ecode=(status>>16)&0x3f;
  if (ecode == 0xb && boot_info.cpu_count == 1) {
    int value = user_ready(p);
    if (value >= 0) {
      p->trapframe->a0 = value;
      p->trapframe->epc += 4;
      la_set_era(p->trapframe->epc);
      la_set_eentry((uint64)uservec);
      return;
    }
  }
  mm_user_leave(p->mm);
  uint64 address=la_badv();
  p->trapframe->epc=la_era();
  int device=0,handled=0,fault_result=0;
  if(ecode==0xb) {
    if(killed(p))kexit(-1);
    p->trapframe->epc+=4;
    intr_on();syscall();handled=1;
  } else if((device=devintr(status))!=0)handled=1;
  else if(ecode>=1 && ecode<=7) {
    uint64 va=address;
    mm_pt_lock(p->mm);
    pte_t *pte=va<MAXVA?walk(p->mm->root,va,0):0;
    if(pte && (*pte&PTE_V) && pte_is_user(*pte)) {
      // A refill caches the even/odd pair. Its invalid half can predate a
      // newly installed mapping. A sibling can also have resolved COW.
      int allowed = (ecode == 1 && (*pte & PTE_R)) ||
                    (ecode == 3 && (*pte & PTE_X)) ||
                    ((ecode == 2 || ecode == 4) && (*pte & PTE_W) && (*pte & PTE_D));
      if (allowed && !(*pte & PTE_NONE)) {
        uint64 pair=va&~8191UL,asid=mm_user_asid(p->mm);
        asm volatile("invtlb 0x6, %0, %1"::"r"(asid),"r"(pair):"memory");
        handled=1;
      }
    }
    mm_pt_unlock(p->mm);
    if(!handled && ecode<=4) {
      fault_result=vmfault_user(p,va,ecode==3?4:ecode==1?1:2);
      handled=fault_result>0;
    }
  }
  if(!handled) {
    uint64 pc=p->trapframe->epc;uint instruction=0;
    int have_instruction=!(pc&3) && copyin(p->mm->root,p->mm->sz,(char *)&instruction,pc,sizeof(instruction))==0;
    printk("usertrap: ecode=%u era=%lx badv=%lx pid=%d instruction=%x\n",ecode,pc,address,p->pid,
      instruction);
    if(p->syscall_abi==ABI_LINUX) {
      int sig=11,code=1;
      if(ecode>=1 && ecode<=7) {
        mm_pt_lock(p->mm);
        pte_t *pte=address<MAXVA?walk(p->mm->root,address,0):0;
        if(pte && (*pte&PTE_V) && (pte_is_user(*pte) || (*pte&PTE_NONE)))code=2;
        mm_pt_unlock(p->mm);
        uint access=ecode==3 || ecode==6?4:ecode==2 || ecode==4?2:1;
        int mapped_signal=linux_mmap_fault_signal(p,address,access);
        if(fault_result<0)mapped_signal=7;
        if(mapped_signal){sig=mapped_signal;code=2;}
      } else if(ecode==8 || ecode==9) {sig=7;code=ecode==8?2:1;}
      else if(ecode==12) {
        address=pc;
        if(have_instruction) {
          uint breakpoint=instruction&0x7fff;
          sig=breakpoint==7 || breakpoint==6?8:5;
          code=breakpoint==7?1:breakpoint==6?2:1;
        }
      } else if(ecode==13 || ecode==14) {sig=4;code=128;address=0;}
      else if(ecode==18) {
        sig=8;address=pc;
        uint64 fcsr=p->trapframe->fcsr;
        uint64 causes=fcsr&((fcsr&0x1f)<<24);
        code=fcsr&0x10000000?7:fcsr&0x08000000?3:fcsr&0x04000000?4:
             fcsr&0x02000000?5:fcsr&0x01000000?6:14;
        p->trapframe->fcsr=fcsr&~causes;
        asm volatile("movgr2fcsr $fcsr0, %0"::"r"(p->trapframe->fcsr):"memory");
      }
      linux_signal_force(p,sig,code,address);
    }
    else setkilled(p);
  }
  if(killed(p))kexit(-1);
  if (device == 2) proc_sched_timer_yield();
  else proc_sched_user_preempt();
  prepare_return();
}
void prepare_return(void)
{
  struct proc *p=myproc();
  linux_prepare_user_return(p);
  mm_user_enter(p->mm);
  // An existing ASID can retain entries across scheduler dispatch.
  // A mapping update may have skipped this hart while it was in the kernel.
  // Admission above makes later updates include us in their shootdown.
  struct trapframe *tf = p->trapframe;
  uint64 gen = __atomic_load_n(&p->mm->generation, __ATOMIC_ACQUIRE);
  if (tf->user_tlb_generation != gen) {
    uint64 asid = mm_user_asid(p->mm);
    asm volatile("invtlb 0x4, %0, $zero" :: "r"(asid) : "memory");
    tf->user_tlb_generation = gen;
  }
  p->trapframe->kernel_sp=p->kstack+KSTACK_PAGES*PGSIZE;
  p->trapframe->kernel_trap=(uint64)usertrap;
  p->trapframe->kernel_hartid=cpuid();
  la_set_eentry((uint64)uservec);
  la_set_prmd(3|4);
  la_set_era(p->trapframe->epc);
  uint64 slot = (uint64)tf;
  asm volatile("csrwr %0, 0x30":"+r"(slot)::"memory");
}
void arch_user_return(void)
{
  extern void userret(void);
  prepare_return();
  userret();
  panic("userret returned");
}
void kerneltrap(void)
{
  uint64 status=la_estat(),pc=la_era(),prmd=la_prmd();
  if((prmd&3)||intr_get())panic("kerneltrap: invalid privilege/IRQ state");
  int device=devintr(status);
  if(!device) {
    printk("kerneltrap: estat=%lx era=%lx badv=%lx\n",status,pc,la_badv());
    panic("kerneltrap");
  }
  if (device == 2 && myproc()) proc_sched_timer_yield();
  else if (proc_sched_preempt()) yield();
  la_set_era(pc);la_set_prmd(prmd);
}

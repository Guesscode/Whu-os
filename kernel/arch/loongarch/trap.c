#include "kernel/arch.h"
#include "kernel/param.h"
#include "kernel/memlayout.h"
#include "kernel/spinlock.h"
#include "kernel/proc.h"
#include "kernel/defs.h"
#include "kernel/boot/boot.h"
#include "kernel/irq.h"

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
uint64 usertrap(void)
{
  if((la_prmd()&3)!=3)panic("usertrap: previous PLV is not user");
  la_set_eentry((uint64)kernelvec);
  struct proc *p=myproc();
  mm_user_leave(p->mm);
  uint64 status=la_estat();
  uint ecode=(status>>16)&0x3f;
  p->trapframe->epc=la_era();
  uint64 fault_address=la_badv();
  int device=0,handled=0,file_result=0;
  if(ecode==0xb) {
    if(killed(p))kexit(-1);
    p->trapframe->epc+=4;
    intr_on();syscall();handled=1;
  } else if((device=devintr(status))!=0)handled=1;
  else if(ecode>=1 && ecode<=7) {
    uint64 va=fault_address;
    mm_pt_lock(p->mm);
    pte_t *pte=va<MAXVA?walk(p->mm->root,va,0):0;
    if(pte && (*pte&PTE_V) && pte_is_user(*pte)) {
      int allowed=ecode==4 && (*pte&PTE_W) && !(*pte&PTE_D);
      if(allowed) {
        if(ecode==4)*pte|=PTE_D;
        uint64 pair=va&~8191UL,asid=0;
        asm volatile("invtlb 0x6, %0, %1"::"r"(asid),"r"(pair):"memory");
        handled=1;
      }
    }
    mm_pt_unlock(p->mm);
    if (!handled && ecode <= 3) {
      uint access = ecode==3 ? 4 : ecode==1 ? 1 : 2;
      if (vmfault_access(p->mm->root,p->mm->sz,va,access)) handled=1;
      else if (p->syscall_abi == ABI_LINUX) {
        intr_on();
        file_result = linux_mmap_file_fault(p,va,access);
        handled = file_result > 0;
      }
    }
  }
  if(!handled) {
    uint64 pc=p->trapframe->epc;uint instruction=0;
    int report=1;
    if(p->syscall_abi==ABI_LINUX) {
      int sig=11,code=1;uint64 address=fault_address;
      if(ecode>=1 && ecode<=7) {
        mm_pt_lock(p->mm);
        pte_t *pte=address<MAXVA?walk(p->mm->root,address,0):0;
        if(pte && (*pte&PTE_V) && (pte_is_user(*pte) || (*pte&PTE_NONE)))code=2;
        mm_pt_unlock(p->mm);
        uint access=ecode==3 || ecode==6?4:ecode==2 || ecode==4?2:1;
        int mapped_signal=linux_mmap_fault_signal(p,address,access);
        if(mapped_signal){sig=mapped_signal;code=2;}
        if(file_result==-6) {sig=7;code=2;}
        else if(file_result<0 && file_result!=-12) {sig=7;code=3;}
      } else if(ecode==8 || ecode==9) {sig=7;code=ecode==8?2:1;}
      else if(ecode==12) {
        address=pc;
        if(!(pc&3) && copyin(p->mm->root,p->mm->sz,(char *)&instruction,pc,sizeof(instruction))==0) {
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
      report=linux_signal_force(p,sig,code,address);
    }
    else setkilled(p);
    if (report) {
      if (!(pc&3)) copyin(p->mm->root,p->mm->sz,(char *)&instruction,pc,sizeof(instruction));
      printk("usertrap: ecode=%u era=%lx badv=%lx pid=%d instruction=%x\n",ecode,pc,fault_address,p->pid,
        instruction);
    }
  }
  if(killed(p))kexit(-1);
  if(device==2)yield();
  prepare_return();
  return kva_to_pa((uint64)p->mm->root);
}
void prepare_return(void)
{
  struct proc *p=myproc();
  extern pagetable_t kernel_pagetable;
  proc_user_checkpoint();
  linux_signal_deliver(p);
  proc_user_checkpoint();
  intr_off();
  mm_user_enter(p->mm);
  p->trapframe->kernel_satp=kva_to_pa((uint64)kernel_pagetable);
  p->trapframe->kernel_sp=p->kstack+KSTACK_PAGES*PGSIZE;
  p->trapframe->kernel_trap=(uint64)usertrap;
  p->trapframe->kernel_hartid=cpuid();
  la_set_eentry((uint64)uservec);
  la_set_prmd(3|4);
  la_set_era(p->trapframe->epc);
  uint64 tf=(uint64)p->trapframe;
  asm volatile("csrwr %0, 0x30":"+r"(tf)::"memory");
}
void arch_user_return(void)
{
  extern void userret(uint64);
  prepare_return();
  userret(kva_to_pa((uint64)myproc()->mm->root));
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
  if(device==2 && myproc())yield();
  la_set_era(pc);la_set_prmd(prmd);
}

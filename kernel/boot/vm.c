#include "kernel/arch.h"
#include "kernel/param.h"
#include "kernel/defs.h"
#include "kernel/spinlock.h"
#include "kernel/proc.h"
#include "boot.h"
#if defined(__riscv)
#include "kernel/arch/riscv/sbi.h"
#endif

void arch_vm_activate(pagetable_t root)
{
#if defined(__riscv)
  arch_tlb_flush_local_all();w_satp(MAKE_SATP(root));arch_tlb_flush_local_all();
#else
  extern char handle_tlbr[];
  la_set_pwcl(12U|(9U<<5)|(21U<<10)|(9U<<15)|(30U<<20)|(9U<<25));
  la_set_pwch(39U|(9U<<6));
  la_set_stlbps(12);la_set_tlbrehi(12U<<0);
  la_set_asid(0);
  la_set_tlbrentry(kva_to_pa((uint64)handle_tlbr));
  la_set_pgdl(kva_to_pa((uint64)root));
  la_set_pgdh(kva_to_pa((uint64)root));
  arch_tlb_flush_local_all();
#endif
}

#if defined(__loongarch__)
// 无锁接收邮箱：发送者串行发布，接收者只执行本地屏障，不取 mm/调度锁。
// IRQ 关闭的持锁/启动门路径主动 poll，避免同步等待与普通锁形成环。
struct sync_request {
  uint64 sequence,ack;
  uint op;
} __attribute__((aligned(64)));
static struct sync_request requests[NCPU];
static uint sync_busy;
static uint64 sync_sequence;

void arch_sync_poll(void)
{
  struct sync_request *r=&requests[boot_cpu_id()];
  uint64 sequence=__atomic_load_n(&r->sequence,__ATOMIC_ACQUIRE);
  if(sequence==__atomic_load_n(&r->ack,__ATOMIC_RELAXED))return;
  if(r->op&1)arch_tlb_flush_local_all();
  if(r->op&2)icache_fence();
  __atomic_store_n(&r->ack,sequence,__ATOMIC_RELEASE);
}
#endif
void arch_tlb_poll(void)
{
#if defined(__riscv)
  if(r_sip()&SIE_SSIE)arch_ipi_ack();
#else
  if(la_estat()&(1UL<<12))arch_ipi_ack();
  arch_sync_poll();
#endif
}
static void remote_sync(uint op,uint64 mask,uint64 va,uint64 size)
{
  if(!mask)return;
#if defined(__riscv)
  // The supported QEMU harts are 0..NCPU-1, within one SBI mask.
  if(sbi_fence(op==2?0:1,mask,0,va,size,0))boot_panic("SBI remote fence failed");
#else
  (void)va;(void)size;
  while(__atomic_exchange_n(&sync_busy,1,__ATOMIC_ACQUIRE))arch_tlb_poll();
  uint64 sequence=++sync_sequence;
  for(uint i=0;i<boot_info.cpu_count;i++)if(mask&(1UL<<i)) {
    struct sync_request *r=&requests[i];
    r->op=op;
    __atomic_store_n(&r->sequence,sequence,__ATOMIC_RELEASE);
    arch_cpu_kick(i);
  }
  uint64 start=r_time();
  for(uint i=0;i<boot_info.cpu_count;i++)if(mask&(1UL<<i))
    while(__atomic_load_n(&requests[i].ack,__ATOMIC_ACQUIRE)!=sequence) {
      arch_tlb_poll();
      if(r_time()-start>clock_frequency()*2)boot_panic("remote fence acknowledgement timeout");
    }
  __atomic_store_n(&sync_busy,0,__ATOMIC_RELEASE);
#endif
}
void arch_tlb_flush(pagetable_t root,uint64 va,uint64 size)
{
  push_off();
  extern pagetable_t kernel_pagetable;
  // A shared user mm is serialized to one CPU; inactive CPUs flush on their
  // next entry through the mm generation. The shared kernel root is global.
  struct proc *p=myproc();
  if(root!=kernel_pagetable && (!p || p->mm->root!=root)){pop_off();return;}
  io_fence(); // PTE stores must be globally visible before remote invalidation.
#if defined(__riscv)
  if(size && size<=16*4096 && va<=~0UL-size)
    for(uint64 a=va;a<va+size;a+=4096)asm volatile("sfence.vma %0, zero"::"r"(a):"memory");
  else arch_tlb_flush_local_all();
#else
  arch_tlb_flush_local_all();
#endif
  if(root==kernel_pagetable)
    remote_sync(1,__atomic_load_n(&boot_online_mask,__ATOMIC_ACQUIRE)&~(1UL<<boot_cpu_id()),va,size);
  pop_off();
}
void arch_icache_sync(void)
{
  push_off();
  io_fence();icache_fence();
  remote_sync(2,__atomic_load_n(&boot_online_mask,__ATOMIC_ACQUIRE)&~(1UL<<boot_cpu_id()),0,0);
  pop_off();
}

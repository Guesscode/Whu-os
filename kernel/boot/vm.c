#include "kernel/arch.h"
#include "kernel/param.h"
#include "kernel/defs.h"
#include "kernel/spinlock.h"
#include "kernel/proc.h"
#include "boot.h"
#if defined(__riscv)
#include "kernel/arch/riscv/sbi.h"
#endif

#if defined(__loongarch__)
// Only at boot on the direct-mapped stack, with ASID zero and an empty
// TLB. Both halves of the temporary pair are invalid. Preserve the normal
// exception CSRs and discard the probe even when the lookup fails.
static int
la_probe_slot(uint slot, int indexed)
{
  uint64 hi = 37UL << 13, even = 0, odd = 0, idx = (12UL << 24) | slot;
  uint64 found;
  asm volatile("csrwr %0, 0x11\n\tcsrwr %1, 0x12\n\tcsrwr %2, 0x13\n\t"
               "csrwr %3, 0x10\n\tbeqz %5, 1f\n\ttlbwr\n\tb 2f\n"
               "1:\ttlbfill\n"
               "2:\ttlbsrch\n\tcsrrd %4, 0x10\n\tinvtlb 0, $zero, $zero\n\t"
               "csrwr %0, 0x11\n\tcsrwr %1, 0x12\n\tcsrwr %2, 0x13\n\t"
               "csrwr %3, 0x10"
               : "+&r"(hi), "+&r"(even), "+&r"(odd), "+&r"(idx),
                 "=&r"(found) : "r"((uint64)indexed) : "memory");
  if (found & (1UL << 31)) return 0;
  found &= 0xfff;
  return indexed ? found == slot : found < 2048 && (found & 255) == 37;
}

static void
la_probe_placement(void)
{
  uint64 config, hint = 0;
  asm volatile("csrrd %0, 0x21" : "=r"(config));
  uint64 saves = config & 15;
  if (saves < 3) return;
  asm volatile("csrrd %0, 0x23" : "=r"(config));
  // Type 2, 64 MTLB entries, 8 ways x 256 sets. Verify way-major
  // indexing and that a 4 KiB pair is searchable in the last MTLB slot.
  int indexed = ((la_asid() >> 16) & 255) == LA_ASID_BITS &&
                config == (2UL | 63UL << 4 | 7UL << 12 | 8UL << 20) &&
                la_probe_slot(0, 0) && la_probe_slot(7 * 256 + 37, 1) &&
                la_probe_slot(2111, 1);
  if (indexed && boot_info.cpu_count == 1)
    hint = 1UL << 8; // enabled marker, zero placement budget
  // A separate local cursor never carries a mapping or an ASID. Zero
  // disables indexed replacement if probing this CPU was unsuccessful.
  if (saves >= 4) {
    uint64 cursor = indexed ? (12UL << 24) : 0;
    asm volatile("csrwr %0, 0x33" : "+r"(cursor) :: "memory");
  }
  asm volatile("csrwr %0, 0x32" : "+r"(hint) :: "memory");
}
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
  la_probe_placement();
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
void arch_tlb_flush_mask(uint64 mask,uint64 va,uint64 size)
{
  push_off();
  io_fence(); // PTE stores must be globally visible before remote invalidation.
#if defined(__riscv)
  // This target already flushes the local TLB for an addressed
  // SFENCE.VMA. Invalidate the full range locally with one fence
  // for multi-page updates. Remote targets keep the supplied range.
  if (size && size <= PGSIZE - (va & (PGSIZE - 1)) && va <= ~0UL - size)
    asm volatile("sfence.vma %0, zero" :: "r"(va) : "memory");
  else
    arch_tlb_flush_local_all();
#else
  arch_tlb_flush_local_all();
#endif
  remote_sync(1,mask&~(1UL<<boot_cpu_id()),va,size);
  pop_off();
}
void arch_tlb_flush(pagetable_t root,uint64 va,uint64 size)
{
  // User tags are reused. General callers invalidate on all online CPUs.
  (void)root;
  arch_tlb_flush_mask(__atomic_load_n(&boot_online_mask,__ATOMIC_ACQUIRE),va,size);
}
void arch_icache_sync(void)
{
  push_off();
  io_fence();icache_fence();
  remote_sync(2,__atomic_load_n(&boot_online_mask,__ATOMIC_ACQUIRE)&~(1UL<<boot_cpu_id()),0,0);
  pop_off();
}

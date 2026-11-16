#include "types.h"
#include "param.h"
#include "arch.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "boot/boot.h"
#include "memlayout.h"

void aspace_init(struct mm_context *mm,pagetable_t root)
{ memset(mm,0,sizeof(*mm));mm->ref=mm->live=1;mm->root=root;mm->generation=1; }
void mm_get(struct mm_context *mm)
{ __atomic_add_fetch(&mm->ref,1,__ATOMIC_RELAXED); }
void mm_put(struct mm_context *mm)
{
  int previous=__atomic_fetch_sub(&mm->ref,1,__ATOMIC_ACQ_REL);
  if(previous<=0)panic("mm reference underflow");
  if(previous!=1)return;
  // Last live task clears VMAs in sleepable context. A cancelled scheduler
  // reservation may be the final reference, so destruction here cannot sleep.
  if(mm->live || mm->active || mm->next_ticket!=mm->serving_ticket)
    panic("free active mm");
  for(int i=0;i<LINUX_VMAS;i++)
    if(mm->vma[i].end || mm->vma[i].file)panic("free mapped mm");
  if(mm->root)proc_freepagetable(mm->root,mm->sz);
  kfree(mm);
}
void mm_live_get(struct mm_context *mm)
{ __atomic_add_fetch(&mm->live,1,__ATOMIC_RELAXED); }
int mm_live_put(struct mm_context *mm)
{
  int previous=__atomic_fetch_sub(&mm->live,1,__ATOMIC_ACQ_REL);
  if(previous<=0)panic("mm live underflow");
  return previous==1;
}
void aspace_wait_turn(struct mm_context *mm)
{
  push_off();
  uint64 ticket=__atomic_fetch_add(&mm->next_ticket,1,__ATOMIC_RELAXED);
  // A task holding the turn may need a remote TLB/icache acknowledgement.
  // Waiting CPUs have IRQs off, so they must service the existing mailbox.
  while(__atomic_load_n(&mm->serving_ticket,__ATOMIC_ACQUIRE)!=ticket)arch_tlb_poll();
  pop_off();
}
void aspace_cancel_turn(struct mm_context *mm)
{ __atomic_add_fetch(&mm->serving_ticket,1,__ATOMIC_RELEASE); }
void aspace_enter_reserved(struct mm_context *mm,struct proc *p)
{
  // One task at a time may execute a shared root: TRAPFRAME has one fixed VA.
  // The scheduler reserves a turn before taking p->lock, so a waiter never
  // blocks another task that needs this lock while it owns the mm turn.
  push_off();
  uint slot=cpuid();
  uint64 bit=1UL<<slot;
  uint64 previous=__atomic_fetch_or(&mm->active,bit,__ATOMIC_ACQ_REL);
  if(previous)panic("concurrent execution of shared mm");
  pte_t *trap=walk(mm->root,TRAPFRAME,0);
  if(!trap || !(*trap&PTE_V))panic("mm trapframe mapping");
  uint64 trap_pa=kva_to_pa((uint64)p->trapframe);
  if(PTE2PA(*trap)!=trap_pa) {
    __atomic_store_n(trap,PA2PTE(trap_pa)|PTE_FLAGS(*trap),__ATOMIC_RELEASE);
    __atomic_add_fetch(&mm->generation,1,__ATOMIC_RELEASE);
    arch_tlb_flush_local_all();
  }
  uint64 generation=__atomic_load_n(&mm->generation,__ATOMIC_ACQUIRE);
  if(mm->seen[slot]!=generation){arch_tlb_flush_local_all();mm->seen[slot]=generation;}
  pop_off();
}
void aspace_enter(struct mm_context *mm,struct proc *p)
{
  aspace_wait_turn(mm);
  aspace_enter_reserved(mm,p);
}
void aspace_leave(struct mm_context *mm)
{
  push_off();
  uint64 bit=1UL<<cpuid();
  uint64 previous=__atomic_fetch_and(&mm->active,~bit,__ATOMIC_RELEASE);
  if(!(previous&bit))panic("mm leave without entry");
  __atomic_add_fetch(&mm->serving_ticket,1,__ATOMIC_RELEASE);
  pop_off();
}
void tlb_flush_mm_range(struct mm_context *mm,uint64 va,uint64 size)
{
  push_off();
  __atomic_add_fetch(&mm->generation,1,__ATOMIC_RELEASE);
  arch_tlb_flush(mm->root,va,size);
  if(mm->active&(1UL<<cpuid()))mm->seen[cpuid()]=mm->generation;
  pop_off();
}
void tlb_gather_begin(struct tlb_gather *g,pagetable_t root)
{ memset(g,0,sizeof(*g));g->root=root;g->first=~0UL; }
void tlb_gather_finish(struct tlb_gather *g)
{
  if(g->first==~0UL)return;
  struct proc *p=myproc();
  if(p && p->mm->root==g->root)tlb_flush_mm_range(p->mm,g->first,g->end-g->first);
  else arch_tlb_flush(g->root,g->first,g->end-g->first);
  // 所有相关 CPU 确认后才能归还页面。
  for(uint i=0;i<g->count;i++)kfree(g->retired[i]);
  g->count=0;g->first=~0UL;g->end=0;
}
void tlb_gather_add(struct tlb_gather *g,uint64 va,uint64 pa,int retire)
{
  if(g->count==32)tlb_gather_finish(g);
  if(va<g->first)g->first=va;
  if(va+PGSIZE>g->end)g->end=va+PGSIZE;
  if(retire)g->retired[g->count++]=(void *)pa_to_kva(pa);
}

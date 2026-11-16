#include "types.h"
#include "param.h"
#include "arch.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "boot/boot.h"

void aspace_init(struct mm_context *mm,pagetable_t root)
{ memset(mm,0,sizeof(*mm));mm->ref=1;mm->root=root;mm->generation=1; }
void aspace_enter(struct mm_context *mm)
{
  // CLONE_VM remains disabled; each current task owns a distinct aspace.
  push_off();
  uint slot=cpuid();
  uint64 previous=__atomic_fetch_or(&mm->active,1UL<<slot,__ATOMIC_SEQ_CST);
  if(previous&~(1UL<<slot))panic("concurrent execution of unshared mm");
  uint64 generation=__atomic_load_n(&mm->generation,__ATOMIC_ACQUIRE);
  if(mm->seen[slot]!=generation){arch_tlb_flush_local_all();mm->seen[slot]=generation;}
  pop_off();
}
void aspace_leave(struct mm_context *mm)
{ push_off();__atomic_fetch_and(&mm->active,~(1UL<<cpuid()),__ATOMIC_RELEASE);pop_off(); }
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
  if(p && p->pagetable==g->root)tlb_flush_mm_range(p->mm,g->first,g->end-g->first);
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

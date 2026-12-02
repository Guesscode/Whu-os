// SysV IPC_PRIVATE and shared anonymous mappings own their backing pages.
#include "types.h"
#include "param.h"
#include "arch.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "linux_shm.h"

#define SHM_SLOTS 64
#define SHM_POINTERS (PGSIZE / sizeof(void *))
#define SHM_CHUNKS (LINUX_MAP_LIMIT / PGSIZE / SHM_POINTERS)
struct shm_segment {
  int id, slot, removed;
  uint refs, pages;
  uint64 size;
  char **chunk[SHM_CHUNKS];
};
struct linux_shm_attachment {
  struct shm_segment *segment;
  uint64 start;
  uint refs,prot;
};
_Static_assert(sizeof(struct shm_segment) <= PGSIZE, "segment fits one page");
static struct {
  struct spinlock lock;
  struct shm_segment *slot[SHM_SLOTS];
  uint next_id;
} shm;

void linux_shm_init(void)
{ initlock(&shm.lock,"SysV private segments");shm.next_id=1; }

static void segment_free(struct shm_segment *s)
{
  for(uint i=0;i<SHM_CHUNKS;i++)if(s->chunk[i]) {
    for(uint j=0;j<SHM_POINTERS;j++)if(s->chunk[i][j])kfree(s->chunk[i][j]);
    kfree(s->chunk[i]);
  }
  kfree(s);
}
static struct shm_segment *segment_alloc(uint64 size)
{
  struct shm_segment *s=(void *)kalloc();
  if(!s)return 0;
  memset(s,0,PGSIZE);s->size=size;s->pages=PGROUNDUP(size)/PGSIZE;
  for(uint i=0;i<s->pages;i++) {
    uint chunk=i/SHM_POINTERS;
    if(!s->chunk[chunk]) {
      s->chunk[chunk]=(void *)kalloc();
      if(!s->chunk[chunk]){segment_free(s);return 0;}
      memset(s->chunk[chunk],0,PGSIZE);
    }
    char *p=kalloc();
    if(!p){segment_free(s);return 0;}
    memset(p,0,PGSIZE);s->chunk[chunk][i%SHM_POINTERS]=p;
  }
  return s;
}
// The table holds one reference until RMID and the last attachment/temp pin.
static int retire_locked(struct shm_segment *s)
{
  if(!s->removed || s->refs!=1)return 0;
  if(shm.slot[s->slot]!=s)panic("shm table reference");
  shm.slot[s->slot]=0;s->refs=0;return 1;
}
static void segment_put(struct shm_segment *s)
{
  // An anonymous segment has one attachment and never enters the SysV table.
  if(!s->id){segment_free(s);return;}
  acquire(&shm.lock);
  if(s->refs<=1)panic("shm reference underflow");
  s->refs--;
  int retired=retire_locked(s);
  release(&shm.lock);
  if(retired)segment_free(s);
}
static struct shm_segment *segment_find(int id)
{
  for(uint i=0;i<SHM_SLOTS;i++)if(shm.slot[i] && shm.slot[i]->id==id)return shm.slot[i];
  return 0;
}
static struct linux_shm_attachment *attachment_alloc(struct shm_segment *s,uint prot)
{
  struct linux_shm_attachment *a=(void *)kalloc();
  if(!a){segment_put(s);return 0;}
  memset(a,0,sizeof(*a));a->segment=s;a->refs=1;a->prot=prot;
  return a;
}
struct linux_shm_attachment *linux_shm_anon(uint64 size)
{
  struct shm_segment *s=segment_alloc(size);
  return s ? attachment_alloc(s,7) : 0;
}
void linux_shm_get(struct linux_shm_attachment *a)
{ if(!__atomic_fetch_add(&a->refs,1,__ATOMIC_RELAXED))panic("shm dead attachment"); }
void linux_shm_put(struct linux_shm_attachment *a)
{
  uint old=__atomic_fetch_sub(&a->refs,1,__ATOMIC_ACQ_REL);
  if(!old)panic("shm attachment underflow");
  if(old==1){segment_put(a->segment);kfree(a);}
}
void *linux_shm_page(struct linux_shm_attachment *a,uint64 offset)
{
  uint64 page=offset/PGSIZE;
  if(offset%PGSIZE || page>=a->segment->pages)panic("shm page offset");
  return a->segment->chunk[page/SHM_POINTERS][page%SHM_POINTERS];
}
uint linux_shm_prot(struct linux_shm_attachment *a) {return a->prot;}
uint64 linux_shm_start(struct linux_shm_attachment *a) {return a->start;}
void linux_shm_set_start(struct linux_shm_attachment *a,uint64 start)
{ if(a->start)panic("shm attachment republish");a->start=start; }

uint64 sys_linux_shmget(void)
{
  int key,flags;uint64 size;
  argint(0,&key);argaddr(1,&size);argint(2,&flags);
  if(!size || size>LINUX_MAP_LIMIT)return -22;
  if((uint)flags&~(0777U|01000U|02000U))return -22;
  if(key)return -95; // No named keys, IPC namespaces, huge pages or metadata ABI.
  struct shm_segment *s=segment_alloc(size);
  if(!s)return -12;
  acquire(&shm.lock);
  uint slot=0;while(slot<SHM_SLOTS && shm.slot[slot])slot++;
  if(slot==SHM_SLOTS || shm.next_id>0x7fffffffU) {
    release(&shm.lock);segment_free(s);return -28;
  }
  s->id=shm.next_id++;s->slot=slot;s->refs=1;shm.slot[slot]=s;
  int id=s->id;release(&shm.lock);return id;
}
uint64 sys_linux_shmat(void)
{
  int id,flags;uint64 address;
  argint(0,&id);argaddr(1,&address);argint(2,&flags);
  if((uint)flags&~(010000U|020000U))return -95; // READONLY; RND with NULL is inert.
  if(address)return -95; // Automatic placement only; no SHM_REMAP/SHM_EXEC.
  acquire(&shm.lock);
  struct shm_segment *s=segment_find(id);
  if(s)s->refs++;
  release(&shm.lock);
  if(!s)return -22;
  struct linux_shm_attachment *a=attachment_alloc(s,(flags&010000U)?1:3);
  if(!a)return -12;
  uint64 result=linux_shm_map(myproc(),a,s->size,a->prot);
  linux_shm_put(a);return result;
}
uint64 sys_linux_shmctl(void)
{
  int id,command;argint(0,&id);argint(1,&command);
  // IPC_64 changes the unused metadata layout, not IPC_RMID's operation.
  if(command && command!=0x100)return -95;
  acquire(&shm.lock);
  struct shm_segment *s=segment_find(id);
  if(!s){release(&shm.lock);return -22;}
  s->removed=1;int retired=retire_locked(s);
  release(&shm.lock);
  if(retired)segment_free(s);
  return 0;
}
uint64 sys_linux_shmdt(void)
{ uint64 address;argaddr(0,&address);return linux_shm_detach(myproc(),address); }

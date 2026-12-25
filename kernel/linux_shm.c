// SysV segments and shared anonymous mappings own their backing pages.
#include "types.h"
#include "param.h"
#include "arch.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "linux_shm.h"
#include "linux_ipc_ids.h"
#include "boot/boot.h"

#define SHM_SLOTS LINUX_SHM_SLOTS
#define SHM_POINTERS (PGSIZE / sizeof(void *))
#define SHM_CHUNKS (LINUX_MAP_LIMIT / PGSIZE / SHM_POINTERS)
#define IPC_PRIVATE 0
#define IPC_CREAT 01000U
#define IPC_EXCL 02000U
#define SHM_RDONLY 010000U
#define SHM_RND 020000U
#define SHM_REMAP 040000U
#define IPC_64 0x100
#define SHM_DEST 01000U
#define SHM_LOCKED 02000U

enum { IPC_RMID, IPC_SET, IPC_STAT, IPC_INFO, SHM_LOCK = 11, SHM_UNLOCK,
       SHM_STAT, SHM_INFO, SHM_STAT_ANY };
enum { SHM_CREATE = -4096 }; // Internal key lookup result, never a user errno.

struct shm_perm64 {
  int key;
  uint uid, gid, cuid, cgid, mode;
  ushort sequence, padding;
  uint reserved;
  uint64 unused[2];
};

struct shm_status64 {
  struct shm_perm64 perm;
  uint64 size;
  long atime, dtime, ctime;
  int cpid, lpid;
  uint64 nattch, unused[2];
};

struct shm_info64 {
  int used_ids;
  uint padding;
  uint64 total, resident, swapped, swap_attempts, swap_successes;
};

struct shm_limits64 {
  uint64 max, min, ids, segments, pages, unused[4];
};

struct shm_change {
  int count;
  uint opened, closed;
};

struct shm_credentials {
  uint euid, egid, fsgid;
  const struct linux_groups *groups;
  int cap_ipc_owner, cap_sys_admin, cap_ipc_lock;
};

_Static_assert(sizeof(struct shm_perm64) == 48 && sizeof(struct shm_status64) == 112,
               "Linux LP64 shmid64_ds ABI");
_Static_assert(sizeof(struct shm_info64) == 48 && sizeof(struct shm_limits64) == 72,
               "Linux LP64 shared memory information structs");

struct shm_segment {
  int id, slot, removed;
  uint refs, pages;
  uint64 size;
  struct shm_status64 status;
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
  struct shm_change change[SHM_SLOTS];
  struct linux_ipc_ids ids;
  uint64 max_bytes;
} shm;

void linux_shm_init(void)
{
  initlock(&shm.lock, "SysV shared memory");
  shm.max_bytes = LINUX_SHM_MAX_BYTES;
  shm.ids.next = -1;
  // Keep the existing starting ID for automatic allocations.
  shm.ids.sequence[0] = 1;
}

int
linux_shm_next_id(void)
{
  acquire(&shm.lock);
  int value = shm.ids.next;
  release(&shm.lock);
  return value;
}

void
linux_shm_set_next_id(int value)
{
  acquire(&shm.lock);
  shm.ids.next = value;
  release(&shm.lock);
}

uint64
linux_shm_max_bytes(void)
{
  acquire(&shm.lock);
  uint64 limit = shm.max_bytes;
  release(&shm.lock);
  return limit;
}

int
linux_shm_set_max_bytes(uint64 limit)
{
  if (limit > LINUX_SHM_MAX_BYTES) return -22;
  acquire(&shm.lock);
  shm.max_bytes = limit;
  release(&shm.lock);
  return 0;
}

static long
wall_seconds(void)
{
  uint64 ns;
  return boot_realtime_ns(&ns) < 0 ? 0 : ns / 1000000000UL;
}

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
  s->id = -1;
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
  if (s->status.nattch) panic("shm retired with live VMAs");
  linux_ipc_id_release(&shm.ids, s->id);
  shm.slot[s->slot]=0;s->refs=0;
  return 1;
}
static void segment_put(struct shm_segment *s)
{
  // An anonymous segment has one attachment and never enters the SysV table.
  if(s->id < 0){segment_free(s);return;}
  acquire(&shm.lock);
  if(s->refs<=1)panic("shm reference underflow");
  s->refs--;
  int retired=retire_locked(s);
  release(&shm.lock);
  if(retired)segment_free(s);
}
static struct shm_segment *segment_find(int id, int by_index)
{
  int slot = linux_ipc_id_slot(&shm.ids, id);
  if (slot < 0) return 0;
  struct shm_segment *s = shm.slot[slot];
  return s && (by_index || s->id == id) ? s : 0;
}

static struct shm_credentials
shm_task_credentials(const struct proc *p)
{
  return (struct shm_credentials){
    .euid = p->uids.effective, .egid = p->gids.effective, .fsgid = p->gids.filesystem,
    .groups = p->supplementary_groups,
    .cap_ipc_owner = !!(p->caps.effective & LINUX_CAP_IPC_OWNER),
    .cap_sys_admin = !!(p->caps.effective & LINUX_CAP_SYS_ADMIN),
    .cap_ipc_lock = !!(p->caps.effective & LINUX_CAP_IPC_LOCK),
  };
}

static int
shm_owned_by(const struct shm_perm64 *perm, const struct shm_credentials *cred)
{
  return cred->euid == perm->uid || cred->euid == perm->cuid;
}

static int
shm_access(const struct shm_perm64 *perm, const struct shm_credentials *cred, uint requested)
{
  if (cred->cap_ipc_owner) return 1;
  uint mode = perm->mode;
  if (shm_owned_by(perm, cred)) {
    mode >>= 6;
  } else if (cred->fsgid == perm->gid || cred->fsgid == perm->cgid ||
             linux_groups_contains(cred->groups, perm->gid) ||
             linux_groups_contains(cred->groups, perm->cgid)) {
    mode >>= 3;
  }
  // An access bit requested in any of the three classes has the same meaning.
  requested = requested | (requested >> 3) | (requested >> 6);
  return !(requested & ~mode & 07U);
}

// SHM_CREATE leaves creation to the caller.
static int
key_lookup_locked(int key, uint64 size, uint flags, const struct shm_credentials *cred)
{
  if(key==IPC_PRIVATE)return SHM_CREATE;
  for(uint i=0;i<SHM_SLOTS;i++) {
    struct shm_segment *s=shm.slot[i];
    if(!s || s->status.perm.key!=key)continue;
    if((flags&(IPC_CREAT|IPC_EXCL))==(IPC_CREAT|IPC_EXCL))return -17;
    if(size>s->size)return -22;
    if (!shm_access(&s->status.perm, cred, flags & 0777U)) return -13;
    return s->id;
  }
  return flags&IPC_CREAT ? SHM_CREATE : -2;
}

static int
segment_publish_locked(struct shm_segment *s, int key, int flags, int pid,
                       const struct shm_credentials *cred)
{
  uint slot=0;
  while (slot < SHM_SLOTS && shm.slot[slot]) slot++;
  if (slot == SHM_SLOTS) return -28;
  int id = linux_ipc_id_claim(&shm.ids, slot);
  if (id < 0) return id;
  s->id = id;
  s->slot=slot;
  s->refs=1;
  s->status.perm.key = key;
  s->status.perm.uid = s->status.perm.cuid = cred->euid;
  s->status.perm.gid = s->status.perm.cgid = cred->egid;
  s->status.perm.mode = flags & 0777;
  s->status.perm.sequence = (uint)id >> IPC_INDEX_BITS;
  s->status.size = s->size;
  s->status.cpid = pid;
  s->status.ctime = wall_seconds();
  shm.slot[slot]=s;
  return s->id;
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

// VMA tables here are committed views or the next view under its caller's PT
// lock. A temporary table reference never affects the public attachment count.
int
linux_shm_vmas(const struct linux_vma_table *before, const struct linux_vma_table *after,
               uint64 start, uint64 end, int removing, int pid)
{
  int present = 0;
  acquire(&shm.lock);
  memset(shm.change, 0, sizeof(shm.change));
  for (uint i = 0; before && i < before->count; i++) {
    struct linux_vma *v = linux_vma_at(before, i);
    if (!v->shm || v->shm->segment->id < 0 || v->start >= v->end) continue;
    struct shm_change *c = &shm.change[v->shm->segment->slot];
    c->count--;
    if (removing && v->start < end && start < v->end) {
      c->closed = 1;
      if (v->start < start || end < v->end) c->opened = 1;
    }
  }
  for (uint i = 0; after && i < after->count; i++) {
    struct linux_vma *v = linux_vma_at(after, i);
    if (!v->shm || v->shm->segment->id < 0 || v->start >= v->end) continue;
    shm.change[v->shm->segment->slot].count++;
    present = 1;
  }
  long now = wall_seconds();
  for (uint i = 0; i < SHM_SLOTS; i++) {
    struct shm_change c = shm.change[i];
    if (!c.count && !c.opened && !c.closed) continue;
    struct shm_segment *s = shm.slot[i];
    if (!s || (c.count < 0 && s->status.nattch < (uint)-c.count)) panic("shm VMA count");
    s->status.nattch += c.count;
    if (c.count > 0 || c.opened) s->status.atime = now;
    if (c.count < 0 || c.closed) s->status.dtime = now;
    s->status.lpid = pid;
  }
  release(&shm.lock);
  return present;
}

static int
shm_get(struct proc *p, const struct shm_credentials *cred, int key, uint64 size, uint flags)
{
  if (flags & ~(0777U | IPC_CREAT | IPC_EXCL)) return -22;

  acquire(&shm.lock);
  int result = key_lookup_locked(key, size, flags, cred);
  if (result == SHM_CREATE && (!size || size > shm.max_bytes)) result = -22;
  release(&shm.lock);
  if (result != SHM_CREATE) return result;

  // Check the key and current limit again after allocating without the lock.
  struct shm_segment *s=segment_alloc(size);
  int pid = proc_tgid(p);
  acquire(&shm.lock);
  result = key_lookup_locked(key, size, flags, cred);
  if (result == SHM_CREATE) {
    if (size > shm.max_bytes) result = -22;
    else result = s ? segment_publish_locked(s, key, flags, pid, cred) : -12;
    if (result >= 0) s = 0;
  }
  release(&shm.lock);
  if(s)segment_free(s);
  return result;
}

uint64
sys_linux_shmget(void)
{
  int key, flags;
  uint64 size;
  argint(0, &key);
  argaddr(1, &size);
  argint(2, &flags);
  struct proc *p = myproc();
  struct shm_credentials cred = shm_task_credentials(p);
  return shm_get(p, &cred, key, size, flags);
}

static uint64
shm_attach(struct proc *p, const struct shm_credentials *cred, int id, uint64 address, uint flags)
{
  if (flags & ~(SHM_RDONLY | SHM_RND | SHM_REMAP)) return -95;
  // The guest arena excludes the first page. Preserve the distinction
  // between an explicit address rounding into that page and an automatic map.
  if (address && address < PGSIZE) return -22;
  // RV and LA use the page size as SHMLBA.
  if (flags & SHM_RND) address = PGROUNDDOWN(address);
  if (address % PGSIZE || (!address && (flags & SHM_REMAP))) return -22;

  uint requested = (flags & SHM_RDONLY) ? 0444U : 0666U;
  acquire(&shm.lock);
  struct shm_segment *s = segment_find(id, 0);
  if (!s || !shm_access(&s->status.perm, cred, requested)) {
    int error = s ? -13 : -22;
    release(&shm.lock);
    return error;
  }
  s->refs++;
  release(&shm.lock);
  struct linux_shm_attachment *a = attachment_alloc(s, (flags & SHM_RDONLY) ? 1 : 3);
  if (!a) return -12;
  uint64 result = linux_shm_map(p, a, address, s->size, a->prot, flags & SHM_REMAP);
  linux_shm_put(a);
  return result;
}

uint64
sys_linux_shmat(void)
{
  int id, flags;
  uint64 address;
  argint(0, &id);
  argaddr(1, &address);
  argint(2, &flags);
  struct proc *p = myproc();
  struct shm_credentials cred = shm_task_credentials(p);
  return shm_attach(p, &cred, id, address, flags);
}

static int
shm_copyout(struct proc *p, uint64 address, void *data, uint size)
{
  linux_mmap_prepare_user(p, address, size, 2);
  return copyout(p->mm->root, p->mm->sz, address, data, size) < 0 ? -14 : 0;
}

int
linux_shm_proc_info(uint slot, struct linux_shm_proc_info *out)
{
  if (slot >= SHM_SLOTS) return 0;
  acquire(&shm.lock);
  struct shm_segment *segment = shm.slot[slot];
  if (!segment) {
    release(&shm.lock);
    return 0;
  }
  const struct shm_status64 *status = &segment->status;
  *out = (struct linux_shm_proc_info){
    .key = status->perm.key, .id = segment->id, .mode = status->perm.mode,
    .cpid = status->cpid, .lpid = status->lpid, .uid = status->perm.uid,
    .gid = status->perm.gid, .cuid = status->perm.cuid, .cgid = status->perm.cgid,
    .size = status->size, .nattch = status->nattch, .atime = status->atime,
    .dtime = status->dtime, .ctime = status->ctime,
    .rss = (uint64)segment->pages * PGSIZE,
  };
  release(&shm.lock);
  return 1;
}

static int
shm_information(struct proc *p, int command, uint64 address)
{
  struct shm_info64 info = {0};
  struct shm_limits64 limits = { .min = 1, .ids = SHM_SLOTS, .segments = SHM_SLOTS,
    .pages = LINUX_SHM_MAX_PAGES };
  int highest = 0;
  acquire(&shm.lock);
  limits.max = shm.max_bytes;
  for (uint i = 0; i < SHM_SLOTS; i++) {
    if (!shm.slot[i]) continue;
    int index = (uint)shm.slot[i]->id & IPC_INDEX_MASK;
    if (index > highest) highest = index;
    info.used_ids++;
    info.total += shm.slot[i]->pages;
  }
  release(&shm.lock);
  // Shared backing pages are allocated eagerly and cannot be swapped out.
  info.resident = info.total;
  int result = command == SHM_INFO ? shm_copyout(p, address, &info, sizeof(info)) :
                                   shm_copyout(p, address, &limits, sizeof(limits));
  return result ? result : highest;
}

static int
shm_control(struct proc *p, const struct shm_credentials *cred, int id, int command, uint64 address)
{
  command &= ~IPC_64;
  if (id < 0) return -22;
  if (command == SHM_INFO || command == IPC_INFO) return shm_information(p, command, address);
  struct shm_status64 status = {0};
  if (command == IPC_SET) {
    linux_mmap_prepare_user(p, address, sizeof(status), 1);
    if (copyin(p->mm->root, p->mm->sz, (char *)&status, address, sizeof(status)) < 0) return -14;
  }
  int by_slot = command == SHM_STAT || command == SHM_STAT_ANY;
  acquire(&shm.lock);
  struct shm_segment *s = segment_find(id, by_slot);
  if (!s) { release(&shm.lock); return -22; }
  struct shm_perm64 *perm = &s->status.perm;
  if ((command == IPC_RMID || command == IPC_SET) &&
      !cred->cap_sys_admin && !shm_owned_by(perm, cred)) {
    release(&shm.lock);
    return -1;
  }
  int retired = 0, output = 0, result = 0;
  switch (command) {
  case IPC_RMID:
    perm->key = IPC_PRIVATE;
    perm->mode |= SHM_DEST;
    s->removed = 1;
    retired = retire_locked(s);
    break;
  case IPC_SET:
    if (status.perm.uid == (uint)-1 || status.perm.gid == (uint)-1) {
      result = -22;
      break;
    }
    perm->uid = status.perm.uid;
    perm->gid = status.perm.gid;
    perm->mode = (perm->mode & ~0777U) | (status.perm.mode & 0777U);
    s->status.ctime = wall_seconds();
    break;
  case IPC_STAT:
  case SHM_STAT:
  case SHM_STAT_ANY:
    if (command != SHM_STAT_ANY && !shm_access(perm, cred, 0444U)) {
      result = -13;
      break;
    }
    status = s->status;
    output = 1;
    if (by_slot) result = s->id;
    break;
  case SHM_LOCK:
  case SHM_UNLOCK:
    // Unprivileged locking requires per-UID RLIMIT_MEMLOCK accounting.
    if (!cred->cap_ipc_lock && (command == SHM_LOCK || !shm_owned_by(perm, cred))) {
      result = -1;
      break;
    }
    if (command == SHM_LOCK) perm->mode |= SHM_LOCKED;
    else perm->mode &= ~SHM_LOCKED;
    break;
  default:
    result = -22;
  }
  release(&shm.lock);
  if (retired) segment_free(s);
  if (output && shm_copyout(p, address, &status, sizeof(status))) return -14;
  return result;
}

uint64
sys_linux_shmctl(void)
{
  int id, command;
  uint64 address;
  argint(0, &id);
  argint(1, &command);
  argaddr(2, &address);
  struct proc *p = myproc();
  struct shm_credentials cred = shm_task_credentials(p);
  return shm_control(p, &cred, id, command, address);
}

uint64 sys_linux_shmdt(void)
{ uint64 address;argaddr(0,&address);return linux_shm_detach(myproc(),address); }

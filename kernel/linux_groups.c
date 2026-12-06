#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"

#define LINUX_GROUPS_MAX 65536U
#define GIDS_PER_PAGE (PGSIZE / sizeof(uint))
#define GROUPS_PAGES ((LINUX_GROUPS_MAX + GIDS_PER_PAGE - 1) / GIDS_PER_PAGE)

// Each task owns a reference. Clone can share the list because setgroups
// prepares a replacement without mutating the published group IDs.
struct linux_groups {
  uint refs, count;
  uint *pages[GROUPS_PAGES];
};

_Static_assert(sizeof(struct linux_groups) <= PGSIZE, "group list descriptor fits one page");
_Static_assert(sizeof(uint) == 4, "Linux gid_t ABI");

struct linux_groups *
linux_groups_get(struct linux_groups *groups)
{
  if (groups) __atomic_add_fetch(&groups->refs, 1, __ATOMIC_RELAXED);
  return groups;
}

void
linux_groups_put(struct linux_groups *groups)
{
  if (!groups || __atomic_sub_fetch(&groups->refs, 1, __ATOMIC_ACQ_REL)) return;
  for (uint i = 0; i < GROUPS_PAGES && groups->pages[i]; i++)
    kfree(groups->pages[i]);
  kfree(groups);
}

static uint *
group_at(const struct linux_groups *groups, uint index)
{
  return &groups->pages[index / GIDS_PER_PAGE][index % GIDS_PER_PAGE];
}

int
linux_groups_contains(const struct linux_groups *groups, uint gid)
{
  uint low = 0, high = groups ? groups->count : 0;
  while (low < high) {
    uint middle = low + (high - low) / 2;
    uint entry = *group_at(groups, middle);
    if (entry < gid) low = middle + 1;
    else if (entry > gid) high = middle;
    else return 1;
  }
  return 0;
}

static void
group_sift_down(struct linux_groups *groups, uint parent, uint count)
{
  uint gid = *group_at(groups, parent);
  while (parent < count / 2) {
    uint child = parent * 2 + 1;
    if (child + 1 < count && *group_at(groups, child) < *group_at(groups, child + 1))
      child++;
    uint next = *group_at(groups, child);
    if (gid >= next) break;
    *group_at(groups, parent) = next;
    parent = child;
  }
  *group_at(groups, parent) = gid;
}

static void
group_sort(struct linux_groups *groups)
{
  uint count = groups->count;
  for (uint start = count / 2; start; start--)
    group_sift_down(groups, start - 1, count);
  while (count > 1) {
    uint *last = group_at(groups, --count);
    uint *first = group_at(groups, 0);
    uint saved = *last;
    *last = *first;
    *first = saved;
    group_sift_down(groups, 0, count);
  }
}

uint64
sys_linux_getgroups(void)
{
  int size;
  uint64 address;
  argint(0, &size);
  argaddr(1, &address);
  if (size < 0) return -22;

  struct proc *p = myproc();
  struct linux_groups *groups = p->supplementary_groups;
  uint count = groups ? groups->count : 0;
  if (!size || !count) return count;
  if ((uint)size < count) return -22;
  uint bytes = count * sizeof(uint);
  if (address > MAXVA - bytes) return -14;
  for (uint offset = 0; offset < bytes; offset += PGSIZE) {
    uint span = bytes - offset < PGSIZE ? bytes - offset : PGSIZE;
    linux_mmap_prepare_user(p, address + offset, span, 2);
    if (copyout(p->mm->root, p->mm->sz, address + offset,
                (char *)groups->pages[offset / PGSIZE], span) < 0)
      return -14;
  }
  return count;
}

static int
groups_from_user(struct proc *p, uint64 address, uint count, struct linux_groups **out)
{
  uint bytes = count * sizeof(uint);
  if (address > MAXVA - bytes) return -14;
  struct linux_groups *groups = (void *)kalloc();
  if (!groups) return -12;
  memset(groups, 0, sizeof(*groups));
  groups->refs = 1;
  groups->count = count;

  int error;
  for (uint offset = 0; offset < bytes; offset += PGSIZE) {
    uint *page = (void *)kalloc();
    if (!page) { error = -12; goto fail; }
    groups->pages[offset / PGSIZE] = page;
    uint span = bytes - offset < PGSIZE ? bytes - offset : PGSIZE;
    linux_mmap_prepare_user(p, address + offset, span, 1);
    if (copyin(p->mm->root, p->mm->sz, (char *)page, address + offset, span) < 0) {
      error = -14;
      goto fail;
    }
    for (uint i = 0; i < span / sizeof(*page); i++) {
      if (page[i] == (uint)-1) {
        error = -22;
        goto fail;
      }
    }
  }
  group_sort(groups);
  *out = groups;
  return 0;

fail:
  linux_groups_put(groups);
  return error;
}

uint64
sys_linux_setgroups(void)
{
  int size;
  uint64 address;
  argint(0, &size);
  argaddr(1, &address);
  struct proc *p = myproc();
  if (!(p->caps.effective & LINUX_CAP_SETGID)) return -1;
  if ((uint)size > LINUX_GROUPS_MAX) return -22;
  struct linux_groups *replacement = 0;
  if (size) {
    int error = groups_from_user(p, address, size, &replacement);
    if (error) return error;
  }
  struct linux_groups *old = p->supplementary_groups;
  p->supplementary_groups = replacement;
  linux_groups_put(old);
  return 0;
}

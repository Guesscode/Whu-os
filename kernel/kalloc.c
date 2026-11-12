#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "spinlock.h"
#include "defs.h"
#include "boot/boot.h"

struct run { struct run *next; };

static struct {
  struct spinlock lock;
  struct run *free;
  struct boot_range usable[BOOT_MAX_RAM + BOOT_MAX_RESERVED];
  uint usable_count;
} kmem;

static void add_usable(uint64 first, uint64 end)
{
  if (first > ~0UL - (PGSIZE - 1))
    return;
  first = PGROUNDUP(first);
  end = PGROUNDDOWN(end);
  if (first >= end)
    return;
  if (kmem.usable_count == BOOT_MAX_RAM + BOOT_MAX_RESERVED)
    panic("usable memory capacity");
  kmem.usable[kmem.usable_count++] = (struct boot_range){first, end};
  for (uint64 pa = first; pa < end; pa += PGSIZE) {
    struct run *r = (void *)pa_to_kva(pa);
    r->next = kmem.free;
    kmem.free = r;
  }
}

void kinit(void)
{
  initlock(&kmem.lock, "pages");
  const struct boot_resources *b = &boot_info.resources;
  for (uint i = 0; i < b->ram_count; i++) {
    uint64 cursor = b->ram[i].start, end = b->ram[i].end;
    for (uint j = 0; j < b->reserved_count && cursor < end; j++) {
      uint64 lo = PGROUNDDOWN(b->reserved[j].start);
      if (b->reserved[j].end > ~0UL - (PGSIZE - 1))
        panic("reserved memory overflow");
      uint64 hi = PGROUNDUP(b->reserved[j].end);
      if (hi <= cursor || lo >= end)
        continue;
      if (lo > cursor)
        add_usable(cursor, lo < end ? lo : end);
      if (hi > cursor)
        cursor = hi;
    }
    add_usable(cursor, end);
  }
}

static int owns_page(uint64 pa)
{
  if (pa & (PGSIZE - 1))
    return 0;
  uint lo = 0, hi = kmem.usable_count;
  while (lo < hi) {
    uint mid = lo + (hi - lo) / 2;
    if (pa < kmem.usable[mid].start)
      hi = mid;
    else if (pa >= kmem.usable[mid].end)
      lo = mid + 1;
    else
      return 1;
  }
  return 0;
}

void *kalloc(void)
{
  acquire(&kmem.lock);
  struct run *r = kmem.free;
  if (r)
    kmem.free = r->next;
  release(&kmem.lock);
  return r;
}

void kfree(void *p)
{
  if (!p || pa_to_kva(kva_to_pa((uint64)p)) != (uint64)p ||
      !owns_page(kva_to_pa((uint64)p)))
    panic("kfree: page not owned by allocator");
  struct run *r = p;
  acquire(&kmem.lock);
  r->next = kmem.free;
  kmem.free = r;
  release(&kmem.lock);
}

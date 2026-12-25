#ifndef WHU_LINUX_IPC_IDS_H
#define WHU_LINUX_IPC_IDS_H

#include "types.h"

#define IPC_INDEX_BITS 15
#define IPC_INDEX_COUNT (1U << IPC_INDEX_BITS)
#define IPC_INDEX_MASK (IPC_INDEX_COUNT - 1)

// A restored identifier can name a logical index well above the number of
// live objects. The table maps logical indices to bounded backing slots.
// The owning subsystem's lock covers allocation, release and the next-ID hint.
struct linux_ipc_ids {
  uchar slots[IPC_INDEX_COUNT]; // Physical slot plus one, or zero for no object.
  uint sequence[IPC_INDEX_COUNT];
  int next;
};

static inline int
linux_ipc_id_slot(const struct linux_ipc_ids *ids, int id)
{
  // Linux STAT and STAT_ANY use the index encoded in the argument.
  // Other operations still match the complete ID in the caller.
  if (id < 0) return -1;
  return (int)ids->slots[(uint)id & IPC_INDEX_MASK] - 1;
}

static inline int
linux_ipc_id_claim(struct linux_ipc_ids *ids, uint slot)
{
  int id = ids->next;
  uint index = (uint)id & IPC_INDEX_MASK;
  if (id < 0 || ids->slots[index]) {
    index = slot;
    while (ids->slots[index] || ids->sequence[index] > 0xffffU) {
      index = (index + 1) & IPC_INDEX_MASK;
      if (index == slot) return -28;
    }
    id = (ids->sequence[index] << IPC_INDEX_BITS) | index;
  }
  uint sequence = (uint)id >> IPC_INDEX_BITS;
  if (ids->sequence[index] <= sequence) ids->sequence[index] = sequence + 1;
  ids->slots[index] = slot + 1;
  ids->next = -1;
  return id;
}

static inline void
linux_ipc_id_release(struct linux_ipc_ids *ids, int id)
{
  ids->slots[(uint)id & IPC_INDEX_MASK] = 0;
}

#endif

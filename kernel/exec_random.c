#include "types.h"
#include "arch.h"
#include "spinlock.h"
#include "defs.h"
#include "chacha20.h"

// A boot-seeded stream only for AT_RANDOM, not a general entropy service.
// One block per exec; discard unused bytes and refuse counter wrap/reuse.
static struct spinlock random_lock;
static uchar random_key[32];
static uint64 next_block;
static int seeded;

// Primary CPU, before secondaries or user processes. Null means no source.
void exec_random_init(const uchar *seed)
{
  initlock(&random_lock, "exec random");
  if (seed) {
    memmove(random_key, seed, sizeof(random_key));
    seeded = 1;
  }
}

int exec_random(uchar out[16])
{
  const uchar nonce[12] = {0};
  uchar block[64];
  acquire(&random_lock);
  if (!seeded || next_block > 0xffffffffUL) {
    release(&random_lock);
    return -1;
  }
  chacha20_block(block, random_key, (uint32)next_block++, nonce);
  memmove(out, block, 16);
  for (uint i = 0; i < sizeof(block); i++) ((volatile uchar *)block)[i] = 0;
  release(&random_lock);
  return 0;
}

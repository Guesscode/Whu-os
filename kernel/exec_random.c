#include "types.h"
#include "arch.h"
#include "spinlock.h"
#include "defs.h"
#include "chacha20.h"

// Two boot-seeded domains, not a general entropy/reseeding service. AT_RANDOM
// uses nonce zero; user random bytes use nonce one and an independent counter.
// Never reuse a block in either domain, including after user copyout failure.
static struct spinlock random_lock;
static uchar random_key[32];
static uint64 next_block;
static uint64 next_user_block;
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

// Boot publishes the trusted seed before starting the other CPUs. Output
// generation leaves this initialization credit unchanged, as Linux reports it.
int user_random_entropy_bits(void)
{
  return seeded ? 8 * sizeof(random_key) : 0;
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

// Kernel buffer only, at most four blocks. Return EAGAIN without a boot seed,
// EIO at domain exhaustion, and EINVAL for an invalid internal request.
int user_random(uchar *out, uint length)
{
  if (length > 256 || (length && !out)) return -22;
  if (!length) return 0;
  const uchar nonce[12] = {1};
  uint blocks = (length + 63) / 64;
  acquire(&random_lock);
  if (!seeded) { release(&random_lock); return -11; }
  // Reserve the complete request before generating; an error cannot wrap or
  // partially advance the counter. The value 2^32 itself is exhausted.
  if (next_user_block > 0x100000000UL - blocks) {
    release(&random_lock);
    return -5;
  }
  uchar block[64];
  for (uint done = 0; done < length;) {
    chacha20_block(block, random_key, (uint32)next_user_block++, nonce);
    uint n = length - done;
    if (n > sizeof(block)) n = sizeof(block);
    memmove(out + done, block, n);
    done += n;
  }
  for (uint i = 0; i < sizeof(block); i++) ((volatile uchar *)block)[i] = 0;
  release(&random_lock);
  return 0;
}

#include "chacha20.h"

static uint32 load32(const uchar *p)
{ return (uint32)p[0] | (uint32)p[1]<<8 | (uint32)p[2]<<16 | (uint32)p[3]<<24; }
static uint32 rotate(uint32 x, uint n)
{ return (x << n) | (x >> (32 - n)); }
static void quarter(uint32 *a, uint32 *b, uint32 *c, uint32 *d)
{
  *a += *b; *d = rotate(*d ^ *a, 16);
  *c += *d; *b = rotate(*b ^ *c, 12);
  *a += *b; *d = rotate(*d ^ *a, 8);
  *c += *d; *b = rotate(*b ^ *c, 7);
}

void chacha20_block(uchar out[64], const uchar key[32], uint32 counter,
                    const uchar nonce[12])
{
  uint32 state[16] = {0x61707865, 0x3320646e, 0x79622d32, 0x6b206574};
  uint32 x[16];
  for (uint i = 0; i < 8; i++) state[i+4] = load32(key + 4*i);
  state[12] = counter;
  for (uint i = 0; i < 3; i++) state[i+13] = load32(nonce + 4*i);
  for (uint i = 0; i < 16; i++) x[i] = state[i];
  for (uint round = 0; round < 10; round++) {
    quarter(&x[0], &x[4], &x[8], &x[12]);
    quarter(&x[1], &x[5], &x[9], &x[13]);
    quarter(&x[2], &x[6], &x[10], &x[14]);
    quarter(&x[3], &x[7], &x[11], &x[15]);
    quarter(&x[0], &x[5], &x[10], &x[15]);
    quarter(&x[1], &x[6], &x[11], &x[12]);
    quarter(&x[2], &x[7], &x[8], &x[13]);
    quarter(&x[3], &x[4], &x[9], &x[14]);
  }
  for (uint i = 0; i < 16; i++) {
    uint32 v = x[i] + state[i];
    for (uint j = 0; j < 4; j++) out[4*i+j] = v >> (8*j);
  }
  // Do not leave copies of the boot key in reusable kernel stack storage.
  for (uint i = 0; i < 16; i++) {
    ((volatile uint32 *)state)[i] = 0;
    ((volatile uint32 *)x)[i] = 0;
  }
}

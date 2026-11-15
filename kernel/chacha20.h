#ifndef WHU_CHACHA20_H
#define WHU_CHACHA20_H
#include "types.h"

// RFC 8439 section 2.3: one block, little-endian key/nonce/output bytes.
void chacha20_block(uchar out[64], const uchar key[32], uint32 counter,
                    const uchar nonce[12]);
#endif

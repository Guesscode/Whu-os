#include "types.h"

// Character operations may alias any object. Use aligned word accesses
// when possible without changing the byte ranges that the caller supplied.
typedef uint64 string_word __attribute__((__may_alias__));
#define WORD_MASK (sizeof(string_word) - 1)

void *
memset(void *dst, int c, __SIZE_TYPE__ n)
{
  uchar *d = dst;
  uchar byte = c;
  while (n && ((uint64)d & WORD_MASK)) {
    *d++ = byte;
    n--;
  }
  string_word word = (string_word)byte * 0x0101010101010101UL;
  // Clear page-sized regions with four cache lines per iteration.
  // The prefix already aligned d. Never store beyond the requested range.
  while (n >= 32 * sizeof(word)) {
    string_word *out = (string_word *)d;
#pragma GCC unroll 32
    for (uint i = 0; i < 32; i++) out[i] = word;
    d += 32 * sizeof(word);
    n -= 32 * sizeof(word);
  }
  // Use one loop branch for a full cache line, retaining the original
  // exact byte bounds for small and unaligned spans.
  while (n >= 8 * sizeof(word)) {
    string_word *out = (string_word *)d;
#pragma GCC unroll 8
    for (uint i = 0; i < 8; i++) out[i] = word;
    d += 8 * sizeof(word);
    n -= 8 * sizeof(word);
  }
  while (n >= sizeof(word)) {
    *(string_word *)d = word;
    d += sizeof(word);
    n -= sizeof(word);
  }
  while (n--)
    *d++ = byte;
  return dst;
}

int
memcmp(const void *v1, const void *v2, uint n)
{
  const uchar *s1, *s2;

  s1 = v1;
  s2 = v2;
  while (n-- > 0) {
    if (*s1 != *s2)
      return *s1 - *s2;
    s1++, s2++;
  }

  return 0;
}

// Keep both copy directions in one instruction page on RV and LA.
// The LA implementation also has a backward byte loop past byte 512.
// Share one implementation with memcpy as other kernel text moves.
__attribute__((aligned(1024), noipa))
void *
memmove(void *dst, const void *src, __SIZE_TYPE__ n)
{
  const uchar *s = src;
  uchar *d = dst;
  if (!n || d == s)
    return dst;
  int can_align = (((uint64)d ^ (uint64)s) & WORD_MASK) == 0;
  if ((uint64)d > (uint64)s && (uint64)d - (uint64)s < n) {
    s += n;
    d += n;
    if (can_align) {
      while (n && ((uint64)d & WORD_MASK)) {
        *--d = *--s;
        n--;
      }
      while (n >= sizeof(string_word)) {
        d -= sizeof(string_word);
        s -= sizeof(string_word);
        *(string_word *)d = *(const string_word *)s;
        n -= sizeof(string_word);
      }
    }
    while (n--)
      *--d = *--s;
  } else {
    if (can_align) {
      while (n && ((uint64)d & WORD_MASK)) {
        *d++ = *s++;
        n--;
      }
      // Amortize loop control on page-sized user and socket copies.
      while (n >= 32 * sizeof(string_word)) {
        string_word *out = (string_word *)d;
        const string_word *in = (const string_word *)s;
#pragma GCC unroll 32
        for (uint i = 0; i < 32; i++)
          out[i] = in[i];
        d += 32 * sizeof(string_word);
        s += 32 * sizeof(string_word);
        n -= 32 * sizeof(string_word);
      }
      while (n >= 8 * sizeof(string_word)) {
        string_word *out = (string_word *)d;
        const string_word *in = (const string_word *)s;
#pragma GCC unroll 8
        for (uint i = 0; i < 8; i++)
          out[i] = in[i];
        d += 8 * sizeof(string_word);
        s += 8 * sizeof(string_word);
        n -= 8 * sizeof(string_word);
      }
      while (n >= sizeof(string_word)) {
        *(string_word *)d = *(const string_word *)s;
        d += sizeof(string_word);
        s += sizeof(string_word);
        n -= sizeof(string_word);
      }
    }
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    else if (n >= 64) {
      // Align stores, then consume one extra word so even the first
      // aligned load starts inside the source. Forward overlap can
      // change only bytes shifted out of the low word.
      uint lead = 8 + ((-(uint64)d) & WORD_MASK);
      n -= lead;
      while (lead--) *d++ = *s++;
      uint offset = (uint64)s & WORD_MASK;
      uint shift = offset * 8;
      const string_word *in = (const string_word *)(s - offset);
      string_word low = *in++;
      // Keep a full word in reserve. No load crosses the source end,
      // including copies abutting an unmapped page.
      while (n >= 5 * sizeof(low)) {
        string_word *out = (string_word *)d;
#pragma GCC unroll 4
        for (uint i = 0; i < 4; ++i) {
          string_word high = *in++;
          out[i] = (low >> shift) | (high << (64 - shift));
          low = high;
        }
        d += 4 * sizeof(low);
        s += 4 * sizeof(low);
        n -= 4 * sizeof(low);
      }
    }
#endif
    while (n--)
      *d++ = *s++;
  }
  return dst;
}

// memcpy exists to placate GCC.  Use memmove.
void *
memcpy(void *dst, const void *src, __SIZE_TYPE__ n)
{
  return memmove(dst, src, n);
}

int
strncmp(const char *p, const char *q, uint n)
{
  while (n > 0 && *p && *p == *q)
    n--, p++, q++;
  if (n == 0)
    return 0;
  return (uchar)*p - (uchar)*q;
}

char *
strncpy(char *s, const char *t, int n)
{
  char *os;

  os = s;
  while (n-- > 0 && (*s++ = *t++) != 0)
    ;
  while (n-- > 0)
    *s++ = 0;
  return os;
}

// Like strncpy but guaranteed to NUL-terminate.
char *
safestrcpy(char *s, const char *t, int n)
{
  char *os;

  os = s;
  if (n <= 0)
    return os;
  while (--n > 0 && (*s++ = *t++) != 0)
    ;
  *s = 0;
  return os;
}

int
strlen(const char *s)
{
  int n;

  for (n = 0; s[n]; n++)
    ;
  return n;
}

//
// formatted console output -- printk, panic.
//

#include <stdarg.h>

#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "memlayout.h"
#include "arch.h"
#include "defs.h"
#include "proc.h"
#include "linux_system.h"

volatile int panicking = 0; // printing a panic message
volatile int panicked = 0;  // spinning forever at end of a panic

// lock to avoid interleaving concurrent printk's.
static struct {
  struct spinlock lock;
} pr;

#define KERNEL_LOG_BYTES 4096
static char kernel_log[KERNEL_LOG_BYTES];
static uint64 kernel_log_head;
enum { CONSOLE_LEVEL, DEFAULT_MESSAGE_LEVEL, MIN_CONSOLE_LEVEL, DEFAULT_CONSOLE_LEVEL };
static uint printk_levels[4] = {7, 4, 1, 7};
static int saved_console_level = -1;

static void kputc(int c)
{
  // Normal printk owns pr.lock. Panic has the same best-effort semantics as
  // the existing panic console path; no user stdout is captured here.
  kernel_log[kernel_log_head % KERNEL_LOG_BYTES] = c;
  kernel_log_head++;
  if (panicking || printk_levels[DEFAULT_MESSAGE_LEVEL] < printk_levels[CONSOLE_LEVEL])
    consputc(c);
}

int kernel_log_size(void) { return KERNEL_LOG_BYTES; }

void
kernel_log_levels(uint levels[4], int count)
{
  acquire(&pr.lock);
  if (count) memmove(printk_levels, levels, count * sizeof(levels[0]));
  else memmove(levels, printk_levels, sizeof(printk_levels));
  release(&pr.lock);
}

int
kernel_log_console(int action, int level)
{
  acquire(&pr.lock);
  switch (action) {
  case 6:
    if (saved_console_level < 0) saved_console_level = printk_levels[CONSOLE_LEVEL];
    printk_levels[CONSOLE_LEVEL] = printk_levels[MIN_CONSOLE_LEVEL];
    break;
  case 7:
    if (saved_console_level >= 0) printk_levels[CONSOLE_LEVEL] = saved_console_level;
    saved_console_level = -1;
    break;
  case 8:
    if ((uint)level < printk_levels[MIN_CONSOLE_LEVEL]) level = printk_levels[MIN_CONSOLE_LEVEL];
    printk_levels[CONSOLE_LEVEL] = level;
    saved_console_level = -1;
    break;
  default:
    release(&pr.lock);
    return -22;
  }
  release(&pr.lock);
  return 0;
}
int kernel_log_read(uint64 address, int length)
{
  if (length < 0) return -22;
  if (!length) return 0;
  char *snapshot = kalloc();
  if (!snapshot) return -12;
  acquire(&pr.lock);
  uint n = kernel_log_head < KERNEL_LOG_BYTES ? kernel_log_head : KERNEL_LOG_BYTES;
  if (n > (uint)length) n = length;
  uint64 start = kernel_log_head - n;
  for (uint i = 0; i < n; i++) snapshot[i] = kernel_log[(start+i)%KERNEL_LOG_BYTES];
  release(&pr.lock);
  int rc = copyout(myproc()->mm->root,myproc()->mm->sz,address,snapshot,n) < 0 ? -14 : n;
  kfree(snapshot);
  return rc;
}

static char digits[] = "0123456789abcdef";

static void
printint(long long xx, int base, int sign)
{
  char buf[20];
  int i;
  unsigned long long x;

  if (sign && (sign = (xx < 0)))
    x = -xx;
  else
    x = xx;

  i = 0;
  do {
    buf[i++] = digits[x % base];
  } while ((x /= base) != 0);

  if (sign)
    buf[i++] = '-';

  while (--i >= 0)
    kputc(buf[i]);
}

static void
printptr(uint64 x)
{
  int i;
  kputc('0');
  kputc('x');
  for (i = 0; i < (sizeof(uint64) * 2); i++, x <<= 4)
    kputc(digits[x >> (sizeof(uint64) * 8 - 4)]);
}

// Print to the console.
int
printk(char *fmt, ...)
{
  va_list ap;
  int i, cx, c0, c1, c2;
  char *s;

  if (panicking == 0)
    acquire(&pr.lock);

  va_start(ap, fmt);
  for (i = 0; (cx = fmt[i] & 0xff) != 0; i++) {
    if (cx != '%') {
      kputc(cx);
      continue;
    }
    i++;
    c0 = fmt[i + 0] & 0xff;
    c1 = c2 = 0;
    if (c0)
      c1 = fmt[i + 1] & 0xff;
    if (c1)
      c2 = fmt[i + 2] & 0xff;
    if (c0 == 'd') {
      printint(va_arg(ap, int), 10, 1);
    } else if (c0 == 'l' && c1 == 'd') {
      printint(va_arg(ap, uint64), 10, 1);
      i += 1;
    } else if (c0 == 'l' && c1 == 'l' && c2 == 'd') {
      printint(va_arg(ap, uint64), 10, 1);
      i += 2;
    } else if (c0 == 'u') {
      printint(va_arg(ap, uint32), 10, 0);
    } else if (c0 == 'l' && c1 == 'u') {
      printint(va_arg(ap, uint64), 10, 0);
      i += 1;
    } else if (c0 == 'l' && c1 == 'l' && c2 == 'u') {
      printint(va_arg(ap, uint64), 10, 0);
      i += 2;
    } else if (c0 == 'x') {
      printint(va_arg(ap, uint32), 16, 0);
    } else if (c0 == 'l' && c1 == 'x') {
      printint(va_arg(ap, uint64), 16, 0);
      i += 1;
    } else if (c0 == 'l' && c1 == 'l' && c2 == 'x') {
      printint(va_arg(ap, uint64), 16, 0);
      i += 2;
    } else if (c0 == 'p') {
      printptr(va_arg(ap, uint64));
    } else if (c0 == 'c') {
      kputc(va_arg(ap, uint));
    } else if (c0 == 's') {
      if ((s = va_arg(ap, char *)) == 0)
        s = "(null)";
      for (; *s; s++)
        kputc(*s);
    } else if (c0 == '%') {
      kputc('%');
    } else if (c0 == 0) {
      break;
    } else {
      // Print unknown % sequence to draw attention.
      kputc('%');
      kputc(c0);
    }
  }
  va_end(ap);

  if (panicking == 0)
    release(&pr.lock);

  return 0;
}

void
panic(char *s)
{
  panicking = 1;
  printk("panic: ");
  printk("%s\n", s);
  panicked = 1; // freeze uart output from other CPUs
  for (;;)
    ;
}

void
printkinit(void)
{
  initlock(&pr.lock, "pr");
}

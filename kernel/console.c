//
// Console input and output, to the uart.
// Reads are line at a time.
// Implements special input characters:
//   newline -- end of line
//   control-h -- backspace
//   control-u -- kill line
//   control-d -- end of file
//   control-p -- print process list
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
#include "boot/boot.h"
#include "defs.h"
#include "proc.h"
#include "linux_poll.h"

#define BACKSPACE 0x100       // erase the last output character
#define C(x)      ((x) - '@') // Control-x

//
// send one character to the uart, but don't use
// interrupts or sleep(). safe to be called from
// interrupts, e.g. by printk and to echo input
// characters.
//
void
consputc(int c)
{
  if (c == BACKSPACE) {
    // if the user typed backspace, overwrite with a space.
    uartputc_sync('\b');
    uartputc_sync(' ');
    uartputc_sync('\b');
  } else {
    uartputc_sync(c);
  }
}

struct {
  struct spinlock lock;

  // input circular buffer
#define INPUT_BUF_SIZE 128
  char buf[INPUT_BUF_SIZE];
  uint r; // Read index
  uint w; // Write index
  uint e; // Edit index
} cons;

// Serialise whole write calls even while UART transmission sleeps.
static struct sleeplock console_write_lock;

// A short terminal line can span several writes. On one CPU, give a
// preempted peer one chance to finish before starting another fragment.
// This is only a hint: never buffer bytes, wait for a newline, or hold
// the console lock across yield. Process slots are permanent; a cookie
// distinguishes their successive occupants. Both fields use the write lock.
static struct proc *partial_writer;
static uint64 partial_cookie;

static int
console_peer_ready(struct proc *p)
{
  struct proc *q = partial_writer;
  if (!q || q == p || p->syscall_abi != ABI_LINUX ||
      p->sleep_locks != 1 || proc_sched_rt_active() || linux_signal_pending(p))
    return 0;
  acquire(&q->lock);
  int ready = q->state == RUNNABLE && proc_task_cookie(q) == partial_cookie &&
              p->sched_policy == SCHED_OTHER && q->sched_policy == SCHED_OTHER &&
              q->nice_value == p->nice_value;
  release(&q->lock);
  return ready;
}

int
consolepoll(void)
{
  acquire(&cons.lock);
  int ready = cons.r != cons.w ? LINUX_POLLIN | LINUX_POLLRDNORM : 0;
  release(&cons.lock);
  if (uartwrite_ready()) ready |= LINUX_POLLOUT | LINUX_POLLWRNORM;
  return ready;
}

//
// user write() system calls to the console go here.
// uses sleep() and UART interrupts.
//
int
consolewrite(int user_src, uint64 src, int n)
{
  char buf[32]; // move batches from user space to uart.
  int i = 0;

  if (acquiresleep_interruptible(&console_write_lock) < 0)
    return myproc()->syscall_abi == ABI_LINUX ? -LINUX_ERESTARTSYS : -1;
  struct proc *p = myproc();
  int single = boot_info.cpu_count == 1;
  if (single && user_src && n > 0 && n <= (int)sizeof(buf) && intr_get() &&
      console_peer_ready(p)) {
    releasesleep(&console_write_lock);
    yield();
    if (acquiresleep_interruptible(&console_write_lock) < 0)
      return -LINUX_ERESTARTSYS;
  }
  while (i < n) {
    if (myproc()->syscall_abi == ABI_LINUX && linux_signal_pending(myproc())) {
      if (!i) i = -LINUX_ERESTARTSYS;
      break;
    }
    int nn = sizeof(buf);
    if (nn > n - i)
      nn = n - i;
    if (either_copyin(buf, user_src, src + i, nn) == -1) {
      if (!i && myproc()->syscall_abi == ABI_LINUX) i = -14;
      break;
    }
    int sent = uartwrite(buf, nn);
    if (sent < 0) {
      if (!i) i = myproc()->syscall_abi == ABI_LINUX ? sent : -1;
      break;
    }
    i += sent;
    if (sent != nn) break;
  }
  if (single && i > 0) {
    partial_writer = 0;
    if (user_src && p->syscall_abi == ABI_LINUX && i == n && i <= (int)sizeof(buf) &&
        buf[i - 1] != '\n' && buf[i - 1] != '\r') {
      partial_writer = p;
      partial_cookie = proc_task_cookie(p);
    }
  }
  releasesleep(&console_write_lock);

  return i;
}

//
// user read()s from the console go here.
// copy (up to) a whole input line to dst.
// user_dst indicates whether dst is a user
// or kernel address.
//
int
consoleread(int user_dst, uint64 dst, int n)
{
  uint target;
  int c;
  char cbuf;

  target = n;
  acquire(&cons.lock);
  while (n > 0) {
    // wait until interrupt handler has put some
    // input into cons.buffer.
    while (cons.r == cons.w) {
      if (killed(myproc())) {
        release(&cons.lock);
        return -1;
      }
      if (sleep_prepare_interruptible(&cons.r) < 0) {
        release(&cons.lock);
        return target != n ? (int)(target - n) :
               (myproc()->syscall_abi == ABI_LINUX ? -LINUX_ERESTARTSYS : -1);
      }
      release(&cons.lock);
      sleep();
      acquire(&cons.lock);
    }

    c = cons.buf[cons.r++ % INPUT_BUF_SIZE];

    if (c == C('D')) { // end-of-file
      if (n < target) {
        // Save ^D for next time, to make sure
        // caller gets a 0-byte result.
        cons.r--;
      }
      break;
    }

    // copy the input byte to the user-space buffer.
    cbuf = c;
    if (either_copyout(user_dst, dst, &cbuf, 1) == -1) {
      if (myproc()->syscall_abi == ABI_LINUX) {
        cons.r--;
        release(&cons.lock);
        return target != n ? (int)(target - n) : -14;
      }
      break;
    }

    dst++;
    --n;

    if (c == '\n') {
      // a whole line has arrived, return to
      // the user-level read().
      break;
    }
  }
  release(&cons.lock);

  return target - n;
}

//
// the console input interrupt handler.
// uartintr() calls this for each input character.
// do erase/kill processing, append to cons.buf,
// wake up consoleread() if a whole line has arrived.
//
void
consoleintr(int c)
{
  acquire(&cons.lock);

  switch (c) {
  case C('P'): // Print process list.
    procdump();
    break;
  case C('U'): // Kill line.
    while (cons.e != cons.w &&
           cons.buf[(cons.e - 1) % INPUT_BUF_SIZE] != '\n') {
      cons.e--;
      consputc(BACKSPACE);
    }
    break;
  case C('H'): // Backspace
  case '\x7f': // Delete key
    if (cons.e != cons.w) {
      cons.e--;
      consputc(BACKSPACE);
    }
    break;
  default:
    if (c != 0 && cons.e - cons.r < INPUT_BUF_SIZE) {
      c = (c == '\r') ? '\n' : c;

      // echo back to the user.
      consputc(c);

      // store for consumption by consoleread().
      cons.buf[cons.e++ % INPUT_BUF_SIZE] = c;

      if (c == '\n' || c == C('D') || cons.e - cons.r == INPUT_BUF_SIZE) {
        // wake up consoleread() if a whole line (or end-of-file)
        // has arrived.
        cons.w = cons.e;
        wakeup(&cons.r);
      }
    }
    break;
  }

  release(&cons.lock);
}

void
consoleinit(void)
{
  initlock(&cons.lock, "cons");
  initsleeplock(&console_write_lock, "console write");

  uartinit();

  // connect read and write system calls
  // to consoleread and consolewrite.
  devsw[CONSOLE].read = consoleread;
  devsw[CONSOLE].write = consolewrite;
}

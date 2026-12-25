// Linux heap fork isolation through real user stores and kernel copyout.
#include "kernel/syscall.h"
#include "syscall_arch.h"

typedef unsigned long word;
enum { PAGE = 4096, HEAP_PAGES = 8, READ = 1, WRITE = 2, SIGCHLD = 17,
       CLONE_VM = 0x100, CHILD_CLEARTID = 0x200000 };

#if defined(__loongarch__)
__asm__(".text\n.global _start\n_start:\n move $a0,$sp\n b cow_entry\n"
        ".global cow_clone_vm\ncow_clone_vm:\n"
        " li.d $a7,220\n syscall 0\n bnez $a0,1f\n"
        " ld.d $t0,$sp,0\n ld.d $a0,$sp,8\n addi.d $sp,$sp,16\n"
        " jirl $zero,$t0,0\n1: jirl $zero,$ra,0\n");
#else
__asm__(".text\n.global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail cow_entry\n"
        ".global cow_clone_vm\ncow_clone_vm:\n"
        " li a7,220\n ecall\n bnez a0,1f\n"
        " ld t0,0(sp)\n ld a0,8(sp)\n addi sp,sp,16\n"
        " jr t0\n1: ret\n");
#endif

long cow_clone_vm(word flags, word stack, word ptid, word arg3, word arg4);

static const char *phase = "entry";
static const char self[] = "/linux_cowtest";

static long
call(word nr, word x0, word x1, word x2, word x3, word x4, word x5)
{
  register word a0 asm(UREG("a0")) = x0, a1 asm(UREG("a1")) = x1;
  register word a2 asm(UREG("a2")) = x2, a3 asm(UREG("a3")) = x3;
  register word a4 asm(UREG("a4")) = x4, a5 asm(UREG("a5")) = x5;
  register word a7 asm(UREG("a7")) = nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3),
               "r"(a4), "r"(a5), "r"(a7) : "memory");
  return a0;
}

static void __attribute__((noreturn))
quit(int code)
{
  call(LINUX_SYS_exit_group, code, 0, 0, 0, 0, 0);
  for (;;) {}
}

static void
print(const char *text)
{
  word length = 0;
  while (text[length])
    length++;
  if (call(LINUX_SYS_write, 1, (word)text, length, 0, 0, 0) != (long)length)
    quit(126);
}

static void
print_word(word value, int radix)
{
  const char digits[] = "0123456789abcdef";
  char text[24];
  int pos = sizeof(text) - 1;
  text[pos] = 0;
  do {
    text[--pos] = digits[value % radix];
    value /= radix;
  } while (value);
  print(text + pos);
}

static void
check(int ok, int line)
{
  if (ok)
    return;
  print("linux_cowtest: FAIL ");
  print(phase);
  print(" line=");
  print_word(line, 10);
  print("\n");
  quit(1);
}
#define CHECK(x) check(!!(x), __LINE__)

static int
equal(const char *a, const char *b)
{
  while (*a && *a == *b) {
    a++;
    b++;
  }
  return *a == *b;
}

static long
fork_child(void)
{
  long child = call(LINUX_SYS_clone, SIGCHLD, 0, 0, 0, 0, 0);
  CHECK(child >= 0);
  return child;
}

static int
wait_status(long child)
{
  int status = -1;
  long result;
  do {
    result = call(LINUX_SYS_wait4, child, (word)&status, 0, 0, 0, 0);
  } while (result == -4);
  CHECK(result == child);
  return status;
}

static void
pipe_new(int fd[2])
{
  CHECK(call(LINUX_SYS_pipe2, (word)fd, 0, 0, 0, 0, 0) == 0);
}

static void
close_fd(int fd)
{
  CHECK(call(LINUX_SYS_close, fd, 0, 0, 0, 0, 0) == 0);
}

static void
send(int fd)
{
  static const char token = 'x';
  CHECK(call(LINUX_SYS_write, fd, (word)&token, 1, 0, 0, 0) == 1);
}

static void
receive(int fd)
{
  char token = 0;
  CHECK(call(LINUX_SYS_read, fd, (word)&token, 1, 0, 0, 0) == 1 && token == 'x');
}

static word
brk(word address)
{
  return call(LINUX_SYS_brk, address, 0, 0, 0, 0, 0);
}

static word
free_pages(void)
{
  struct {
    long uptime;
    word load[3], totalram, freeram, sharedram, bufferram, totalswap, freeswap;
    unsigned short procs, pad;
    unsigned int pad2;
    word totalhigh, freehigh;
    unsigned int mem_unit, tail_pad;
  } info;
  _Static_assert(sizeof(info) == 112, "Linux LP64 sysinfo ABI");
  CHECK(call(LINUX_SYS_sysinfo, (word)&info, 0, 0, 0, 0, 0) == 0);
  CHECK(info.mem_unit == PAGE);
  return info.freeram;
}

static void
protect(volatile unsigned char *page, int mode)
{
  CHECK((word)page % PAGE == 0);
  CHECK(call(LINUX_SYS_mprotect, (word)page, PAGE, mode, 0, 0, 0) == 0);
}

static void
expected_fault(long child, word address, int writing)
{
  CHECK(wait_status(child) == 11);
  print("EXPECTED-USER-FAULT ");
  print_word(child, 10);
  print(writing ? " w " : " r ");
  print_word(address, 16);
  print("\n");
}

static void
protected_access(volatile unsigned char *address, int writing)
{
  long child = fork_child();
  if (!child) {
    if (writing)
      *address = 0x71;
    else {
      unsigned char value = *address;
      asm volatile("" : : "r"(value) : "memory");
    }
    quit(99);
  }
  expected_fault(child, (word)address, writing);
}

static void
fork_writes(volatile unsigned char *heap)
{
  phase = "fork-writes";
  int go[2], ready[2];
  pipe_new(go);
  pipe_new(ready);
  heap[0] = 0x11;
  long child = fork_child();
  if (!child) {
    close_fd(go[1]);
    close_fd(ready[0]);
    CHECK(heap[0] == 0x11);
    send(ready[1]);
    receive(go[0]);
    CHECK(heap[0] == 0x11);
    heap[0] = 0x22;
    send(ready[1]);
    receive(go[0]);
    CHECK(heap[0] == 0x22);
    quit(0);
  }
  close_fd(go[0]);
  close_fd(ready[1]);
  receive(ready[0]);
  CHECK(heap[0] == 0x11);
  send(go[1]);
  heap[0] = 0x33;
  receive(ready[0]);
  CHECK(heap[0] == 0x33);
  send(go[1]);
  close_fd(go[1]);
  close_fd(ready[0]);
  CHECK(wait_status(child) == 0 && heap[0] == 0x33);
}

struct shared_job {
  volatile unsigned char *heap;
  unsigned int step;
};

static void __attribute__((noreturn))
shared_writer(struct shared_job *job)
{
  CHECK(job->heap[0] == 0x51);
  while (__atomic_load_n(&job->step, __ATOMIC_ACQUIRE) == 0) {}
  job->heap[0] = 0x62;
  __atomic_store_n(&job->step, 2, __ATOMIC_RELEASE);
  while (__atomic_load_n(&job->step, __ATOMIC_ACQUIRE) == 2) {}
  CHECK(job->heap[0] == 0x73);
  quit(0);
}

static void
shared_mm_write(volatile unsigned char *heap)
{
  phase = "shared-mm-write";
  int done[2];
  pipe_new(done);
  heap[0] = 0x51;
  volatile unsigned int *clear_tid = (void *)(heap + PAGE);
  *clear_tid = 0x13579bdf;
  long observer = fork_child();
  if (!observer) {
    close_fd(done[1]);
    receive(done[0]);
    CHECK(heap[0] == 0x51);
    CHECK(*clear_tid == 0x13579bdf);
    quit(0);
  }
  close_fd(done[0]);
  static word sibling_stack[2 * PAGE / sizeof(word)] __attribute__((aligned(16)));
  struct shared_job job = {heap, 0};
  word *frame = sibling_stack + sizeof(sibling_stack) / sizeof(sibling_stack[0]) - 2;
  frame[0] = (word)shared_writer;
  frame[1] = (word)&job;
#if defined(__loongarch__)
  long sibling = cow_clone_vm(CLONE_VM | CHILD_CLEARTID | SIGCHLD, (word)frame, 0, (word)clear_tid, 0);
#else
  long sibling = cow_clone_vm(CLONE_VM | CHILD_CLEARTID | SIGCHLD, (word)frame, 0, 0, (word)clear_tid);
#endif
  CHECK(sibling > 0 && heap[0] == 0x51);
  __atomic_store_n(&job.step, 1, __ATOMIC_RELEASE);
  while (__atomic_load_n(&job.step, __ATOMIC_ACQUIRE) == 1) {}
  CHECK(heap[0] == 0x62);
  heap[0] = 0x73;
  __atomic_store_n(&job.step, 3, __ATOMIC_RELEASE);
  CHECK(wait_status(sibling) == 0);
  CHECK(*clear_tid == 0);
  send(done[1]);
  close_fd(done[1]);
  CHECK(wait_status(observer) == 0);
}

static void
copyout_and_permissions(volatile unsigned char *heap)
{
  phase = "copyout-and-permissions";
  static const char payload[] = "ABCDEFGH";
  volatile unsigned char *edge = heap + PAGE - 4;
  for (int i = 0; i < 8; i++)
    edge[i] = '.';
  int data[2];
  pipe_new(data);
  CHECK(call(LINUX_SYS_write, data[1], (word)payload, 8, 0, 0, 0) == 8);
  long child = fork_child();
  if (!child) {
    close_fd(data[1]);
    protect(heap + PAGE, READ);
    // The first page is writable and the next page is logically read-only.
    CHECK(call(LINUX_SYS_read, data[0], (word)edge, 8, 0, 0, 0) == 4);
    for (int i = 0; i < 4; i++)
      CHECK(edge[i] == payload[i] && edge[i + 4] == '.');
    CHECK(call(LINUX_SYS_read, data[0], (word)(edge + 4), 4, 0, 0, 0) == -14);
    protected_access(heap + PAGE, 1);
    protect(heap + PAGE, 0);
    CHECK(call(LINUX_SYS_read, data[0], (word)(edge + 4), 4, 0, 0, 0) == -14);
    protected_access(heap + PAGE, 0);
    protect(heap + PAGE, READ | WRITE);
    CHECK(call(LINUX_SYS_read, data[0], (word)(edge + 4), 4, 0, 0, 0) == 4);
    for (int i = 0; i < 8; i++)
      CHECK(edge[i] == payload[i]);
    close_fd(data[0]);
    quit(0);
  }
  close_fd(data[0]);
  close_fd(data[1]);
  CHECK(wait_status(child) == 0);
  for (int i = 0; i < 8; i++)
    CHECK(edge[i] == '.');
}

static void
brk_and_exec(volatile unsigned char *heap)
{
  phase = "brk-and-exec";
  word end = (word)heap + HEAP_PAGES * PAGE;
  volatile unsigned char *last = (void *)(end - PAGE);
  *last = 0x5c;
  long child = fork_child();
  if (!child) {
    CHECK(*last == 0x5c);
    CHECK(brk(end - PAGE) == end - PAGE);
    protected_access(last, 0);
    CHECK(brk(end) == end && *last == 0);
    *last = 0x6d;
    const char *args[] = {self, "after-exec", 0};
    CHECK(call(LINUX_SYS_execve, (word)"/linux-cowtest-missing", (word)args,
               0, 0, 0, 0) == -2);
    CHECK(brk(0) == end && *last == 0x6d);
    call(LINUX_SYS_execve, (word)self, (word)args, 0, 0, 0, 0);
    CHECK(0);
  }
  CHECK(wait_status(child) == 0 && *last == 0x5c && brk(0) == end);
}

static word
anonymous_pages(word count, int mode)
{
  word address = call(LINUX_SYS_mmap, 0, count * PAGE, mode, 0x22, ~0UL, 0);
  CHECK(address < (word)-4095);
  return address;
}

static void
fork_pressure_test(void)
{
  phase = "fork-oom";
  word base = brk(0), end = base + HEAP_PAGES * PAGE;
  CHECK(brk(end) == end);
  volatile unsigned char *heap = (void *)base;
  for (int i = 0; i < HEAP_PAGES; i++)
    heap[i * PAGE] = i + 1;

  // Leave room to build the child's ordinary page table, but too little
  // to duplicate the resident anonymous mappings that follow it.
  struct { word address, pages; } mappings[16];
  word available, mapped = 0;
  int count = 0;
  while ((available = free_pages()) > 2048) {
    CHECK(count < 16);
    word pages = available - 1536;
    if (pages > 8192)
      pages = 8192;
    mappings[count].address = anonymous_pages(pages, READ | WRITE);
    mappings[count++].pages = pages;
    mapped += pages;
  }
  CHECK(available > 512 && mapped > available);
  long child = call(LINUX_SYS_clone, SIGCHLD, 0, 0, 0, 0, 0);
  if (!child)
    quit(99);
  if (child > 0)
    wait_status(child);
  CHECK(child == -12 && free_pages() == available);
  for (int i = 0; i < HEAP_PAGES; i++) {
    CHECK(heap[i * PAGE] == i + 1);
    heap[i * PAGE] = i + 2;
  }
  CHECK(free_pages() == available);
  for (int i = 0; i < count; i++)
    CHECK(call(LINUX_SYS_munmap, mappings[i].address, mappings[i].pages * PAGE, 0, 0, 0, 0) == 0);
  CHECK(brk(base) == base);
  CHECK(call(LINUX_SYS_wait4, -1, 0, 0, 0, 0, 0) == -10);
}

static void
fill_memory(void)
{
  // Keep a lazy page next to a resident page in the same leaf table, so the
  // last free page can be consumed even at a brk page-table boundary.
  word arena = anonymous_pages(3, 0);
  volatile unsigned char *middle = (void *)(arena + PAGE);
  volatile unsigned char *tail = (arena / PAGE + 1) % 512 == 511
                              ? middle - PAGE : middle + PAGE;
  protect(middle, READ | WRITE);
  protect(tail, READ | WRITE);
  *middle = 1;

  word available;
  while ((available = free_pages()) > 256) {
    word count = available - 256;
    if (count > 8192)
      count = 8192;
    anonymous_pages(count, READ | WRITE);
  }
  word end = brk(0);
  while ((available = free_pages()) != 0) {
    if (brk(end + PAGE) != end + PAGE) {
      CHECK(available == 1 && free_pages() == 1);
      *tail = 1;
      break;
    }
    end += PAGE;
  }
  CHECK(free_pages() == 0);
}

static void
pressure_test(void)
{
  phase = "oom";
  word base = brk(0);
  CHECK(brk(base + PAGE) == base + PAGE);
  volatile unsigned char *byte = (void *)base;
  *byte = 'a';

  int fill[2], ready[2], store[2], data[2];
  pipe_new(fill);
  pipe_new(ready);
  pipe_new(store);
  pipe_new(data);
  send(data[1]);
  long holder = fork_child();
  if (!holder) {
    close_fd(fill[1]);
    close_fd(ready[0]);
    close_fd(store[0]);
    close_fd(store[1]);
    close_fd(data[0]);
    close_fd(data[1]);
    receive(fill[0]);
    fill_memory();
    send(ready[1]);
    receive(fill[0]);
    CHECK(*byte == 'a');
    quit(0);
  }
  long writer = fork_child();
  if (!writer) {
    close_fd(fill[0]);
    close_fd(fill[1]);
    close_fd(ready[0]);
    close_fd(ready[1]);
    close_fd(store[1]);
    close_fd(data[0]);
    close_fd(data[1]);
    receive(store[0]);
    CHECK(*byte == 'a');
    *byte = 'w';
    quit(99);
  }
  close_fd(fill[0]);
  close_fd(ready[1]);
  close_fd(store[0]);
  close_fd(data[1]);
  send(fill[1]);
  receive(ready[0]);
  CHECK(free_pages() == 0);
  CHECK(call(LINUX_SYS_read, data[0], base, 1, 0, 0, 0) == -14 && *byte == 'a');
  CHECK(free_pages() == 0);
  send(store[1]);
  expected_fault(writer, base, 1);
  CHECK(*byte == 'a' && free_pages() > 0);

  // The rejected copyout must leave the pipe byte available to a retry.
  // The holder stays alive with its original view through this successful
  // copyout and checks it before exiting.
  CHECK(call(LINUX_SYS_read, data[0], base, 1, 0, 0, 0) == 1 && *byte == 'x');
  CHECK(call(LINUX_SYS_read, data[0], base, 1, 0, 0, 0) == 0);
  send(fill[1]);
  close_fd(fill[1]);
  close_fd(store[1]);
  close_fd(ready[0]);
  close_fd(data[0]);
  CHECK(wait_status(holder) == 0 && *byte == 'x');
  CHECK(brk(base) == base);
  CHECK(call(LINUX_SYS_wait4, -1, 0, 0, 0, 0, 0) == -10);
}

static void
exercise(void)
{
  word start = brk(0), end = start + HEAP_PAGES * PAGE;
  CHECK(start % PAGE == 0 && brk(end) == end);
  volatile unsigned char *heap = (void *)start;
  for (int i = 0; i < HEAP_PAGES; i++)
    CHECK(heap[i * PAGE] == 0);
  fork_writes(heap);
  shared_mm_write(heap);
  copyout_and_permissions(heap);
  brk_and_exec(heap);
  phase = "brk-pipe";
  int fd[2];
  pipe_new(fd);
  // Promote the pipe before queueing aligned heap pages.
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < HEAP_PAGES; i++) heap[i * PAGE] = i + 17;
    CHECK(call(LINUX_SYS_write, fd[1], start, end - start, 0, 0, 0) == end - start);
    heap[PAGE] = 9;
    CHECK(brk(end - PAGE) == end - PAGE);
    CHECK(brk(end) == end && heap[(HEAP_PAGES - 1) * PAGE] == 0);
    CHECK(call(LINUX_SYS_read, fd[0], start, end - start, 0, 0, 0) == end - start);
    for (int i = 0; i < HEAP_PAGES; i++) CHECK(heap[i * PAGE] == i + 17);
  }
  close_fd(fd[0]);
  close_fd(fd[1]);
  CHECK(brk(start) == start);
  phase = "brk-partial-page";
  CHECK(brk(start + 1) == start + 1);
  heap[PAGE - 1] = 0x23;
  long child = fork_child();
  if (!child) {
    heap[PAGE - 1] = 0x34;
    CHECK(heap[PAGE - 1] == 0x34 && brk(0) == start + 1);
    quit(0);
  }
  CHECK(wait_status(child) == 0 && heap[PAGE - 1] == 0x23);
  CHECK(brk(start) == start);
  CHECK(call(LINUX_SYS_wait4, -1, 0, 0, 0, 0, 0) == -10);
}

void __attribute__((noreturn))
cow_entry(word *initial)
{
  if (initial[0] == 2) {
    const char *mode = (const char *)initial[2];
    if (equal(mode, "fork-oom")) {
      fork_pressure_test();
      print("linux_cowtest: PASS fork-oom/heap-rollback\n");
      quit(0);
    }
    if (equal(mode, "oom")) {
      word base = brk(0);
      CHECK(brk(base + PAGE) == base + PAGE && brk(base) == base);
      word free = free_pages();
      pressure_test();
      CHECK(free_pages() == free);
      print("linux_cowtest: PASS oom/copyout-retry/recovery\n");
      quit(0);
    }
    CHECK(equal(mode, "after-exec"));
    word start = brk(0), end = start + HEAP_PAGES * PAGE;
    CHECK(start % PAGE == 0 && brk(end) == end);
    volatile unsigned char *heap = (void *)start;
    for (int i = 0; i < HEAP_PAGES; i++)
      CHECK(heap[i * PAGE] == 0);
    CHECK(brk(start) == start);
    quit(0);
  }
  CHECK(initial[0] == 1);
  exercise();
  // Retained empty page-table levels from the first pass are already warm.
  word free = free_pages();
  exercise();
  phase = "recovery";
  CHECK(free_pages() == free);
  print("linux_cowtest: PASS fork/copyout/mprotect/brk/exec/recovery\n");
  quit(0);
}

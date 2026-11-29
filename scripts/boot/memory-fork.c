// Linux LP64 benchmark installed as /contest only on a private auxiliary disk.
#include "kernel/syscall.h"
#include "user/syscall_arch.h"

typedef unsigned long word;
enum { PAGE = 4096, SAMPLES = 24 };
enum { DO_EXEC, READ_PAGES, WRITE_PAGES };

#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b benchmark_main\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail benchmark_main\n");
#endif

struct sysinfo64 {
  word uptime, loads[3], totalram, freeram, sharedram, bufferram, totalswap, freeswap;
  unsigned short procs, pad;
  word totalhigh, freehigh;
  unsigned int mem_unit;
};
_Static_assert(sizeof(struct sysinfo64) == 112, "Linux LP64 sysinfo");

struct sample {
  word entered, work_start, done, before_work, after_work;
};

static long
call(word nr, word x, word y, word z)
{
  register word a0 asm(UREG("a0")) = x, a1 asm(UREG("a1")) = y;
  register word a2 asm(UREG("a2")) = z, a3 asm(UREG("a3")) = 0;
  register word a4 asm(UREG("a4")) = 0, a5 asm(UREG("a5")) = 0, a7 asm(UREG("a7")) = nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3),
               "r"(a4), "r"(a5), "r"(a7) : "memory");
  return a0;
}

static char *
append(char *out, const char *s)
{
  while ((*out = *s++))
    out++;
  return out;
}

static char *
decimal(char *out, word n)
{
  char reverse[24];
  int used = 0;
  do {
    reverse[used++] = '0' + n % 10;
    n /= 10;
  } while (n);
  while (used)
    *out++ = reverse[--used];
  *out = 0;
  return out;
}

static void
write_all(int fd, const void *data, word count)
{
  const char *cursor = data;
  while (count) {
    long n = call(LINUX_SYS_write, fd, (word)cursor, count);
    if (n == -4)
      continue;
    if (n <= 0)
      call(LINUX_SYS_exit_group, 125, 0, 0);
    cursor += n;
    count -= n;
  }
}

static void __attribute__((noreturn))
finish(int status)
{
  call(LINUX_SYS_exit_group, status, 0, 0);
  for (;;) {}
}

static void
check(int ok, unsigned int line)
{
  if (!ok) {
    char message[64];
    char *end = decimal(append(message, "MEMFORK-FAIL line="), line);
    *end++ = '\n';
    write_all(1, message, end - message);
    finish(1);
  }
}
#define CHECK(ok) check(!!(ok), __LINE__)

static void
read_all(int fd, void *data, word count)
{
  char *cursor = data;
  while (count) {
    long n = call(LINUX_SYS_read, fd, (word)cursor, count);
    if (n == -4)
      continue;
    CHECK(n > 0);
    cursor += n;
    count -= n;
  }
}

static void
close_fd(int fd)
{
  CHECK(call(LINUX_SYS_close, fd, 0, 0) == 0);
}

static word
now(void)
{
  long t[2];
  CHECK(call(LINUX_SYS_clock_gettime, 1, (word)t, 0) == 0);
  return (word)t[0] * 1000000000UL + t[1];
}

static word
free_pages(void)
{
  struct sysinfo64 info;
  CHECK(call(LINUX_SYS_sysinfo, (word)&info, 0, 0) == 0);
  return info.freeram * info.mem_unit / PAGE;
}

static word
parse(const char *s)
{
  word value = 0;
  while (*s) {
    CHECK(*s >= '0' && *s <= '9');
    value = value * 10 + *s++ - '0';
  }
  return value;
}

static void __attribute__((noreturn))
report(int fd, int gate, struct sample *value)
{
  value->done = now();
  value->after_work = free_pages();
  write_all(fd, value, sizeof(*value));
  char token;
  read_all(gate, &token, 1);
  CHECK(token == 'x');
  finish(0);
}

static void __attribute__((noreturn))
child_work(int work, volatile word *memory, word pages, int fd, int gate)
{
  struct sample value;
  value.entered = now();
  value.before_work = free_pages();
  if (work == DO_EXEC) {
    char write_arg[24], gate_arg[24], entry_arg[24], start_arg[24], free_arg[24];
    const char *argv[] = {"/contest", "leaf", write_arg, gate_arg, entry_arg, start_arg, free_arg, 0};
    decimal(write_arg, fd);
    decimal(gate_arg, gate);
    decimal(entry_arg, value.entered);
    decimal(free_arg, value.before_work);
    decimal(start_arg, now());
    CHECK(call(LINUX_SYS_execve, (word)argv[0], (word)argv, 0) == 0);
    finish(125);
  }
  value.work_start = now();
  for (word i = 0; i < pages; i++) {
    volatile word *first = memory + i * (PAGE / sizeof(word));
    CHECK(*first == i + 17);
    if (work == WRITE_PAGES) {
      *first ^= ~0UL;
      CHECK(*first == ~(i + 17));
    }
  }
  report(fd, gate, &value);
}

static void
emit(const char *kind, const word *values, word count)
{
  char line[448];
  char *p = append(line, kind);
  for (word i = 0; i < count; ++i) {
    *p++ = ' ';
    p = decimal(p, values[i]);
  }
  *p++ = '\n';
  write_all(1, line, p - line);
}

static void
measure(volatile word *memory, word pages, int work, int iteration)
{
  int result[2], gate[2], status;
  CHECK(call(LINUX_SYS_pipe2, (word)result, 0, 0) == 0);
  CHECK(call(LINUX_SYS_pipe2, (word)gate, 0, 0) == 0);
  word base = free_pages();
  word start = now();
  long pid = call(LINUX_SYS_clone, 17, 0, 0);
  CHECK(pid >= 0);
  if (!pid) {
    close_fd(result[0]);
    close_fd(gate[1]);
    child_work(work, memory, pages, result[1], gate[0]);
  }
  word parent_return = now();
  close_fd(result[1]);
  close_fd(gate[0]);
  struct sample value;
  read_all(result[0], &value, sizeof(value));
  CHECK(value.entered >= start && value.work_start >= value.entered && value.done >= value.work_start);
  word held = free_pages();
  write_all(gate[1], "x", 1);
  CHECK(call(LINUX_SYS_wait4, pid, (word)&status, 0) == pid && status == 0);
  word end = now();
  word restored = free_pages();
  for (word i = 0; i < pages; ++i)
    CHECK(memory[i * (PAGE / sizeof(word))] == i + 17);
  close_fd(result[0]);
  close_fd(gate[1]);
  if (iteration >= 0) {
    word fields[] = {pages, work, iteration, pid, parent_return - start, value.entered - start,
                     value.done - value.work_start, value.done - start, end - start,
                     base, value.before_work, value.after_work, held, restored};
    emit("MEMFORK", fields, sizeof(fields) / sizeof(fields[0]));
  }
}

void __attribute__((noreturn))
benchmark_main(word *stack)
{
  if (stack[0] == 7) {
    struct sample value = {.entered = parse((const char *)stack[5]),
                           .work_start = parse((const char *)stack[6]),
                           .before_work = parse((const char *)stack[7])};
    report(parse((const char *)stack[3]), parse((const char *)stack[4]), &value);
  }
  CHECK(stack[0] == 1);
  static const word pages_for_size[] = {16, 1024, 4096};
  const word initial_brk = call(LINUX_SYS_brk, 0, 0, 0);
  CHECK(initial_brk % PAGE == 0);
  for (word size = 0; size < sizeof(pages_for_size) / sizeof(pages_for_size[0]); ++size) {
    word pages = pages_for_size[size];
    word before = free_pages();
    word stamp = now();
    word limit = initial_brk + pages * PAGE;
    CHECK(call(LINUX_SYS_brk, limit, 0, 0) == (long)limit);
    word grow_ns = now() - stamp;
    volatile word *memory = (void *)initial_brk;
    for (word i = 0; i < pages; ++i) {
      volatile word *first = memory + i * (PAGE / sizeof(word));
      CHECK(*first == 0);
      *first = i + 17;
    }
    for (int work = DO_EXEC; work <= WRITE_PAGES; work++) {
      measure(memory, pages, work, -1);
      word idle = free_pages();
      for (int i = 0; i < SAMPLES; i++)
        measure(memory, pages, work, i);
      CHECK(free_pages() == idle);
    }
    CHECK(call(LINUX_SYS_brk, initial_brk, 0, 0) == (long)initial_brk);
    word growth[] = {pages, grow_ns, before, free_pages()};
    emit("MEMGROW", growth, sizeof(growth) / sizeof(growth[0]));
  }
  write_all(1, "MEMFORK-PASS\n", 13);
  finish(0);
}

#ifndef WHU_BOOT_H
#define WHU_BOOT_H
#include "kernel/types.h"
#include "kernel/param.h"

// 固件交接和资源所有权：docs/spec/boot-firmware-contract.md。
#define BOOT_MAX_RAM 32
#define BOOT_MAX_RESERVED 128
#define BOOT_MAX_CPUS 64
#define BOOT_MAX_INTC 128
#define BOOT_DTB_LIMIT (1024U * 1024)
#define BOOT_ARGS_LIMIT 1024
#define BOOT_STACK_SIZE 8192
#define BOOT_RNG_SEED_SIZE 32U

struct boot_range { uint64 start, end; };
struct boot_cpu_desc { uint64 hwid; uint32 intc_phandle, plic_context; };
struct boot_resources {
  struct boot_range ram[BOOT_MAX_RAM], reserved[BOOT_MAX_RESERVED];
  struct boot_cpu_desc cpu[BOOT_MAX_CPUS];
  uint ram_count, reserved_count, cpu_count;
  uint64 dtb_size, timebase_hz, initrd_start, initrd_end;
  // Offset of the bounded /chosen/rng-seed in the original DTB; zero if absent.
  uint64 rng_seed_offset;
  uint64 uart, plic;
  uint32 uart_irq;
  char args[BOOT_ARGS_LIMIT];
};

enum boot_error {
  BOOT_OK, BOOT_BAD_HEADER, BOOT_BAD_STRUCTURE, BOOT_BAD_PROPERTY,
  BOOT_CAPACITY, BOOT_BAD_RANGE, BOOT_BAD_CPU, BOOT_MISSING_RESOURCE
};
int boot_fdt_parse(const void *, uint64, struct boot_resources *);
const char *boot_error_string(int);
int boot_range_add(struct boot_range *, uint *, uint, uint64, uint64);
int boot_ranges_normalize(struct boot_range *, uint *);
int boot_page_usable(const struct boot_resources *, uint64);

enum cpu_boot_state { CPU_OFFLINE, CPU_REQUESTED, CPU_ENTERED, CPU_ONLINE };
struct boot_cpu {
  uint32 plic_context;
  int state;
  int timer_backend;
  uint64 timer_programs, timer_ecalls;
  uint64 ipi_sent, ipi_received;
} __attribute__((aligned(64)));

struct boot_info {
  uint64 dtb_paddr, timebase_hz;
  struct boot_resources resources;
  uint cpu_count;
  int timer_mode, selftest;
  char firmware_args[BOOT_ARGS_LIMIT];
};
extern struct boot_info boot_info;
extern struct boot_cpu boot_cpus[NCPU];
extern volatile uint64 boot_online_mask;
extern uint64 boot_hartid;
void boot_clear_bss(void);
void boot_primary(uint64, uint64);
void boot_secondary(uint64);
void boot_start_secondaries(void);
void boot_wait_scheduler(void);
void boot_release_scheduler(void);
void boot_cpu_online(void);
int boot_cpu_id(void);
void boot_fault(uint64,uint64,uint64) __attribute__((noreturn));
void boot_diag(const char *);
void boot_panic(const char *) __attribute__((noreturn));
void arch_start_cpu(uint);
void arch_timer_init(void);
void arch_timer_set_deadline(uint64);
void arch_timer_cancel(void);
void arch_cpu_kick(int);
void arch_ipi_ack(void);
void arch_park(void) __attribute__((noreturn));
void platform_shutdown(int) __attribute__((noreturn));
uint64 clock_frequency(void);
uint64 clock_ticks_to_ns(uint64);
uint64 clock_ns_to_ticks(uint64);
uint64 clock_tick_interval(void);
void boot_realtime_init(void);
// Immutable after boot. A zero epoch selects syscall fallback for wall time.
struct boot_clock_base { uint64 hz, epoch_ticks, epoch_ns, ns_per_tick; };
_Static_assert(sizeof(struct boot_clock_base) == 32, "vDSO clock data");
void boot_clock_base(struct boot_clock_base *);
struct boot_rtc_time { uint year, month, day, hour, minute, second; };
int boot_rtc_read(uint64 *);
int boot_rtc_set(const struct boot_rtc_time *);
int boot_realtime_ns(uint64 *);
int boot_tai_ns(uint64 *);
void boot_clock_init(void);
void boot_clock_rearm(void);
void boot_clock_idle_io(void);
int boot_clock_poll_rt(int idle);
int boot_clock_sleep_until(uint64 deadline);
struct clock_waiter {
  struct clock_waiter *next;
  struct proc *task;
  void *channel;
  uint64 deadline;
};
// Zero registers an interruptible wait, one means the deadline already passed.
// The caller owns the registered entry until it wakes and cancels it.
int boot_clock_wait_prepare(struct clock_waiter *, uint64, void *);
void boot_clock_wait_cancel(struct clock_waiter *);
uint64 timer_next_deadline(void);
void boot_clock_tick(int);
void kernel_main(void);
#endif

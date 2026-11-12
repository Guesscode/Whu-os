#include "kernel/arch.h"
#include "kernel/defs.h"
#include "boot.h"
#include "kernel/page.h"
#if defined(__riscv)
#include "kernel/arch/riscv/sbi.h"
#endif

void boot_selftest(void)
{
  int test = boot_info.selftest;
  if (!test)
    return;
  if (test == 3 || test == 4) {
    printk("BOOT-SELFTEST: %s\n", test == 3 ? "poweroff" : "reboot");
    platform_shutdown(test == 4);
  }
  if (test == 1) {
#if defined(__loongarch__)
    extern void loongarch_trap_selftest(void);
    loongarch_trap_selftest();
#endif
    if (clock_ticks_to_ns(clock_frequency()) != 1000000000UL ||
        clock_ns_to_ticks(1000000000UL) != clock_frequency() ||
        clock_ns_to_ticks(1) != 1)
      panic("clock conversion selftest");
    uint64 wall;
    if (boot_realtime_ns(&wall) || wall < 946684800000000000UL)
      panic("wall clock selftest");
    void *batch[64];
    if (page_batch_alloc(batch, 64, PAGE_ZERO) != 64)
      panic("batch allocation selftest");
    for (uint i = 0; i < 64; i++) {
      if (!boot_page_usable(&boot_info.resources, kva_to_pa((uint64)batch[i])))
        panic("batch reservation selftest");
      for (uint j = 0; j < PGSIZE / sizeof(uint64); j++)
        if (((uint64 *)batch[i])[j])
          panic("zero page selftest");
      for (uint j = 0; j < i; j++)
        if (batch[j] == batch[i])
          panic("duplicate page selftest");
    }
    page_batch_free(batch, 64);
    void *page = kalloc();
    if (!page || !boot_page_usable(&boot_info.resources,
                                    kva_to_pa((uint64)page)))
      panic("allocator ownership selftest");
    kfree(page);
#if defined(__riscv)
    struct sbiret r = sbi_ecall(0x7fffffffUL, 0, 1, 2, 3, 4, 5, 6);
    if (r.error != -2)
      panic("unsupported SBI service selftest");
    if (sbi_fence(2, 1, boot_hartid, 0, 0, 0))
      panic("RFENCE ASID selftest");
    for (uint i = 0; i < boot_info.cpu_count; i++) {
      r = sbi_hart_status(i);
      if (r.error || r.value != 0)
        panic("HSM online status selftest");
    }
    printk("BOOT-SELFTEST: SBI version=%lx caps=%lx PASS\n",
           firmware_caps.version, firmware_caps.flags);
#endif
    if (boot_page_usable(&boot_info.resources, boot_info.dtb_paddr) ||
        boot_page_usable(&boot_info.resources,
                         boot_info.dtb_paddr + boot_info.resources.dtb_size - 1))
      panic("DTB reservation selftest");
    extern pagetable_t kernel_pagetable;
    arch_tlb_flush(kernel_pagetable, 0, 0);
    arch_icache_sync();
    for (uint i = 0; i < boot_info.cpu_count; i++) {
      if (i == boot_hartid)
        continue;
      uint64 previous = __atomic_load_n(&boot_cpus[i].ipi_received,
                                        __ATOMIC_ACQUIRE);
      uint64 start = r_time();
      arch_cpu_kick(i);
      while (__atomic_load_n(&boot_cpus[i].ipi_received,
                             __ATOMIC_ACQUIRE) == previous) {
        arch_tlb_poll();
        if (r_time() - start > clock_frequency() * 2)
          panic("directed IPI selftest timeout");
      }
    }
    printk("BOOT-SELFTEST: resources/DTB/IPI/fence PASS\n");
  }
}

#include "kernel/arch.h"
#include "kernel/defs.h"
#include "boot.h"
#include "kernel/page.h"
#if defined(__riscv)
#include "kernel/arch/riscv/sbi.h"
#endif

#ifndef PLATFORM_SUBMISSION
// services runs before any secondary CPU enters the scheduler.
static void
check_page_block(void)
{
  enum { order = 2, pages = 1 << order };
  struct page_stats before, held, after;
  page_get_stats(&before);
  void *base;
  if (page_alloc(order, PAGE_ZERO, &base)) panic("block allocation");
  page_get_stats(&held);
  uint64 pa = kva_to_pa((uint64)base);
  if ((pa & (pages * PGSIZE - 1)) || held.free_pages + pages != before.free_pages)
    panic("block alignment or accounting");
  for (uint i = 0; i < pages; i++) {
    uint64 address = pa + i * PGSIZE;
    if (!boot_page_usable(&boot_info.resources, address) ||
        pa_to_kva(address) != (uint64)base + i * PGSIZE)
      panic("block spans reserved memory");
  }
  for (uint i = 0; i < pages * PGSIZE / sizeof(uint64); i++)
    if (((uint64 *)base)[i]) panic("block zeroing");
  if (page_free((char *)base + PGSIZE, 0) != -22 ||
      page_free(base, order - 1) != -22 || page_free(base, order) ||
      page_free(base, order) != -22)
    panic("block ownership");
  page_get_stats(&after);
  if (after.free_pages != before.free_pages) panic("block recovery");
}
#endif

void boot_selftest(void)
{
  int test=boot_info.selftest;
  if(!test)return;
  if(test==3 || test==4) {
    printk("BOOT-SELFTEST: %s\n",test==3?"poweroff":"reboot");
    platform_shutdown(test==4);
  }
  if(test==1) {
#ifndef PLATFORM_SUBMISSION
    check_page_block();
#endif
#if defined(__loongarch__)
    extern void loongarch_trap_selftest(void);
    loongarch_trap_selftest();
#endif
    if(clock_ticks_to_ns(clock_frequency())!=1000000000UL ||
       clock_ns_to_ticks(1000000000UL)!=clock_frequency() || clock_ns_to_ticks(1)!=1)
      panic("clock conversion selftest");
    uint64 wall;if(boot_realtime_ns(&wall) || wall<946684800000000000UL)panic("wall clock selftest");
    void *batch[64];
    if(page_batch_alloc(batch,64,PAGE_ZERO)!=64)panic("batch allocation selftest");
    for(uint i=0;i<64;i++) {
      if(!boot_page_usable(&boot_info.resources,kva_to_pa((uint64)batch[i])))panic("batch reservation selftest");
      for(uint j=0;j<4096/sizeof(uint64);j++)if(((uint64 *)batch[i])[j])panic("zero page selftest");
      for(uint j=0;j<i;j++)if(batch[j]==batch[i])panic("duplicate page selftest");
    }
    page_batch_free(batch,64);
    void *page=kalloc();
    if(!page || !boot_page_usable(&boot_info.resources,kva_to_pa((uint64)page)))
      panic("allocator ownership selftest");
    kfree(page);
#if defined(__riscv)
    struct sbiret r=sbi_ecall(0x7fffffffUL,0,1,2,3,4,5,6);
    if(r.error!=-2)panic("unsupported SBI service selftest");
    if(sbi_fence(2,1,boot_hartid,0,0,0))panic("RFENCE ASID selftest");
    for(uint i=0;i<boot_info.cpu_count;i++) {
      r=sbi_hart_status(i);
      if(r.error || r.value!=0)panic("HSM online status selftest");
    }
    printk("BOOT-SELFTEST: SBI version=%lx caps=%lx PASS\n",
      firmware_caps.version,firmware_caps.flags);
#endif
    if(boot_page_usable(&boot_info.resources,boot_info.dtb_paddr) ||
       boot_page_usable(&boot_info.resources,boot_info.dtb_paddr+boot_info.resources.dtb_size-1))
      panic("DTB reservation selftest");
    extern pagetable_t kernel_pagetable;
    arch_tlb_flush(kernel_pagetable,0,0);
    arch_icache_sync();
    for(uint i=0;i<boot_info.cpu_count;i++) {
      if(i==boot_hartid)continue;
      uint64 previous=__atomic_load_n(&boot_cpus[i].ipi_received,__ATOMIC_ACQUIRE),start=r_time();
      arch_cpu_kick(i);
      while(__atomic_load_n(&boot_cpus[i].ipi_received,__ATOMIC_ACQUIRE)==previous) {
        arch_tlb_poll();
        if(r_time()-start>clock_frequency()*2)panic("directed IPI selftest timeout");
      }
    }
    printk("BOOT-SELFTEST: resources/DTB/IPI/fence PASS\n");
  }
  if(test==2) {
    enum {N=4000};
    arch_timer_cancel();
#if defined(__riscv)
    if(firmware_caps.flags&FW_TIME) {
      uint64 start=r_time();
      for(int i=0;i<N;i++)if(sbi_set_timer(~0UL))panic("timer benchmark SBI");
      uint64 elapsed=r_time()-start;
      printk("PERF timer=sbi operations=%d ticks=%lu hz=%lu\n",N,elapsed,clock_frequency());
    }
    if(boot_cpus[boot_hartid].timer_backend==2) {
      uint64 start=r_time();
      for(int i=0;i<N;i++)arch_timer_set_deadline(~0UL);
      uint64 elapsed=r_time()-start;
      printk("PERF timer=sstc operations=%d ticks=%lu hz=%lu\n",N,elapsed,clock_frequency());
    }
#endif
    uint64 start=r_time();
    for(int i=0;i<N;i++){void *p;if(page_alloc(0,PAGE_ZERO,&p))panic("page benchmark");kfree(p);}
    printk("PERF page=global operations=%d ticks=%lu hz=%lu\n",N,r_time()-start,clock_frequency());
    void *batch[32];start=r_time();
    for(int i=0;i<N/32;i++) {
      if(page_batch_alloc(batch,32,PAGE_ZERO)!=32)panic("batch page benchmark");
      page_batch_free(batch,32);
    }
    printk("PERF page=batch operations=%d ticks=%lu hz=%lu\n",N,r_time()-start,clock_frequency());
    boot_clock_init();
  }
}

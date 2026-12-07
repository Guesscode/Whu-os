#include "kernel/types.h"
#include "kernel/arch.h"
#include "kernel/memlayout.h"
#include "kernel/defs.h"
#include "boot.h"
#if defined(__riscv)
#include "kernel/arch/riscv/sbi.h"
#endif

// Firmware and Docker/QEMU boot contract: docs/spec/boot-firmware-contract.md.
struct boot_info boot_info;
struct boot_cpu boot_cpus[NCPU];
volatile uint64 boot_online_mask;
uint64 boot_hartid;
static int core_ready, scheduler_ready;
unsigned long platform_uart_base, platform_plic_base, platform_virtio_base[2];
unsigned int platform_uart_irq;

// The primary already has its stack; linker scripts exclude all stacks here.
void boot_clear_bss(void)
{
  extern char bss_start[],bss_end[];
  memset(bss_start,0,bss_end-bss_start);
}

void boot_diag(const char *text)
{
#if defined(__loongarch__)
  volatile uchar *uart = (void *)0x800000001fe001e0UL;
#else
  volatile uchar *uart = (void *)pa_to_kva(0x10000000UL);
#endif
  while (*text) {
    uint timeout=1000000;
    while (!(uart[5]&0x20) && --timeout) ;
    if (!timeout) return;
    uart[0]=*text++;
  }
}
void boot_panic(const char *reason)
{
  intr_off();
  __atomic_store_n(&scheduler_ready,-1,__ATOMIC_RELEASE);
  boot_diag("\nBOOT-FAIL: "); boot_diag(reason); boot_diag("\n");
  arch_park();
}

int boot_cpu_id(void)
{
#if defined(__loongarch__)
  return la_cpuid()&0x1ff;
#else
  return r_tp();
#endif
}
uint64 clock_frequency(void) { return boot_info.timebase_hz; }
uint64 clock_tick_interval(void) { return boot_info.timebase_hz/10; }
uint64 clock_ticks_to_ns(uint64 t)
{
  uint64 hz=clock_frequency(), q=t/hz, rem=t%hz;
  if(q>~0UL/1000000000UL) return ~0UL;
  uint64 whole=q*1000000000UL,part=rem*1000000000UL/hz;
  return whole>~0UL-part?~0UL:whole+part;
}
uint64 clock_ns_to_ticks(uint64 n)
{
  uint64 hz=clock_frequency(), q=n/1000000000UL, rem=n%1000000000UL;
  if(q>~0UL/hz) return ~0UL;
  uint64 fraction=rem*hz;
  uint64 whole=q*hz,part=fraction/1000000000UL+(fraction%1000000000UL!=0);
  return whole>~0UL-part?~0UL:whole+part;
}

static int option(const char *word, const char *name)
{
  uint n=strlen(name);
  return !strncmp(word,name,n) && (!word[n] || word[n]==' ');
}

static void reserve(uint64 start,uint64 end)
{
  int e=boot_range_add(boot_info.resources.reserved,&boot_info.resources.reserved_count,
                       BOOT_MAX_RESERVED,start,end-start);
  if(e) boot_panic(boot_error_string(e));
}

void boot_primary(uint64 hwid,uint64 dtb)
{
  // 记录本次主核身份
  boot_hartid=hwid;
  // 两个受支持的 QEMU 固件 ABI 均提供稳定 RAM 内的 FDT。
  if(!dtb || (dtb&7)) boot_panic("unaligned/null DTB");
#if defined(__riscv)
  if(dtb<0x80000000UL || dtb>0x100000000UL-BOOT_DTB_LIMIT)
    boot_panic("DTB outside early RAM window");
#else
  dtb=kva_to_pa(dtb);
  if(dtb>0x100000000UL-BOOT_DTB_LIMIT) boot_panic("DTB outside early RAM window");
#endif
  boot_info.dtb_paddr=dtb;
  int e=boot_fdt_parse((void *)pa_to_kva(dtb),BOOT_DTB_LIMIT,&boot_info.resources);
  if(e) boot_panic(boot_error_string(e));
  struct boot_resources *r=&boot_info.resources;
  if(boot_info.firmware_args[0]) {
    if(r->args[0] && strncmp(r->args,boot_info.firmware_args,BOOT_ARGS_LIMIT))
      boot_panic("conflicting firmware command lines");
    safestrcpy(r->args,boot_info.firmware_args,BOOT_ARGS_LIMIT);
  }
  if(r->cpu_count>NCPU) boot_panic("DTB CPU count exceeds profile capacity");
  if(hwid>=r->cpu_count)boot_panic("boot CPU missing from DTB");
  boot_info.cpu_count=r->cpu_count;
  uint64 found=0;
  for(uint i=0;i<r->cpu_count;i++) {
    uint64 id=r->cpu[i].hwid;
    if(id>=r->cpu_count || (found&(1UL<<id)))boot_panic("QEMU CPU IDs must be contiguous");
    found|=1UL<<id;
    boot_cpus[id].plic_context=r->cpu[i].plic_context;
  }
#if defined(__riscv)
  if(!r->timebase_hz || !r->plic || !r->uart || r->uart_irq==~0U)
    boot_panic("missing RISC-V clock/IRQ/console resource");
  boot_info.timebase_hz=r->timebase_hz;
  platform_uart_base=pa_to_kva(r->uart);
  platform_uart_irq=r->uart_irq;
  platform_plic_base=pa_to_kva(r->plic);
  platform_virtio_base[0]=pa_to_kva(0x10001000UL); platform_virtio_base[1]=pa_to_kva(0x10002000UL);
  for(uint i=0;i<r->cpu_count;i++)
    if(boot_cpus[i].plic_context==~0U) boot_panic("missing PLIC S-mode context");
  sbi_initialize();
#else
  uint64 base=la_cpucfg(4), ratio=la_cpucfg(5);
  uint64 mult=ratio&0xffff, div=(ratio>>16)&0xffff;
  if(!base || !mult || !div || base>~0UL/mult) boot_panic("invalid constant timer frequency");
  boot_info.timebase_hz=base*mult/div;
  platform_uart_base=0x8000000000000000UL|(r->uart?r->uart:0x1fe001e0UL);
  platform_uart_irq=r->uart_irq==~0U?2:r->uart_irq;
#endif
  if(boot_info.timebase_hz<1000000 || boot_info.timebase_hz>10000000000UL)
    boot_panic("timebase outside supported range");
  for(char *p=r->args;*p;) {
    while(*p==' ')p++;
    if(option(p,"timer.backend=sbi"))boot_info.timer_mode=1;
    else if(option(p,"timer.backend=sstc"))boot_info.timer_mode=2;
    else if(option(p,"boot.selftest=services"))boot_info.selftest=1;
    else if(option(p,"boot.selftest=perf"))boot_info.selftest=2;
    else if(option(p,"boot.selftest=poweroff"))boot_info.selftest=3;
    else if(option(p,"boot.selftest=reboot"))boot_info.selftest=4;
    else if(option(p,"boot.selftest=early-fault"))boot_info.selftest=5;
    else if(option(p,"boot.selftest=late-cpu"))boot_info.selftest=6;
    else if(option(p,"timer.backend=auto") || option(p,"smp.policy=strict")) ;
    else if(!strncmp(p,"timer.backend=",14) || !strncmp(p,"smp.policy=",11) ||
            !strncmp(p,"boot.selftest=",14) || !strncmp(p,"dtb.relocate=",13) || !strncmp(p,"sync.backend=",13))
      boot_panic("invalid boot option");
    while(*p && *p!=' ')p++;
  }
#if defined(__riscv)
  if(!(firmware_caps.flags&FW_RFENCE))boot_panic("SBI RFENCE required");
  if(boot_info.cpu_count>1 &&
     (firmware_caps.flags&(FW_IPI|FW_HSM))!=(FW_IPI|FW_HSM))
    boot_panic("SBI IPI/HSM required for SMP");
#else
  if(boot_info.timer_mode)boot_panic("RISC-V timer backend unavailable on LoongArch");
#endif
  extern char end[];
  uint64 kernel_end=kva_to_pa((uint64)end), kernel_start=kva_to_pa(KERNBASE);
  int image_ram=0,dtb_ram=0;
  for(uint i=0;i<r->ram_count;i++) {
#if defined(__riscv)
    if (r->ram[i].end > kva_to_pa(KSTACK(NPROC - 1)))
      boot_panic("RAM exceeds supervisor direct map");
#endif
    if(kernel_start>=r->ram[i].start && kernel_end<=r->ram[i].end)image_ram=1;
    if(dtb>=r->ram[i].start && dtb<=r->ram[i].end && r->dtb_size<=r->ram[i].end-dtb)dtb_ram=1;
  }
  if(!image_ram || !dtb_ram || dtb>~0UL-r->dtb_size) boot_panic("image/DTB outside declared RAM");
  if(dtb<kernel_end && dtb+r->dtb_size>kernel_start)boot_panic("DTB overlaps kernel");
  if(r->initrd_end && ((r->initrd_start<kernel_end && r->initrd_end>kernel_start) ||
                       (r->initrd_start<dtb+r->dtb_size && r->initrd_end>dtb)))
    boot_panic("initrd overlaps image/DTB");
  for(uint i=0;i<r->reserved_count;i++)
    if(kernel_start<r->reserved[i].end && kernel_end>r->reserved[i].start)
      boot_panic("firmware reservation overlaps kernel image");
  reserve(kernel_start,kernel_end);
#if defined(__riscv)
  reserve(0x80000000UL,kernel_start); // QEMU firmware load contract, not a RAM guess.
#else
  reserve(0,kernel_start); // QEMU low boot area and firmware handoff data.
#endif
  reserve(dtb,dtb+r->dtb_size);
  boot_ranges_normalize(r->reserved,&r->reserved_count);
  // Consume only after validating and reserving the complete firmware DTB.
  // Missing seed leaves native boot usable; standard Linux exec will fail.
  uchar *seed = r->rng_seed_offset ? (uchar *)pa_to_kva(dtb) + r->rng_seed_offset : 0;
  exec_random_init(seed);
  if (seed)
    for (uint i = 0; i < BOOT_RNG_SEED_SIZE; i++) ((volatile uchar *)seed)[i] = 0;
  r->rng_seed_offset = 0;
  if(boot_info.selftest==5)asm volatile(".word 0");
  kernel_main();
  boot_panic("kernel main returned");
}

void boot_secondary(uint64 hwid)
{
  // The primary publishes all shared resources before requesting a CPU start.
  if(!__atomic_load_n(&core_ready,__ATOMIC_ACQUIRE))boot_panic("secondary before public initialization");
  if(hwid>=boot_info.cpu_count || hwid==boot_hartid)boot_panic("invalid secondary CPU ID");
  int expected=CPU_REQUESTED;
  if(!__atomic_compare_exchange_n(&boot_cpus[hwid].state,&expected,CPU_ENTERED,0,
                                 __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))arch_park();
  kernel_main();
  boot_panic("secondary main returned");
}

void boot_cpu_online(void)
{
  uint id=boot_cpu_id();
  // Keep the strict-timeout regression without a runtime hotplug protocol.
  if(boot_info.selftest==6 && id!=boot_hartid && id==(boot_hartid+1)%boot_info.cpu_count) {
    uint64 start=r_time();while(r_time()-start<clock_frequency()*3)arch_tlb_poll();
  }
  if(__atomic_load_n(&scheduler_ready,__ATOMIC_ACQUIRE)<0) {
    if(boot_info.selftest==6)printk("BOOT-LATE: hwid=%u rejected failed boot\n",id);
    arch_park();
  }
  int expected=id==boot_hartid?CPU_OFFLINE:CPU_ENTERED;
  if(!__atomic_compare_exchange_n(&boot_cpus[id].state,&expected,CPU_ONLINE,0,
                                 __ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))boot_panic("CPU already online");
  __atomic_fetch_or(&boot_online_mask,1UL<<id,__ATOMIC_RELEASE);
}
void boot_start_secondaries(void)
{
  __atomic_store_n(&core_ready,1,__ATOMIC_RELEASE);
  for(uint id=0;id<boot_info.cpu_count;id++) {
    if(id==boot_hartid)continue;
    __atomic_store_n(&boot_cpus[id].state,CPU_REQUESTED,__ATOMIC_RELEASE);
    arch_start_cpu(id);
  }
  uint64 expected=(1UL<<boot_info.cpu_count)-1,start=r_time();
  uint64 timeout=clock_frequency()*(boot_info.selftest==6?2:30);
  while(__atomic_load_n(&boot_online_mask,__ATOMIC_ACQUIRE)!=expected) {
    arch_tlb_poll();
    if(__atomic_load_n(&scheduler_ready,__ATOMIC_ACQUIRE)<0)arch_park();
    if(r_time()-start>timeout)boot_panic("secondary online timeout");
  }
}
void boot_release_scheduler(void)
{
  int expected=0;
  if(!__atomic_compare_exchange_n(&scheduler_ready,&expected,1,0,
                                 __ATOMIC_RELEASE,__ATOMIC_RELAXED))boot_panic("failed scheduler gate");
}
void boot_wait_scheduler(void)
{
  uint64 start=r_time();
  for(;;) {
    int ready=__atomic_load_n(&scheduler_ready,__ATOMIC_ACQUIRE);
    if(ready>0)return;
    if(ready<0)arch_park();
    arch_tlb_poll();
    if(r_time()-start>clock_frequency()*35)boot_panic("scheduler gate timeout");
  }
}

#include "types.h"
#include "param.h"
#include "arch.h"
#include "memlayout.h"
#include "defs.h"
#include "irq.h"
#include "boot/boot.h"
#include "virtio_ro.h"
#include "linux_signal.h"
#include "linux_device.h"
#ifdef PLATFORM_SUBMISSION
#include "ltp_runtest.h"
#endif

// 公共启动顺序只有一份；架构 start 只完成固件/CPU 本地入口契约。
void kernel_main(void)
{
  if((uint)cpuid()==boot_hartid) {
    consoleinit();printkinit();
    printk("\nxv6 kernel is booting\n");
    printk("WHU-OS %s boot-hwid=%lu cpus=%u hz=%lu dtb=%lu bytes\n",
      ARCH_NAME,boot_hartid,boot_info.cpu_count,
      clock_frequency(),boot_info.resources.dtb_size);
#ifdef PLATFORM_SUBMISSION
    printk("submission: ltp cases=%d selection=%s\n",
      LTP_SELECTION_COUNT, LTP_SELECTION_SHA256);
#endif
    kinit();kvminit();procinit();trapinit();irq_init();
    kvminithart();trapinithart();platform_irq_init_cpu();boot_realtime_init();
    // The shared signal/vDSO page needs the actual boot clock epoch.
    linux_signal_init();
    binit();iinit();fileinit();linux_device_init();virtio_disk_init();virtio_ro_init();userinit();
    boot_cpu_online();
    printk("cpu %d hwid=%lu online timer=%s\n",cpuid(),boot_hartid,
      boot_cpus[cpuid()].timer_backend==2?"sstc":boot_cpus[cpuid()].timer_backend==1?"sbi":"native");
    boot_start_secondaries();    // 开始唤醒次级 CPU；它们在 boot_secondary() 中调用 kernel_main()。
    extern void boot_selftest(void);
    boot_selftest();             // 运行自检
    printk("BOOT: online=0x%lx scheduler-ready\n",(uint64)boot_online_mask);
    boot_release_scheduler();    // 释放调度器，次核 CPU 现在可以进入调度器。
  } else {
    kvminithart();trapinithart();platform_irq_init_cpu();
    boot_cpu_online();
    printk("cpu %d hwid=%lu online\n",cpuid(),(uint64)cpuid());
    boot_wait_scheduler();
  }
  scheduler();
}

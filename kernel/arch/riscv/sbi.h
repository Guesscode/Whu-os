#ifndef WHU_SBI_H
#define WHU_SBI_H
#include "kernel/types.h"
#define SBI_BASE 0x10UL
#define SBI_TIME 0x54494d45UL
#define SBI_IPI 0x735049UL
#define SBI_RFENCE 0x52464e43UL
#define SBI_HSM 0x48534dUL
#define SBI_SRST 0x53525354UL
enum sbi_cap { FW_TIME=1, FW_IPI=2, FW_RFENCE=4, FW_HSM=8, FW_SRST=16 };
struct sbiret { long error; uint64 value; };
struct firmware_caps { uint64 version, implementation, flags; };
extern struct firmware_caps firmware_caps;
static inline struct sbiret sbi_ecall(uint64 eid, uint64 fid, uint64 x0,
                                    uint64 x1, uint64 x2, uint64 x3,
                                    uint64 x4, uint64 x5)
{
  register uint64 a0 asm("a0")=x0, a1 asm("a1")=x1, a2 asm("a2")=x2;
  register uint64 a3 asm("a3")=x3, a4 asm("a4")=x4, a5 asm("a5")=x5;
  register uint64 a6 asm("a6")=fid, a7 asm("a7")=eid;
  asm volatile("ecall" : "+r"(a0), "+r"(a1)
    : "r"(a2), "r"(a3), "r"(a4), "r"(a5), "r"(a6), "r"(a7) : "memory");
  return (struct sbiret){(long)a0,a1};
}
void sbi_initialize(void);
long sbi_set_timer(uint64);
long sbi_send_ipi(uint64, uint64);
long sbi_fence(uint64, uint64, uint64, uint64, uint64, uint64);
long sbi_hart_start(uint64, uint64, uint64);
struct sbiret sbi_hart_status(uint64);
long sbi_system_reset(uint64, uint64);
#endif

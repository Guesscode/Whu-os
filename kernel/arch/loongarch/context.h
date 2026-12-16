// 汇编偏移与 C 布局编译期核对。见 docs/spec/boot-firmware-contract.md.
#ifndef WHU_CONTEXT_LOONGARCH_H
#define WHU_CONTEXT_LOONGARCH_H
#define TF_TLB_GENERATION 0
#define TF_KERNEL_SP 8
#define TF_KERNEL_TRAP 16
#define TF_EPC 24
#define TF_KERNEL_HARTID 32
#define TF_RA 40
#define TF_TP 48
#define TF_SP 56
#define TF_A0 64
#define TF_A1 72
#define TF_A2 80
#define TF_A3 88
#define TF_A4 96
#define TF_A5 104
#define TF_A6 112
#define TF_A7 120
#define TF_T0 128
#define TF_T1 136
#define TF_T2 144
#define TF_T3 152
#define TF_T4 160
#define TF_T5 168
#define TF_T6 176
#define TF_T7 184
#define TF_T8 192
#define TF_R21 200
#define TF_FP 208
#define TF_S0 216
#define TF_S1 224
#define TF_S2 232
#define TF_S3 240
#define TF_S4 248
#define TF_S5 256
#define TF_S6 264
#define TF_S7 272
#define TF_S8 280
#define TF_FREGS 288
#define TF_FCSR 544
#define TF_USER_START 560
#define TF_USER_RUNTIME 568
#define TF_FP_LIVE 576
#ifndef __ASSEMBLER__
struct context {
  uint64 ra, sp;
  uint64 s0, s1, s2, s3, s4, s5, s6, s7, s8;
  uint64 fp;
};
struct trapframe {
  uint64 user_tlb_generation;
  uint64 kernel_sp;
  uint64 kernel_trap;
  uint64 epc;
  uint64 kernel_hartid;
  uint64 ra;
  uint64 tp;
  uint64 sp;
  uint64 a0;
  uint64 a1;
  uint64 a2;
  uint64 a3;
  uint64 a4;
  uint64 a5;
  uint64 a6;
  uint64 a7;
  uint64 t0;
  uint64 t1;
  uint64 t2;
  uint64 t3;
  uint64 t4;
  uint64 t5;
  uint64 t6;
  uint64 t7;
  uint64 t8;
  uint64 r21;
  uint64 fp;
  uint64 s0;
  uint64 s1;
  uint64 s2;
  uint64 s3;
  uint64 s4;
  uint64 s5;
  uint64 s6;
  uint64 s7;
  uint64 s8;
  uint64 fregs[32];
  uint64 fcsr;
  uint64 fcc;
  uint64 user_start, user_runtime;
  uint64 fp_live; // Current hart still holds the frame saved at entry.
};
_Static_assert(__builtin_offsetof(struct trapframe,fp_live) == TF_FP_LIVE, "live FP marker");
_Static_assert(__builtin_offsetof(struct trapframe,user_start) == TF_USER_START, "user entry timestamp");
_Static_assert(__builtin_offsetof(struct trapframe,user_runtime) == TF_USER_RUNTIME, "user time counter");
_Static_assert(__builtin_offsetof(struct trapframe,user_tlb_generation) == TF_TLB_GENERATION, "trapframe user_tlb_generation");
_Static_assert(__builtin_offsetof(struct trapframe,kernel_sp) == TF_KERNEL_SP, "trapframe kernel_sp");
_Static_assert(__builtin_offsetof(struct trapframe,kernel_trap) == TF_KERNEL_TRAP, "trapframe kernel_trap");
_Static_assert(__builtin_offsetof(struct trapframe,epc) == TF_EPC, "trapframe epc");
_Static_assert(__builtin_offsetof(struct trapframe,kernel_hartid) == TF_KERNEL_HARTID, "trapframe kernel_hartid");
_Static_assert(__builtin_offsetof(struct trapframe,ra) == TF_RA, "trapframe ra");
_Static_assert(__builtin_offsetof(struct trapframe,tp) == TF_TP, "trapframe tp");
_Static_assert(__builtin_offsetof(struct trapframe,sp) == TF_SP, "trapframe sp");
_Static_assert(__builtin_offsetof(struct trapframe,a0) == TF_A0, "trapframe a0");
_Static_assert(__builtin_offsetof(struct trapframe,a1) == TF_A1, "trapframe a1");
_Static_assert(__builtin_offsetof(struct trapframe,a2) == TF_A2, "trapframe a2");
_Static_assert(__builtin_offsetof(struct trapframe,a3) == TF_A3, "trapframe a3");
_Static_assert(__builtin_offsetof(struct trapframe,a4) == TF_A4, "trapframe a4");
_Static_assert(__builtin_offsetof(struct trapframe,a5) == TF_A5, "trapframe a5");
_Static_assert(__builtin_offsetof(struct trapframe,a6) == TF_A6, "trapframe a6");
_Static_assert(__builtin_offsetof(struct trapframe,a7) == TF_A7, "trapframe a7");
_Static_assert(__builtin_offsetof(struct trapframe,t0) == TF_T0, "trapframe t0");
_Static_assert(__builtin_offsetof(struct trapframe,t1) == TF_T1, "trapframe t1");
_Static_assert(__builtin_offsetof(struct trapframe,t2) == TF_T2, "trapframe t2");
_Static_assert(__builtin_offsetof(struct trapframe,t3) == TF_T3, "trapframe t3");
_Static_assert(__builtin_offsetof(struct trapframe,t4) == TF_T4, "trapframe t4");
_Static_assert(__builtin_offsetof(struct trapframe,t5) == TF_T5, "trapframe t5");
_Static_assert(__builtin_offsetof(struct trapframe,t6) == TF_T6, "trapframe t6");
_Static_assert(__builtin_offsetof(struct trapframe,t7) == TF_T7, "trapframe t7");
_Static_assert(__builtin_offsetof(struct trapframe,t8) == TF_T8, "trapframe t8");
_Static_assert(__builtin_offsetof(struct trapframe,r21) == TF_R21, "trapframe r21");
_Static_assert(__builtin_offsetof(struct trapframe,fp) == TF_FP, "trapframe fp");
_Static_assert(__builtin_offsetof(struct trapframe,s0) == TF_S0, "trapframe s0");
_Static_assert(__builtin_offsetof(struct trapframe,s1) == TF_S1, "trapframe s1");
_Static_assert(__builtin_offsetof(struct trapframe,s2) == TF_S2, "trapframe s2");
_Static_assert(__builtin_offsetof(struct trapframe,s3) == TF_S3, "trapframe s3");
_Static_assert(__builtin_offsetof(struct trapframe,s4) == TF_S4, "trapframe s4");
_Static_assert(__builtin_offsetof(struct trapframe,s5) == TF_S5, "trapframe s5");
_Static_assert(__builtin_offsetof(struct trapframe,s6) == TF_S6, "trapframe s6");
_Static_assert(__builtin_offsetof(struct trapframe,s7) == TF_S7, "trapframe s7");
_Static_assert(__builtin_offsetof(struct trapframe,s8) == TF_S8, "trapframe s8");
_Static_assert(__builtin_offsetof(struct trapframe,fregs) == TF_FREGS, "FP register offset");
#endif
#endif

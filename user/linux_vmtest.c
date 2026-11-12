#include "syscall_arch.h"
typedef unsigned long word;
#define PAGE 4096UL
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0, $sp\n b vm_entry\n");
#else
__asm__(".global _start\n_start:\n mv a0, sp\n tail vm_entry\n");
#endif

static long
call(word nr, word x0, word x1, word x2, word x3, word x4, word x5)
{
  register word a0 asm(UREG("a0"))=x0, a1 asm(UREG("a1"))=x1;
  register word a2 asm(UREG("a2"))=x2, a3 asm(UREG("a3"))=x3;
  register word a4 asm(UREG("a4"))=x4, a5 asm(UREG("a5"))=x5;
  register word a7 asm(UREG("a7"))=nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3),
               "r"(a4), "r"(a5), "r"(a7) : "memory");
  return a0;
}
static void __attribute__((noreturn)) quit(int n)
{ call(94,n,0,0,0,0,0); for (;;) {} }
static void message(const char *s)
{ word n=0; while(s[n])n++; call(64,1,(word)s,n,0,0,0); }
static void check(int ok, int line)
{
  if (ok) return;
  char out[16]; int n=0;
  do { out[n++]='0'+line%10; line/=10; } while(line);
  message("linux_vmtest: FAIL line=");
  while(n)call(64,1,(word)&out[--n],1,0,0,0);
  message("\n"); quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)
static int valid(word address) { return address < (word)-4095; }
static word anon(word length, word prot)
{ return call(222,0,length,prot,0x22,-1,0); }
static long unmap(word start, word length)
{ return call(215,start,length,0,0,0,0); }
static long clone(void) { return call(220,17,0,0,0,0,0); }
static int wait_child(long pid)
{
  int status=-1;
  CHECK(call(260,pid,(word)&status,0,0,0,0)==pid);
  return status;
}

static void
anonymous_tests(void)
{
  CHECK(anon(0,3)==(word)-22);
  CHECK(anon(PAGE,0)==(word)-95);
  CHECK(call(222,0,PAGE,3,0x32,-1,0)==-22);
  word a=anon(3*PAGE,3); CHECK(valid(a));
  volatile char *p=(void *)a;
  p[0]='A'; p[PAGE]='B'; p[2*PAGE]='C';
  CHECK(unmap(a+1,PAGE)==-22 && unmap(a,0)==-22);
  CHECK(unmap(a+PAGE,1)==0);
  long pid=clone(); CHECK(pid>=0);
  if (!pid) { volatile char bad=p[PAGE]; (void)bad; quit(0); }
  CHECK(wait_child(pid)!=0);
  CHECK(p[0]=='A' && p[2*PAGE]=='C');
  word hole=anon(PAGE,3); CHECK(hole==a+PAGE && *(char *)hole==0);
  pid=clone(); CHECK(pid>=0);
  if (!pid) { p[0]='Z'; quit(0); }
  CHECK(wait_child(pid)==0 && p[0]=='A');
  char *args[]={"missing-vm-exec",0};
  CHECK(call(221,(word)args[0],(word)args,0,0,0,0)<0 && p[0]=='A');
  CHECK(unmap(a,3*PAGE)==0 && unmap(a,3*PAGE)==0);
  word ro=anon(PAGE,1); CHECK(valid(ro));
  CHECK(call(169,ro,0,0,0,0,0)==-14);
  pid=clone(); CHECK(pid>=0);
  if (!pid) { *(volatile char *)ro=1; quit(0); }
  CHECK(wait_child(pid)!=0 && unmap(ro,PAGE)==0);
  word slots[32];
  for(int i=0;i<32;i++) { slots[i]=anon(i?PAGE:3*PAGE,(i&1)?1:3); CHECK(valid(slots[i])); }
  CHECK(anon(PAGE,3)==(word)-12);
  CHECK(unmap(slots[0]+PAGE,PAGE)==-12);
  *(volatile char *)(slots[0]+PAGE)=9;
  for(int i=0;i<32;i++)CHECK(unmap(slots[i],i?PAGE:3*PAGE)==0);
  for(int i=0;i<128;i++) {
    word page=anon(1024*1024,3); CHECK(valid(page));
    *(volatile char *)page=7;
    CHECK(unmap(page,1024*1024)==0);
  }
  message("linux_vmtest: anonymous PASS\n");
}

void __attribute__((noreturn))
vm_entry(word *initial)
{
  (void)initial;
  anonymous_tests();
  quit(0);
}

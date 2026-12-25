#include "syscall_arch.h"

typedef unsigned long word;
#define PAGE 4096UL
#define BASE 0x120000000UL
#define EMPTY (BASE + 0x800128)

#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0, $sp\n b sparse_entry\n");
#else
__asm__(".global _start\n_start:\n mv a0, sp\n tail sparse_entry\n");
#endif
extern char _start[], _image_end[];
static volatile word data __attribute__((section(".sparse_data"))) = 0x123456789abcdef0UL;
static volatile unsigned char bss[2 * PAGE + 37];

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

static void __attribute__((noreturn)) quit(int code)
{ call(94,code,0,0,0,0,0); for (;;) {} }

static void check(int ok, int line)
{
  if (ok) return;
  static const char prefix[]="linux_sparsetest: FAIL line=";
  call(64,1,(word)prefix,sizeof(prefix)-1,0,0,0);
  char digits[16]; int n=0;
  do { digits[n++]='0'+line%10; line/=10; } while(line);
  while(n)call(64,1,(word)&digits[--n],1,0,0,0);
  call(64,1,(word)"\n",1,0,0,0); quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)

static int wait_child(long pid)
{
  int status=-1;
  CHECK(call(260,pid,(word)&status,0,0,0,0)==pid);
  return status;
}

static void fault(word address, int write)
{
  long pid=call(220,17,0,0,0,0,0); CHECK(pid>=0);
  if (!pid) {
    volatile unsigned char *p=(void *)address;
    if (write) *p=7;
    else { unsigned char value=*p; (void)value; }
    quit(0); // Only an actual user fault is accepted by the parent.
  }
  CHECK(wait_child(pid)==11); // Real Linux SIGSEGV status, not exit(255).
}

static void inaccessible(word address)
{
  CHECK(call(101,address,0,0,0,0,0)==-14); // copyin(timespec)
  CHECK(call(169,address,0,0,0,0,0)==-14); // copyout(timeval)
  CHECK(call(56,-100,address,0,0,0,0)==-14); // copyinstr(path)
  fault(address,0);
  fault(address,1);
}

void __attribute__((noreturn))
sparse_entry(word *initial)
{
  word argc=initial[0];
  CHECK((argc==3 || argc==4) && ((word)initial&15)==0);
  char *self=(void *)initial[1], *bad=(void *)initial[2], *number=(void *)initial[3];
  int remaining=0;
  for(char *s=number;*s;s++) { CHECK(*s>='0' && *s<='9'); remaining=remaining*10+*s-'0'; }
  CHECK(remaining>=1 && remaining<=4);
  CHECK((word)_start>=BASE && (word)_start<BASE+0x100000);
  CHECK((word)&data==BASE+0x200128 && data==0x123456789abcdef0UL);
  for(word i=0;i<sizeof(bss);i++)CHECK(bss[i]==0);
  for(word a=BASE+0x200000;a<(word)&data;a++)CHECK(*(volatile unsigned char *)a==0);
  word tail=((word)_image_end+PAGE-1)&~(PAGE-1);
  for(word a=(word)_image_end;a<tail;a++)CHECK(*(volatile unsigned char *)a==0);

  word *aux=initial+initial[0]+2;
  while(*aux)aux++;
  aux++;
  word phdr=0, phnum=0, entry=0, random_addr=0, *random_aux=0;
  int random_entries=0;
  for(;aux[0];aux+=2) {
    if(aux[0]==3)phdr=aux[1];
    if(aux[0]==4)CHECK(aux[1]==56);
    if(aux[0]==5)phnum=aux[1];
    if(aux[0]==9)entry=aux[1];
    if(aux[0]==25){random_addr=aux[1];random_aux=&aux[1];random_entries++;}
  }
  CHECK(phdr>=BASE && phdr<BASE+PAGE && phnum==3 && entry==(word)_start);
  word *load=(void *)(phdr+56);
  CHECK(load[2]+load[5]>=(word)_image_end);
  word guard=(load[2]+load[5]+PAGE-1)&~(PAGE-1);
  word *empty=(void *)(phdr+2*56);
  CHECK((unsigned int)empty[0]==1 && empty[2]==EMPTY && empty[4]==0 && empty[5]==0);
  word limit[2]={0};
  CHECK(call(261,0,3,0,(word)limit,0,0)==0 && limit[0]==128*PAGE && limit[1]==limit[0]);
  word stack_end=guard+PAGE+limit[0];
  CHECK(call(214,0,0,0,0,0,0)==(long)stack_end);
  CHECK(random_entries==1 && random_addr>=guard+PAGE && random_addr<=stack_end-16);
  volatile unsigned char *random=(void *)random_addr;
  unsigned char saved_random[16];
  for(int i=0;i<16;i++)saved_random[i]=random[i]; // Actual user reads of all 16 bytes.
  if(argc==4){
    const char *previous=(void *)initial[4];
    unsigned different=0;
    for(int i=0;i<16;i++){
      unsigned value=0;
      for(int j=0;j<2;j++){
        char c=previous[2*i+j];
        CHECK((c>='0' && c<='9') || (c>='a' && c<='f'));
        value=16*value+(c<='9'?c-'0':c-'a'+10);
      }
      different|=value^saved_random[i];
    }
    CHECK(previous[32]==0 && different); // No requirement that individual bytes be nonzero.
  }

  if (remaining==4) {
    data=71; bss[PAGE]=93;
    long pid=call(220,17,0,0,0,0,0); CHECK(pid>=0);
    if (!pid) {
      CHECK(data==71 && bss[PAGE]==93);
      for(int i=0;i<16;i++)CHECK(random[i]==saved_random[i]);
      random[0]^=1; // The child inherits identical bytes in its independent stack.
      data=19; bss[PAGE]=27; quit(42);
    }
    CHECK(wait_child(pid)==(42<<8) && data==71 && bss[PAGE]==93);
    for(int i=0;i<16;i++)CHECK(random[i]==saved_random[i]);
    inaccessible(PAGE); // The complete low-address hole stays absent.
    inaccessible(BASE+0x100000); // Hole between the two LOAD segments.
    inaccessible(EMPTY); // A zero-size LOAD must not create a page.
    inaccessible(guard); // Allocated supervisor guard stays inaccessible.
    CHECK(call(169,(word)_start,0,0,0,0,0)==-14);
    fault((word)_start,1); // fork retained the text page's RX protection.
  }

  word mapping=call(222,0,4*1024*1024,3,0x22,-1,0);
  CHECK(mapping<(word)-4095);
  *(volatile word *)mapping=0xabc;
  data=29; bss[PAGE]=57;
  long pid=call(172,0,0,0,0,0,0);
  char *badargs[]={bad,0};
  CHECK(call(221,(word)bad,(word)badargs,0,0,0,0)<0);
  CHECK(call(172,0,0,0,0,0,0)==pid && data==29 && bss[PAGE]==57 &&
        *(volatile word *)mapping==0xabc);
  CHECK(initial[0]==argc && *random_aux==random_addr);
  for(int i=0;i<16;i++)CHECK(random[i]==saved_random[i]);
  if (--remaining) {
    char next[]={'0'+remaining,0};
    // Carry the previous value privately across exec; never log random bytes.
    static const char digits[]="0123456789abcdef";
    char previous[33];
    for(int i=0;i<16;i++){
      previous[2*i]=digits[saved_random[i]>>4];
      previous[2*i+1]=digits[saved_random[i]&15];
    }
    previous[32]=0;
    char *args[]={self,bad,next,previous,0};
    call(221,(word)self,(word)args,0,0,0,0);
    CHECK(0);
  }
  // The live anonymous mapping must be reclaimed on both exec and exit.
  quit(42);
}

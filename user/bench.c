#include "syscall_arch.h"
typedef unsigned long word;
struct timespec {word sec,nsec;};
static long call3(word n,word x,word y,word z)
{
  register word a0 asm(UREG("a0"))=x,a1 asm(UREG("a1"))=y,a2 asm(UREG("a2"))=z;
  register word a7 asm(UREG("a7"))=n;
  asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a7):"memory");return a0;
}
static word now(void)
{struct timespec t;if(call3(113,1,(word)&t,0))call3(93,1,0,0);return t.sec*1000000000UL+t.nsec;}
static char output[160];static word used;
static void text(const char *s){while(*s)output[used++]=*s++;}
static void number(word n)
{char reverse[24];int count=0;do{reverse[count++]='0'+n%10;n/=10;}while(n);while(count)output[used++]=reverse[--count];}
int main(void)
{
  enum {BATCHES=100,N=1000};word samples[BATCHES],start=now(),pid=call3(172,0,0,0);
  for(int b=0;b<BATCHES;b++) {
    word t=now();
    for(int i=0;i<N;i++)if(call3(172,0,0,0)!=(long)pid)call3(93,2,0,0);
    samples[b]=now()-t;
  }
  word elapsed=now()-start;
  for(int i=0;i<BATCHES;i++)for(int j=i+1;j<BATCHES;j++)if(samples[j]<samples[i]) {
    word t=samples[j];samples[j]=samples[i];samples[i]=t;
  }
  text("BENCH syscall operations=");number(N*BATCHES);text(" ns=");number(elapsed);
  text(" p95_batch_ns=");number(samples[94]);text("\n");call3(64,1,(word)output,used);
  call3(93,0,0,0);return 0;
}

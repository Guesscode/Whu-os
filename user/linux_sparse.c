#include "kernel/types.h"
#include "kernel/elf.h"
#include "kernel/fcntl.h"
#include "user/user.h"

#define PAGE 4096
#define BASE 0x120000000UL

static void check(int ok, int line)
{
  if (ok) return;
  printf("linux_sparse: FAIL line=%d\n",line);
  exit(1);
}
#define CHECK(x) check(!!(x),__LINE__)

// All mutations affect a private copy. The source ELF and official disks stay intact.
static void fixture(char *path, int variant)
{
  char buf[512];
  int in=open("linux_sparsetest",O_RDONLY);
  int out=open(path,O_CREATE|O_WRONLY|O_TRUNC);
  CHECK(in>=0 && out>=0);
  int n, first=1;
  while((n=read(in,buf,sizeof(buf)))>0) {
    if(first) {
      struct elfhdr elf;
      memmove(&elf,buf,sizeof(elf));
      CHECK(elf.phnum==3 && elf.phoff+3*sizeof(struct proghdr)<=(uint)n);
      struct proghdr ph[3];
      memmove(ph,buf+elf.phoff,sizeof(ph));
      CHECK(ph[0].type==1 && ph[1].type==1 && ph[2].type==0);
      CHECK(ph[0].vaddr==BASE && ph[1].vaddr==BASE+0x200128);
      ph[2]=(struct proghdr){.type=1,.flags=4,.off=0x128,
        .vaddr=BASE+0x800128,.align=PAGE};
      if(variant==0) {
        // All pages are allocated before the invalid executable entry is rejected.
        elf.entry=BASE+0x100000;
        ph[1].memsz=4*1024*1024;
      } else if(variant==1)ph[1].vaddr=BASE+0x128; // Shared page/out of order.
      else if(variant==2)ph[1].off++; // File/virtual offset mismatch.
      else if(variant==3)ph[1].memsz=~(uint64)0; // End overflow.
      else if(variant==4)ph[2].off=~(uint64)0; // Empty segment file boundary.
      else if(variant==5)ph[2].vaddr++; // Empty segment congruence.
      else if(variant==6)ph[1].memsz=4*1024*1024; // Valid ELF for real OOM.
      memmove(buf,&elf,sizeof(elf));
      memmove(buf+elf.phoff,ph,sizeof(ph));
      first=0;
    }
    CHECK(write(out,buf,n)==n);
  }
  CHECK(n==0 && !first);
  CHECK(close(in)==0 && close(out)==0);
}

static void run(char *good, char *bad)
{
  int child=fork(), status=-1;
  CHECK(child>=0);
  if(!child) {
    char *args[]={good,bad,"4",0};
    exec(good,args);
    exit(127);
  }
  CHECK(wait(&status)==child && status==42);
}

// Same allocation/counting method as usertests; prewarm its retained page tables.
static int countfree(void)
{
  uint64 start=(uint64)sbrk(0);
  int pages=0;
  while(sbrk(PAGE)!=SBRK_ERROR)pages++;
  CHECK(sbrk(-((uint64)sbrk(0)-start))!=SBRK_ERROR);
  return pages;
}

static void oom(char *good, char *bad)
{
  int child=fork(), status=-1;
  CHECK(child>=0);
  if(!child) {
    int pages=0;
    while(sbrk(PAGE)!=SBRK_ERROR)pages++;
    CHECK(pages>32 && sbrk(-32*PAGE)!=SBRK_ERROR);
    int pid=getpid();
    volatile int marker=73;
    char *args[]={good,bad,"1",0};
    CHECK(exec(good,args)==-1 && getpid()==pid && marker==73);
    exit(0);
  }
  CHECK(wait(&status)==child && status==0);
}

int main(void)
{
  char dir[]="sparse_tmp0", good[]="/sparse_tmp0/good", bad[]="/sparse_tmp0/bad";
  int slot;
  for(slot=0;slot<10;slot++) {
    dir[10]='0'+slot;
    if(mkdir(dir)==0)break;
  }
  CHECK(slot<10);
  good[11]=bad[11]='0'+slot;
  fixture(good,-1);
  fixture(bad,0);
  run(good,bad);
  countfree();
  int before=countfree(), pid=getpid();
  for(int variant=0;variant<6;variant++) {
    fixture(bad,variant);
    char *args[]={bad,0};
    CHECK(exec(bad,args)==-1 && getpid()==pid);
  }
  fixture(bad,0);
  for(int repeat=0;repeat<8;repeat++)run(good,bad);
  // Confirm the enlarged executable works with memory available, then exhaust
  // memory before entering exec so rejection must exercise allocation rollback.
  fixture(good,6);
  run(good,bad);
  oom(good,bad);
  int after=countfree();
  printf("linux_sparse: free pages before=%d after=%d\n",before,after);
  CHECK(after>=before);
  CHECK(unlink(good)==0 && unlink(bad)==0 && unlink(dir)==0);
  printf("linux_sparse: AT_RANDOM stack/fork/exec PASS\n");
  printf("linux_sparse: PASS\n");
  exit(0);
}

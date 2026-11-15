#include "kernel/types.h"
#include "user/user.h"

#define PAGE 4096
static void check(int ok, int line)
{
  if(ok)return;
  printf("linux_protect: FAIL line=%d\n",line);
  exit(1);
}
#define CHECK(x) check(!!(x),__LINE__)

static void run(char *path, char *mode)
{
  int child=fork(),status=-1;
  CHECK(child>=0);
  if(!child) {
    char *args[]={"/linux_protecttest",path,mode,0};
    exec(args[0],args);
    exit(127);
  }
  CHECK(wait(&status)==child && status==0);
}

// As in usertests, prewarm the counter's retained page tables before comparing.
static int countfree(void)
{
  uint64 start=(uint64)sbrk(0);
  int pages=0;
  while(sbrk(PAGE)!=SBRK_ERROR)pages++;
  CHECK(sbrk(-((uint64)sbrk(0)-start))!=SBRK_ERROR);
  return pages;
}

int main(int argc, char **argv)
{
  CHECK(argc==1 || (argc==2 && (strcmp(argv[1],"io-fail")==0 ||
                              strcmp(argv[1],"mapping")==0)));
  char dir[]="prot_tmp0",path[]="/prot_tmp0/data";
  int slot;
  for(slot=0;slot<10;slot++) {
    dir[8]='0'+slot;
    if(mkdir(dir)==0)break;
  }
  CHECK(slot<10);
  path[9]='0'+slot;
  // mapping exercises shared dual-architecture VM semantics without an NX
  // instruction test; io-fail requires a recorded private fault-injection build.
  if(argc==2)run(path,argv[1]);
  else {
    run(path,"normal");
    countfree();
    int before=countfree();
    for(int i=0;i<4;i++)run(path,"normal");
    int after=countfree();
    printf("linux_protect: free pages before=%d after=%d\n",before,after);
    CHECK(after>=before);
  }
  CHECK(unlink(path)==0 && unlink(dir)==0);
  printf("linux_protect: PASS\n");
  exit(0);
}

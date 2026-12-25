#include "kernel/types.h"
#include "user/user.h"

static void check(int ok,int line)
{if(ok)return;printf("linux_exe: FAIL line=%d\n",line);exit(1);}
#define CHECK(x) check(!!(x),__LINE__)
int main(void)
{
  char dir[]="exe_tmp0",absolute[]="/exe_tmp0";
  int slot;
  for(slot=0;slot<10;slot++){dir[7]='0'+slot;if(mkdir(dir)==0)break;}
  CHECK(slot<10);absolute[8]='0'+slot;
  int child=fork(),status=-1;CHECK(child>=0);
  if(!child){char *args[]={"/linux_exetest",absolute,"normal",0};exec(args[0],args);exit(127);}
  CHECK(wait(&status)==child&&status==0);
  CHECK(unlink(dir)==0);
  printf("linux_exe: PASS\n");exit(0);
}

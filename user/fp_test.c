#include "kernel/types.h"
#include "user/user.h"
extern void fp_seed(uint64);
extern int fp_check(uint64);
int main(int argc,char **argv)
{
  (void)argv;
  if(argc>1)exit(fp_check(0)?1:0);
  int children=4;
  fp_seed(0x123456789abcdef0UL);
  for(int n=0;n<children;n++) {
    int pid=fork();if(pid<0)exit(1);
    if(!pid) {
      if(fp_check(0x123456789abcdef0UL))exit(2);
      uint64 seed=0x1122334455667780UL+n;
      fp_seed(seed);
      for(int i=0;i<20;i++) {
        getpid();pause(1);
        if(fp_check(seed))exit(3);
      }
      char *args[]={"fp_test","exec",0};exec("fp_test",args);exit(4);
    }
  }
  int status;
  for(int n=0;n<children;n++)if(wait(&status)<0 || status)exit(1);
  if(fp_check(0x123456789abcdef0UL))exit(1);
  printf("fp_test: PASS fork syscall preempt exec registers/fcsr\n");
  exit(0);
}

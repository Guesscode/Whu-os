#include "kernel/types.h"
#include "kernel/elf.h"
#include "kernel/fcntl.h"
#include "user/user.h"

static char dir[]="/entry_tmp0";
static char files[4][40];
static void cleanup(void)
{
  for(int i=0;i<4;i++)if(files[i][0])unlink(files[i]);
  if(dir[0])unlink(dir);
}
static void check(int ok,int line)
{
  if(ok)return;
  printf("linux_entry: FAIL line=%d\n",line);
  cleanup();exit(1);
}
#define CHECK(x) check(!!(x),__LINE__)

static void fixture(char *name,int kind)
{
  char buf[512];
  int in=open("/linux_entrytest",O_RDONLY),out=open(name,O_CREATE|O_WRONLY);
  CHECK(in>=0 && out>=0);
  int n,first=1;
  while((n=read(in,buf,sizeof(buf)))>0) {
    if(first) {
      struct elfhdr eh;
      struct proghdr ph[3];
      CHECK(n>=232+13);
      memmove(&eh,buf,sizeof(eh));
      CHECK(eh.phoff==64 && eh.phnum==3);
      memmove(ph,buf+64,sizeof(ph));
      CHECK(ph[0].type==1 && ph[1].type==1 && ph[2].type==0);
      CHECK(strcmp(buf+232,"/entryinterp")==0);
      if(kind<3){eh.elf[3]=0xff;eh.elf[4]=kind;}
      else ph[2]=(struct proghdr){.type=3,.flags=4,.off=232,
        .vaddr=0x10000+232,.filesz=13,.memsz=13,.align=1};
      memmove(buf,&eh,sizeof(eh));
      memmove(buf+64,ph,sizeof(ph));
      first=0;
    }
    CHECK(write(out,buf,n)==n);
  }
  CHECK(!first && n==0);
  CHECK(close(in)==0 && close(out)==0);
}
static void run(char *target,char *mode)
{
  int child=fork(),status=-1;
  CHECK(child>=0);
  if(!child) {
    char *args[]={target,mode,dir,"stamp",0};
    char *env[]={"ENTRY=value",0};
    execve(target,args,env);
    exit(127);
  }
  CHECK(wait(&status)==child);
  if(status!=42)printf("linux_entry: target=%s mode=%s status=%d\n",target,mode,status);
  CHECK(status==42);
}
int main(void)
{
  int slot;
  for(slot=0;slot<10;slot++){dir[10]='0'+slot;if(mkdir(dir)==0)break;}
  if(slot==10){dir[0]=0;CHECK(0);}
  char *names[]={"native","private","interp","bad"};
  for(int i=0;i<4;i++) {
    strcpy(files[i],dir);strcpy(files[i]+strlen(dir),"/");
    strcpy(files[i]+strlen(dir)+1,names[i]);
  }
  for(int i=0;i<3;i++)fixture(files[i],i+1);
  int fd=open(files[3],O_CREATE|O_WRONLY);
  CHECK(fd>=0 && write(fd,"bad",3)==3 && close(fd)==0);
  char *args[]={files[3],0};int pid=getpid();
  CHECK(exec(files[3],args)==-1 && getpid()==pid);
  run("/linux_entrytest","done");
  for(int i=0;i<3;i++)run(files[i],"done");
  char *modes[]={"again","interp","native","private"};
  for(int i=0;i<4;i++)run("/linux_entrytest",modes[i]);
  for(int i=0;i<4;i++){CHECK(unlink(files[i])==0);files[i][0]=0;}
  CHECK(unlink(dir)==0);dir[0]=0;
  printf("linux_entry: PASS static/interpreter/native/private exec registers\n");
  exit(0);
}

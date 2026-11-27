#include "syscall_arch.h"

typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0, $sp\n b ltp_entry\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n lla gp, __global_pointer$\n .option pop\n mv a0, sp\n tail ltp_entry\n");
#endif

static long call(word nr, word a0, word a1, word a2, word a3, word a4)
{
  register word x0 asm(UREG("a0"))=a0, x1 asm(UREG("a1"))=a1;
  register word x2 asm(UREG("a2"))=a2, x3 asm(UREG("a3"))=a3;
  register word x4 asm(UREG("a4"))=a4, x7 asm(UREG("a7"))=nr;
  asm volatile(USER_SYSCALL : "+r"(x0) : "r"(x1),"r"(x2),"r"(x3),"r"(x4),"r"(x7) : "memory");
  return x0;
}
static word len(const char *s) { word n=0; while(s[n]) n++; return n; }
static void print(const char *s) { word n=len(s); while(n) { long r=call(64,1,(word)s,n,0,0); if(r<=0)return; s+=r;n-=r; } }
static int eq(const char *a,const char *b) { while(*a&&*a==*b){a++;b++;} return *a==*b; }
static void __attribute__((noreturn)) finish(int n) { call(94,n,0,0,0,0); for(;;){} }
static long run(char *program,char *const *argv,char **env,char *cwd)
{
  long pid=call(220,17,0,0,0,0);
  if(!pid) { if(call(49,(word)cwd,0,0,0,0)<0)finish(126); call(221,(word)program,(word)argv,(word)env,0,0);finish(127); }
  if(pid<0)return -1;
  int status=-1; long rc; do { rc=call(260,pid,(word)&status,0,0,0); } while(rc==-4);
  return rc==pid ? ((status&127)?128+(status&127):(status>>8)&255) : -1;
}

void __attribute__((noreturn)) ltp_entry(word *stack)
{
  if(stack[0]!=2 || (!eq((char*)stack[2],"musl")&&!eq((char*)stack[2],"glibc"))) finish(2);
  int musl=eq((char*)stack[2],"musl");
  char *libc=musl?"musl":"glibc", *dir=musl?"/musl":"/glibc";
  char *busybox=musl?"/musl/busybox":"/glibc/busybox";
  char *path=musl?"PATH=/musl/ltp/testcases/bin:/musl/bin:/musl":"PATH=/glibc/ltp/testcases/bin:/glibc/bin:/glibc";
  char *env[]={path,"LD_LIBRARY_PATH=/musl/lib:/glibc/lib","LC_ALL=C","TERM=vt100",0};
  char *argv[]={"busybox","sh","-c",
    "echo '#### OS COMP TEST GROUP START ltp-'\"$0\"' ####'; "
    "for file in ltp/testcases/bin/*; do if [ -f \"$file\" ]; then "
    "name=${file##*/}; echo RUN LTP CASE $name; \"$file\"; ret=$?; "
    "echo FAIL LTP CASE $name : $ret; fi; done; "
    "echo '#### OS COMP TEST GROUP END ltp-'\"$0\"' ####'", "ltp", 0, 0};
  argv[4]=libc;
  // LTP creates private files under /tmp and uses /dev/shm for IPC.
  call(34,-100,(word)"/tmp",01777,0,0);
  call(34,-100,(word)"/dev/shm",01777,0,0);
  if(musl) {
#if defined(__loongarch__)
    call(34,-100,(word)"/lib64",0755,0,0);
    call(36,(word)"/musl/lib/libc.so",-100,(word)"/lib64/ld-musl-loongarch-lp64d.so.1",0,0);
#else
    call(34,-100,(word)"/lib",0755,0,0);
    call(36,(word)"/musl/lib/libc.so",-100,(word)"/lib/ld-musl-riscv64-sf.so.1",0,0);
    call(36,(word)"/musl/lib/libc.so",-100,(word)"/lib/ld-musl-riscv64.so.1",0,0);
#endif
  }
  long mounted=call(40,(word)"/dev/vda3",(word)"/tmp",(word)"ext4",0,0);
  if(mounted<0) { print("linux-ltp: ext4 /tmp mount failed\n"); finish(2); }
  print("linux-ltp: start ");print(libc);print(" full-suite\n");
  long status=run(busybox,argv,env,dir);
  long unmounted=call(39,(word)"/tmp",0,0,0,0);
  if(unmounted<0) { print("linux-ltp: /tmp unmount failed\n"); finish(2); }
  print("linux-ltp: ");print(libc);print(" exit=");
  if(status==0)print("0\n"); else if(status==1)print("1\n"); else print("failed\n");
  finish(status==0?0:1);
}

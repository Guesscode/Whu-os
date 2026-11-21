// Preflight failure tests; never replace or execute a modified official script.
#include "syscall_arch.h"
typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b entry\n");
#define ALIAS_DIR "/lib64"
#define ALIAS_PATH "/lib64/ld-musl-loongarch-lp64d.so.1"
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail entry\n");
#define ALIAS_DIR "/lib"
#define ALIAS_PATH "/lib/ld-musl-riscv64-sf.so.1"
#endif
static long call(word n,word x,word y,word z,word w,word v)
{
 register word a0 asm(UREG("a0"))=x,a1 asm(UREG("a1"))=y,a2 asm(UREG("a2"))=z;
 register word a3 asm(UREG("a3"))=w,a4 asm(UREG("a4"))=v,a5 asm(UREG("a5"))=0,a7 asm(UREG("a7"))=n;
 asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7):"memory");return a0;
}
static void print(const char*s){word n=0;while(s[n])n++;call(64,1,(word)s,n,0,0);}
static void __attribute__((noreturn)) quit(int n){call(94,n,0,0,0,0);for(;;){}}
static void check(int ok,int line)
{
 if(ok)return;
 char r[16];int n=0;do{r[n++]='0'+line%10;line/=10;}while(line);
 print("linux_iozonecheck: FAIL line=");while(n)call(64,1,(word)&r[--n],1,0,0);print("\n");quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)
static int equal(const char*a,const char*b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static void closefd(long fd){CHECK(call(57,fd,0,0,0,0)==0);}
static void remove(const char *p,int dir){CHECK(call(35,-100,(word)p,dir?0x200:0,0,0)==0);}
static void create(const char *p)
{
 long fd=call(56,-100,(word)p,0xc1,0600,0);CHECK(fd>=0);
 CHECK(call(64,fd,(word)"kept",4,0,0)==4&&call(82,fd,0,0,0,0)==0);closefd(fd);
}
static void preserved(const char *p)
{char b[4];long fd=call(56,-100,(word)p,0,0,0);CHECK(fd>=0&&call(63,fd,(word)b,4,0,0)==4);closefd(fd);CHECK(b[0]=='k'&&b[1]=='e'&&b[2]=='p'&&b[3]=='t');}
static void missing(const char *p)
{long fd=call(56,-100,(word)p,0x20000,0,0);CHECK(fd==-2);}
static void run(const char *libc)
{
 long pid=call(220,17,0,0,0,0);CHECK(pid>=0);
 if(!pid){char*argv[]={"linux_iozone",(char*)libc,0},*env[]={0};call(221,(word)"/linux_iozone",(word)argv,(word)env,0,0);quit(127);}
 int raw=-1;CHECK(call(260,pid,(word)&raw,0,0,0)==pid&&raw==256);
}
static void mount(void)
{CHECK(call(40,(word)"/dev/vda3",(word)"/io-check",(word)"ext4",0,0)==0);}
static void unmount(void){CHECK(call(39,(word)"/io-check",0,0,0,0)==0);}
void entry(word *stack)
{
 CHECK(stack[0]==1);
 CHECK(call(34,-100,(word)"/iozone-stage",0755,0,0)==0);create("/iozone-stage/borrowed");
 run("glibc");preserved("/iozone-stage/borrowed");remove("/iozone-stage/borrowed",0);remove("/iozone-stage",1);
 print("linux_iozonecheck: borrowed staging preserved PASS\n");
 CHECK(call(34,-100,(word)"/io-check",0755,0,0)==0);mount();create("/io-check/borrowed");unmount();
 run("glibc");missing("/iozone-stage");mount();preserved("/io-check/borrowed");remove("/io-check/borrowed",0);unmount();
 print("linux_iozonecheck: nonempty volume preserved PASS\n");
 long made=call(34,-100,(word)ALIAS_DIR,0755,0,0);CHECK(made==0||made==-17);
 CHECK(call(36,(word)"/not-the-runtime",-100,(word)ALIAS_PATH,0,0)==0);
 run("musl");char link[128];long n=call(78,-100,(word)ALIAS_PATH,(word)link,sizeof(link)-1,0);CHECK(n>0);link[n]=0;CHECK(equal(link,"/not-the-runtime"));
 missing("/iozone-stage");mount();missing("/io-check/iozone");missing("/io-check/lib");unmount();
 remove(ALIAS_PATH,0);if(!made)remove(ALIAS_DIR,1);remove("/io-check",1);
 print("linux_iozonecheck: wrong borrowed alias/p3 rollback preserved PASS\n");
 print("linux_iozonecheck: PASS\n");quit(0);
}

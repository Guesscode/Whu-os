#include "syscall_arch.h"
typedef unsigned long word;
#define PAGE 4096UL
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b entry\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail entry\n");
#endif
static long call(word n,word a,word b,word c,word d,word e,word f)
{
 register word a0 asm(UREG("a0"))=a,a1 asm(UREG("a1"))=b,a2 asm(UREG("a2"))=c;
 register word a3 asm(UREG("a3"))=d,a4 asm(UREG("a4"))=e,a5 asm(UREG("a5"))=f;
 register word a7 asm(UREG("a7"))=n;
 asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7):"memory");return a0;
}
static void print(const char *s){word n=0;while(s[n])n++;call(64,1,(word)s,n,0,0,0);}
static void __attribute__((noreturn)) quit(int status){call(94,status,0,0,0,0,0);for(;;){}}
static void check(int ok,int line)
{
 if(ok)return;
 char b[16];int n=0;do{b[n++]='0'+line%10;line/=10;}while(line);
 print("linux_shmtest: FAIL line=");while(n)call(64,1,(word)&b[--n],1,0,0,0);print("\n");quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)
static int equal(const char*a,const char*b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static int valid(word p){return p<(word)-4095;}
static long get(word bytes){return call(194,0,bytes,01000|0666,0,0,0);}
static word attach(int id,int flags){return call(196,id,0,flags,0,0,0);}
static long detach(word p){return call(197,p,0,0,0,0,0);}
static long rmid(int id){return call(195,id,0,0,0,0,0);}
static long fork(void){return call(220,17,0,0,0,0,0);}
static void waitzero(int pid){int status=-1;CHECK(call(260,pid,(word)&status,0,0,0,0)==pid&&status==0);}
static void closefd(int fd){CHECK(call(57,fd,0,0,0,0,0)==0);}
static void errors(void)
{
 CHECK(get(0)==-22 && get(32UL*1024*1024+1)==-22);
 int keyed=call(194,1,PAGE,01000|0666,0,0,0);
 CHECK(keyed>0 && call(194,1,PAGE,0,0,0,0)==keyed && rmid(keyed)==0);
 CHECK(call(194,0,PAGE,0x80000000,0,0,0)==-22);
 CHECK(attach(-1,0)==(word)-22 && rmid(-1)==-22);
 CHECK(detach(0)==-22 && detach(PAGE)==-22 && detach(PAGE+1)==-22);
 int id=get(PAGE);CHECK(id>0);
 CHECK(call(195,id,2,0,0,0,0)==-14);
 CHECK(call(196,id,PAGE,0,0,0,0)==-22);
 CHECK(attach(id,040000)==(word)-22);
 CHECK(rmid(id)==0 && rmid(id)==-22 && attach(id,0)==(word)-22);
 print("linux_shmtest: errors PASS\n");
}

struct status64 {
  int key;
  unsigned uid, gid, creator_uid, creator_gid, mode;
  unsigned padding[2];
  word perm_unused[2], size, atime, dtime, ctime;
  int cpid, lpid;
  word nattch, unused[2];
};
_Static_assert(sizeof(struct status64) == 112, "Linux LP64 shmid_ds size");

static long
status(int id, int command, struct status64 *out)
{
  return call(195, id, command, (word)out, 0, 0, 0);
}

static void
metadata(void)
{
  int id = get(3*PAGE), self = call(172,0,0,0,0,0,0);
  struct status64 ds, other;
  CHECK(id > 0 && status(id, 2, &ds) == 0);
  CHECK(ds.cpid == self && !ds.lpid && ds.size == 3*PAGE && ds.ctime && !ds.nattch && !ds.atime && !ds.dtime);
  struct { int used, padding; word total, resident, swapped, attempts, successes; } info;
  long highest = call(195, id, 14, (word)&info, 0, 0, 0);
  CHECK(highest >= 0 && info.used >= 1 && info.total >= 3 && info.resident == info.total && !info.swapped);
  int slot = 0;
  while (slot <= highest && status(slot, 13, &other) != id) slot++;
  CHECK(slot <= highest && other.size == ds.size && other.nattch == ds.nattch);
  ds.mode = 0600;
  CHECK(status(id, 1, &ds) == 0 && status(id, 2, &ds) == 0 && ds.mode == 0600);
  CHECK(status(id, 11, 0) == 0 && status(id, 2, &ds) == 0 && (ds.mode & 02000));
  CHECK(status(id, 12, 0) == 0 && status(id, 2, &ds) == 0 && !(ds.mode & 02000));
  word p = attach(id, 0);
  CHECK(valid(p) && status(id, 2, &ds) == 0 && ds.nattch == 1 && ds.lpid == self && ds.atime);
  CHECK(rmid(id) == 0 && status(id, 2, &ds) == 0 && (ds.mode & 01000));
  CHECK(call(226, p+PAGE, PAGE, 1, 0, 0, 0) == 0);
  CHECK(status(id, 2, &ds) == 0 && ds.nattch == 3 && !ds.dtime);
  int child = fork();CHECK(child >= 0);
  if (!child) {
    CHECK(status(id, 2, &ds) == 0 && ds.nattch == 6);
    quit(0);
  }
  waitzero(child);
  CHECK(status(id, 2, &ds) == 0 && ds.nattch == 3 && ds.dtime);
  CHECK(call(215, p+PAGE, PAGE, 0, 0, 0, 0) == 0);
  CHECK(status(id, 2, &ds) == 0 && ds.nattch == 2 && detach(p) == 0);
  CHECK(status(id, 2, &ds) == -22);
  print("linux_shmtest: PASS SysV modes, timestamps and committed VMA counts\n");
}
static void sharing(void)
{
 int id=get(3*PAGE+11);CHECK(id>0);
 word p=attach(id,0),q=attach(id,0);CHECK(valid(p)&&valid(q)&&p!=q);
 volatile unsigned char *a=(void*)p,*b=(void*)q;
 for(word i=0;i<4*PAGE;i++)CHECK(a[i]==0&&b[i]==0);
 a[0]=71;CHECK(b[0]==71);
 int up[2],down[2];CHECK(call(59,(word)up,0,0,0,0,0)==0&&call(59,(word)down,0,0,0,0,0)==0);
 int child=fork();CHECK(child>=0);
 if(!child){
  CHECK(a[0]==71);b[PAGE+7]=88;
  CHECK(call(64,up[1],(word)"g",1,0,0,0)==1);
  char c;CHECK(call(63,down[0],(word)&c,1,0,0,0)==1&&a[2*PAGE+9]==99);
  CHECK(detach(p)==0 && b[PAGE+7]==88 && detach(q)==0);quit(0);
 }
 char c;CHECK(call(63,up[0],(word)&c,1,0,0,0)==1 && a[PAGE+7]==88);
 a[2*PAGE+9]=99;CHECK(call(64,down[1],(word)"g",1,0,0,0)==1);waitzero(child);
 closefd(up[0]);closefd(up[1]);closefd(down[0]);closefd(down[1]);
 CHECK(rmid(id)==0);word ro=attach(id,010000);CHECK(valid(ro)&&*(volatile char*)ro==71);
 CHECK(call(226,ro,PAGE,3,0,0,0)==-13 && detach(ro)==0);
 CHECK(call(226,p+PAGE,PAGE,1,0,0,0)==0);
 CHECK(call(222,p+PAGE,PAGE,3,0x32,-1,0)==(long)(p+PAGE));
 *(volatile char*)(p+PAGE)=42;CHECK(b[PAGE]==0);
 CHECK(call(215,p,PAGE,0,0,0,0)==0);
 CHECK(detach(p)==0 && *(volatile char*)(p+PAGE)==42 && b[PAGE+7]==88);
 CHECK(call(215,p+PAGE,PAGE,0,0,0,0)==0 && detach(q)==0);
 CHECK(attach(id,0)==(word)-22);
 print("linux_shmtest: fork/aliases/RMID/split/FIXED PASS\n");
}
static char *decimal(char *p,int id)
{
 char reverse[16];int n=0;do{reverse[n++]='0'+id%10;id/=10;}while(id);
 while(n)*p++=reverse[--n];
 *p=0;return p;
}
static void execution(void)
{
 int id=get(PAGE);CHECK(id>0);word p=attach(id,0);CHECK(valid(p));
 *(volatile char*)p=33;CHECK(rmid(id)==0);
 char *badargv[]={"missing",0},*env[]={0};
 CHECK(call(221,(word)"/shm_no_such_program",(word)badargv,(word)env,0,0,0)==-2);
 CHECK(*(volatile char*)p==33);
 int child=fork();CHECK(child>=0);
 if(!child){char number[16];decimal(number,id);char *argv[]={"linux_shmtest","after-exec",number,0};call(221,(word)"/linux_shmtest",(word)argv,(word)env,0,0,0);quit(127);}
 waitzero(child);CHECK(*(volatile char*)p==44 && detach(p)==0 && attach(id,0)==(word)-22);
 print("linux_shmtest: exec/exit/last reference PASS\n");
}
static word shared_map(word addr,word size,word prot)
{
 return call(222,addr,size,prot,0x21|(addr?0x10:0),123456,0);
}
static void anonymous_mapping(void)
{
 word p=shared_map(0,3*PAGE,0);CHECK(valid(p));
 volatile unsigned char *bytes=(void*)p;
 CHECK(call(226,p,3*PAGE,3,0,0,0)==0);
 CHECK(bytes[0]==0 && bytes[PAGE]==0 && bytes[2*PAGE]==0);
 bytes[0]=11;bytes[PAGE]=22;
 CHECK(detach(p)==-22 && detach(p+PAGE)==-22);
 CHECK(call(222,p,3*PAGE,3,0x31,-1,PAGE)==-22 && bytes[0]==11);
 int child=fork();CHECK(child>=0);
 if(!child){
  CHECK(bytes[0]==11 && bytes[PAGE]==22);
  bytes[0]=44;bytes[2*PAGE]=55;
  CHECK(shared_map(p+PAGE,PAGE,3)==p+PAGE && bytes[PAGE]==0);
  bytes[PAGE]=66;
  CHECK(call(215,p,PAGE,0,0,0,0)==0 && bytes[2*PAGE]==55);
  quit(0);
 }
 waitzero(child);
 CHECK(bytes[0]==44 && bytes[PAGE]==22 && bytes[2*PAGE]==55);
 CHECK(call(215,p+PAGE,PAGE,0,0,0,0)==0);
 CHECK(bytes[0]==44 && bytes[2*PAGE]==55);
 CHECK(call(215,p,3*PAGE,0,0,0,0)==0);
 print("linux_shmtest: shared anonymous protection/fork/split/FIXED PASS\n");
}
static void capacity(void)
{
 int ids[64];
 for(int i=0;i<64;i++){ids[i]=get(1);CHECK(ids[i]>0);}
 CHECK(get(1)==-28);
 word anon=shared_map(0,PAGE,3);
 CHECK(valid(anon) && *(volatile unsigned char *)anon==0);
 CHECK(call(215,anon,PAGE,0,0,0,0)==0);
 for(int i=0;i<64;i++)CHECK(rmid(ids[i])==0);
 for(int i=0;i<80;i++){int id=get(PAGE);CHECK(id>0);word p=attach(id,0);CHECK(valid(p)&&*(volatile int*)p==0);*(volatile int*)p=100+i;CHECK(rmid(id)==0 && detach(p)==0 && attach(id,0)==(word)-22);}
 print("linux_shmtest: capacity/reuse/zero PASS\n");
}
struct vm_view {word bytes,rss;};
static struct vm_view view(void)
{
 char text[512];long fd=call(56,-100,(word)"/proc/self/stat",0,0,0,0);CHECK(fd>=0);
 long n=call(63,fd,(word)text,sizeof(text)-1,0,0,0);CHECK(n>0);text[n]=0;closefd(fd);
 char *q=0;for(char*p=text;*p;p++)if(*p==')')q=p;
 CHECK(q && q[1]==' ' && q[2] && q[3]==' ');q+=3;
 struct vm_view v={0};
 for(int field=4;field<=24;field++){
  while(*q==' ')q++;
  if(*q=='-')q++;
  CHECK(*q>='0'&&*q<='9');word value=0;while(*q>='0'&&*q<='9')value=value*10+*q++-'0';
  if(field==23)v.bytes=value;
  if(field==24)v.rss=value;
 }
 return v;
}
static void accounting(void)
{
 struct vm_view before=view();int id=get(2*PAGE);CHECK(id>0);
 word a=attach(id,0);CHECK(valid(a));struct vm_view one=view();
 CHECK(one.bytes==before.bytes+2*PAGE && one.rss==before.rss+2);
 word b=attach(id,010000);CHECK(valid(b));struct vm_view two=view();
 CHECK(two.bytes==one.bytes+2*PAGE && two.rss==one.rss+2);
 CHECK(detach(a)==0 && rmid(id)==0 && detach(b)==0);
 struct vm_view after=view();CHECK(after.bytes==before.bytes && after.rss==before.rss);
 print("linux_shmtest: published VM/RSS/aliases/detach PASS\n");
}
static word freepages(void)
{
 char text[512];long fd=call(56,-100,(word)"/proc/meminfo",0,0,0,0);CHECK(fd>=0);
 long n=call(63,fd,(word)text,sizeof(text)-1,0,0,0);CHECK(n>0);text[n]=0;closefd(fd);
 for(char*p=text;*p;p++)if((p==text || p[-1]=='\n') &&
    p[0]=='M'&&p[1]=='e'&&p[2]=='m'&&p[3]=='F'&&p[4]=='r'&&p[5]=='e'&&p[6]=='e'&&p[7]==':'){
  p+=8;while(*p==' ')p++;word kib=0;while(*p>='0'&&*p<='9')kib=kib*10+*p++-'0';return kib/4;
 }
 CHECK(0);return 0;
}
static void exhaustion(void)
{
 // Separate 128MiB guest: consume real pages, including partial-allocation
 // rollback. No allocator hooks or changes to the normal allocation policy.
 word anon=shared_map(0,PAGE,3);CHECK(valid(anon));
 *(volatile unsigned char *)anon=77;
 int ids[64],count=0;word before=freepages();
 for(word size=4UL*1024*1024;size>=PAGE;size/=2){
  long id;
  while((id=get(size))>0){CHECK(count<63);ids[count++]=id;}
  CHECK(id==-12);
 }
 CHECK(count>0 && get(PAGE)==-12);
 CHECK(shared_map(anon,2*PAGE,3)==(word)-12 && *(volatile unsigned char *)anon==77);
 CHECK(attach(ids[0],0)==(word)-12); // Failed attach must not publish a VMA/pin.
 CHECK(fork()==-12);
 for(int i=0;i<count;i++)CHECK(rmid(ids[i])==0);
 CHECK(freepages()==before);
 CHECK(call(215,anon,PAGE,0,0,0,0)==0);
 int id=get(PAGE);CHECK(id>0);word p=attach(id,0);CHECK(valid(p)&&*(volatile int*)p==0);
 CHECK(rmid(id)==0 && detach(p)==0);
 print("linux_shmtest: OOM get/attach/fork rollback/recovery PASS\n");
}
void entry(word *s)
{
 if(s[0]==2 && equal((char*)s[2],"oom")){exhaustion();print("linux_shmtest: PASS\n");quit(0);}
 if(s[0]==2 && equal((char*)s[2],"stat")){metadata();quit(0);}
 if(s[0]==3 && equal((char*)s[2],"after-exec")){
  int id=0;for(char*p=(char*)s[3];*p;p++){CHECK(*p>='0'&&*p<='9');id=id*10+*p-'0';}
  word p=attach(id,0);CHECK(valid(p)&&*(volatile char*)p==33);*(volatile char*)p=44;CHECK(detach(p)==0);quit(0);
 }
 errors();metadata();sharing();anonymous_mapping();execution();capacity();accounting();print("linux_shmtest: PASS\n");quit(0);
}

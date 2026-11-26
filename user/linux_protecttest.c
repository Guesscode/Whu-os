#include "syscall_arch.h"
typedef unsigned long word;
#define PAGE 4096UL
#define DOWN(a) ((a)&~(PAGE-1))
#if defined(__loongarch__)
#define TOP ((1UL<<46)-2*PAGE)
__asm__(".global _start\n_start:\n move $a0, $sp\n b protect_entry\n"
        ".pushsection .rodata.protect,\"a\"\n.balign 4\n"
        ".global code42,code43,code_end\ncode42:\n"
        "addi.w $a0,$zero,42\njirl $zero,$ra,0\ncode43:\n"
        "addi.w $a0,$zero,43\njirl $zero,$ra,0\ncode_end:\n.popsection\n");
#else
#define TOP ((1UL<<38)-2*PAGE)
__asm__(".global _start\n_start:\n mv a0, sp\n tail protect_entry\n"
        ".pushsection .rodata.protect,\"a\"\n.balign 4\n.option push\n.option norvc\n"
        ".global code42,code43,code_end\ncode42:\n"
        "addi a0,zero,42\njalr zero,0(ra)\ncode43:\n"
        "addi a0,zero,43\njalr zero,0(ra)\ncode_end:\n.option pop\n.popsection\n");
#endif
extern unsigned char code42[],code43[],code_end[],_start[];
static volatile unsigned char elf_page[PAGE] __attribute__((aligned(PAGE)));
static unsigned char buffer[3*PAGE];

static long call(word nr,word x0,word x1,word x2,word x3,word x4,word x5)
{
  register word a0 asm(UREG("a0"))=x0,a1 asm(UREG("a1"))=x1;
  register word a2 asm(UREG("a2"))=x2,a3 asm(UREG("a3"))=x3;
  register word a4 asm(UREG("a4"))=x4,a5 asm(UREG("a5"))=x5;
  register word a7 asm(UREG("a7"))=nr;
  asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7):"memory");
  return a0;
}
static void __attribute__((noreturn)) quit(int n)
{ call(94,n,0,0,0,0,0);for(;;){} }
static void message(const char *s)
{ word n=0;while(s[n])n++;call(64,1,(word)s,n,0,0,0); }
static void check(int ok,int line)
{
  if(ok)return;
  char digits[16];int n=0;
  do{digits[n++]='0'+line%10;line/=10;}while(line);
  message("linux_protecttest: FAIL line=");
  while(n)call(64,1,(word)&digits[--n],1,0,0,0);
  message("\n");quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)
static int equal(const char *a,const char *b)
{ while(*a && *a==*b){a++;b++;}return *a==*b; }
static int valid(word a){return a<(word)-4095;}
static long protect(word a,word n,word prot){return call(226,a,n,prot,0,0,0);}
static word anon(word n,word prot){return call(222,0,n,prot,0x22,-1,0);}
static long unmap(word a,word n){return call(215,a,n,0,0,0,0);}
static long clone(void){return call(220,17,0,0,0,0,0);}
static void yield(void){CHECK(call(124,0,0,0,0,0,0)==0);}
static int wait_child(long pid)
{int status=-1;CHECK(call(260,pid,(word)&status,0,0,0,0)==pid);return status;}
static long open_file(const char *p,int flags){return call(56,-100,(word)p,flags,0666,0,0);}
static void close_file(long fd){CHECK(call(57,fd,0,0,0,0,0)==0);}
static word file_map(long fd,word n,word prot,word flags)
{return call(222,0,n,prot,flags,fd,0);}
static void store(word a,unsigned char value){*(volatile unsigned char *)a=value;}
static unsigned char load(word a){return *(volatile unsigned char *)a;}

static void fault(word address,int execute)
{
  long pid=clone();CHECK(pid>=0);
  if(!pid){if(execute)((long(*)(void))address)();else store(address,7);quit(0);}
  CHECK(wait_child(pid)==11); // SIGSEGV, not an ordinary assertion failure.
}

static void memory_tests(void)
{
  word a=anon(3*PAGE,3);CHECK(valid(a));
  CHECK(protect(a+1,PAGE,1)==-22 && protect(a,~0UL,1)==-22);
  CHECK(protect(a,PAGE,8)==-22);
  CHECK(protect(a,PAGE,2)==-95 && protect(a,PAGE,4)==-95 && protect(a,PAGE,6)==-95);
  CHECK(protect(0,0,1)==0 && protect(1,0,1)==-22 && protect(a,0,0)==0);
  CHECK(protect(TOP,0,1)==-22 && protect(TOP-PAGE,2*PAGE,1)==-22);
  CHECK(protect(0,PAGE,1)==-12);
  store(a,11);store(a+PAGE,22);store(a+2*PAGE,33);
  CHECK(protect(a+PAGE,1,1)==0); // Length rounds to a full page; neighbours remain RW.
  CHECK(call(169,a+PAGE,0,0,0,0,0)==-14);fault(a+PAGE,0);
  store(a,44);store(a+2*PAGE,55);CHECK(load(a+PAGE)==22);
  long pid=clone();CHECK(pid>=0);
  if(!pid){CHECK(protect(a,PAGE,1)==0);store(a,99);quit(0);}
  CHECK(wait_child(pid)==11);store(a,66); // Child permissions are independent.
  CHECK(protect(a+PAGE,PAGE,3)==0);
  message("linux_protecttest: migration loop begin\n");
  for(int i=0;i<32;i++){
    CHECK(protect(a,PAGE,1)==0);yield();CHECK(load(a)==66);
    CHECK(call(169,a,0,0,0,0,0)==-14);
    CHECK(protect(a,PAGE,3)==0);yield();store(a,66);
  }
  for(int i=0;i<4;i++){
    pid=clone();CHECK(pid>=0);
    if(!pid){
      store(a,67);CHECK(protect(a,PAGE,1)==0);
      for(int j=0;j<32;j++)yield();
      store(a,68);quit(0); // The same mm must lose its cached write permission.
    }
    CHECK(wait_child(pid)==11 && load(a)==66);
  }
  message("linux_protecttest: migration loop end\n");
  CHECK(unmap(a+PAGE,PAGE)==0 && protect(a,3*PAGE,1)==-12);
  store(a,77);store(a+2*PAGE,88);CHECK(unmap(a,3*PAGE)==0);
  word elf=(word)elf_page;
  store(elf,9);CHECK(protect(elf,PAGE,1)==0);yield();fault(elf,0);
  char *missing[]={"/linux_protecttest/absent",0};
  CHECK(call(221,(word)missing[0],(word)missing,0,0,0,0)<0);
  CHECK(call(169,elf,0,0,0,0,0)==-14 && load(elf)==9);
  CHECK(protect(elf,PAGE,3)==0);store(elf,10);
  CHECK(protect(DOWN((word)_start),PAGE,5)==0);
  word heap=call(214,0,0,0,0,0,0);
  CHECK(call(214,heap+PAGE,0,0,0,0,0)==(long)(heap+PAGE));
  store(heap,8);CHECK(protect(heap,PAGE,1)==0);fault(heap,0);
  CHECK(protect(heap,PAGE,3)==0);store(heap,9);
  CHECK(call(214,heap,0,0,0,0,0)==(long)heap);
  word limit[2]={0};
  CHECK(call(261,0,3,0,(word)limit,0,0)==0 && limit[0]==128*PAGE && limit[1]==limit[0]);
  word stack=heap-limit[0],guard=stack-PAGE;
  CHECK(protect(stack,PAGE,1)==0 && call(169,stack,0,0,0,0,0)==-14);
  CHECK(protect(stack,PAGE,3)==0 && protect(guard,PAGE,3)==-12);
  message("linux_protecttest: memory/atomicity PASS\n");
}

static void execution_tests(void)
{
  word a=anon(PAGE,3),n=(word)(code43-code42);CHECK(valid(a) && n>0 && n<PAGE);
  CHECK((word)(code_end-code43)==n);
  for(word i=0;i<n;i++)store(a+i,code42[i]);
  fault(a,1);CHECK(protect(a,PAGE,5)==0);yield();
  CHECK(((long(*)(void))a)()==42);fault(a,0);
  CHECK(protect(a,PAGE,3)==0);yield();fault(a,1);
  for(word i=0;i<n;i++)store(a+i,code43[i]);
  CHECK(protect(a,PAGE,7)==0);yield();
  store(a+PAGE-1,1);CHECK(((long(*)(void))a)()==43);
  CHECK(protect(a,PAGE,1)==0);fault(a,1);CHECK(unmap(a,PAGE)==0);
  message("linux_protecttest: execute/icache PASS\n");
}

static void capacity_tests(void)
{
  word maps[8192];
  for(int i=0;i<8192;i++){maps[i]=anon(i?PAGE:3*PAGE,(i&1)?1:3);CHECK(valid(maps[i]));}
  word a=maps[0];
  CHECK(protect(a+PAGE,PAGE,1)==-12);
  CHECK(unmap(maps[8191],PAGE)==0 && protect(a+PAGE,PAGE,1)==-12);
  store(a,1);store(a+PAGE,2);store(a+2*PAGE,3);
  CHECK(unmap(maps[8190],PAGE)==0 && protect(a+PAGE,PAGE,1)==0);
  fault(a+PAGE,0);store(a,4);store(a+2*PAGE,5);
  CHECK(load(a+PAGE)==2 && unmap(a,3*PAGE)==0);
  for(int i=1;i<8190;i++)CHECK(unmap(maps[i],PAGE)==0);
  a=anon(3*PAGE,3);CHECK(valid(a) && unmap(a,3*PAGE)==0);
  message("linux_protecttest: VMA capacity/recovery PASS\n");
}

static void create_file(const char *path)
{
  for(word i=0;i<sizeof(buffer);i++)buffer[i]='a'+i/PAGE;
  long fd=open_file(path,0x242);CHECK(fd>=0);
  CHECK(call(64,fd,(word)buffer,sizeof(buffer),0,0,0)==sizeof(buffer));close_file(fd);
}
static void read_file(const char *path,char a,char b,char c)
{
  long fd=open_file(path,0);CHECK(fd>=0);
  CHECK(call(63,fd,(word)buffer,sizeof(buffer),0,0,0)==sizeof(buffer));close_file(fd);
  CHECK(buffer[0]==a && buffer[PAGE]==b && buffer[2*PAGE]==c);
}
static void truncate_file(const char *path)
{long fd=open_file(path,0x202);CHECK(fd>=0);close_file(fd);}

static void io_failure_test(const char *path)
{
  // A separate private kernel snapshot injects one flush failure, never a fake PASS.
  create_file(path);long fd=open_file(path,2);CHECK(fd>=0);
  word a=file_map(fd,3*PAGE,3,1);CHECK(valid(a));close_file(fd);
  store(a+PAGE,'x');CHECK(protect(a+PAGE,PAGE,1)==-5);
  store(a,'I');store(a+PAGE,'O');store(a+2*PAGE,'F');
  CHECK(open_file(path,0x202)==-16 && protect(a+PAGE,PAGE,1)==0);
  fault(a+PAGE,0);CHECK(unmap(a,3*PAGE)==0);
  read_file(path,'I','O','F');truncate_file(path);
  message("linux_protecttest: injected EIO rollback PASS\n");
}

static void file_tests(const char *self,const char *path)
{
  create_file(path);long fd=open_file(path,2);CHECK(fd>=0);
  word a=file_map(fd,3*PAGE,3,1),peer=file_map(fd,3*PAGE,3,1);
  CHECK(valid(a) && valid(peer));close_file(fd);
  store(a,'x');store(a+PAGE,'y');store(a+2*PAGE,'z');
  CHECK(protect(a+PAGE,PAGE,1)==0 && protect(a,PAGE,1)==0 && protect(a+2*PAGE,PAGE,1)==0);
  fault(a+PAGE,0);store(peer,'q');CHECK(load(a)=='q');
  CHECK(protect(peer,3*PAGE,1)==0 && open_file(path,0x202)==-16);
  CHECK(unmap(a,3*PAGE)==0 && unmap(peer,3*PAGE)==0);
  read_file(path,'q','y','z'); // All cache references are gone: this must read disk.

  fd=open_file(path,0);CHECK(fd>=0);
  a=file_map(fd,3*PAGE,1,1);word priv=file_map(fd,3*PAGE,1,2);
  CHECK(valid(a) && valid(priv));close_file(fd);
  CHECK(protect(a+PAGE,PAGE,3)==-13);fault(a+PAGE,0);
  CHECK(protect(priv+PAGE,PAGE,3)==0);store(priv+PAGE,'P');CHECK(load(a+PAGE)=='y');
  CHECK(unmap(a,3*PAGE)==0 && unmap(priv,3*PAGE)==0);
  a=anon(PAGE,1);fd=open_file(path,0);CHECK(valid(a) && fd>=0);
  peer=file_map(fd,PAGE,1,1);CHECK(peer==a+PAGE);close_file(fd);
  CHECK(protect(a,2*PAGE,3)==-13);fault(a,0);fault(peer,0);
  CHECK(unmap(a,2*PAGE)==0);

  long pid=clone();CHECK(pid>=0);
  if(!pid){
    fd=open_file(path,2);CHECK(fd>=0);a=file_map(fd,3*PAGE,3,1);CHECK(valid(a));close_file(fd);
    store(a,'L');CHECK(protect(a+PAGE,PAGE,1)==0);
    char *args[]={(char *)self,(char *)path,"after-exec",0};
    call(221,(word)self,(word)args,0,0,0,0);quit(2);
  }
  CHECK(wait_child(pid)==0);
  create_file(path);pid=clone();CHECK(pid>=0);
  if(!pid){
    fd=open_file(path,2);CHECK(fd>=0);a=file_map(fd,3*PAGE,3,1);CHECK(valid(a));close_file(fd);
    store(a,'Z');CHECK(protect(a+PAGE,PAGE,1)==0);quit(0);
  }
  CHECK(wait_child(pid)==0);read_file(path,'Z','b','c');truncate_file(path);
  message("linux_protecttest: file/shared/lifecycle PASS\n");
}

static word fixed_map(word at,word n,word prot,word flags,long fd,word off)
{return call(222,at,n,prot,flags|0x10,fd,off);}

static void access_fault(word address,int writing,int signal)
{
  long pid=clone();CHECK(pid>=0);
  if(!pid){if(writing)store(address,7);else (void)load(address);quit(0);}
  CHECK(wait_child(pid)==signal);
}

static void none_tests(void)
{
  word a=anon(3*PAGE,3);CHECK(valid(a));
  store(a,11);store(a+PAGE,22);store(a+2*PAGE,33);
  CHECK(protect(a+PAGE,PAGE,0)==0);
  access_fault(a+PAGE,0,11);access_fault(a+PAGE,1,11);
  CHECK(call(169,a+PAGE,0,0,0,0,0)==-14); // copyout
  CHECK(call(66,1,a+PAGE,1,0,0,0)==-14);  // copyin iovec
  CHECK(open_file((void *)(a+PAGE),0)==-14); // copyinstr
  long pid=clone();CHECK(pid>=0);
  if(!pid){CHECK(protect(a+PAGE,PAGE,3)==0 && load(a+PAGE)==22);store(a+PAGE,99);quit(0);}
  CHECK(wait_child(pid)==0);
  CHECK(protect(a+PAGE,PAGE,3)==0 && load(a+PAGE)==22);
  CHECK(load(a)==11 && load(a+2*PAGE)==33);
  for(int i=0;i<32;i++) {
    CHECK(protect(a+PAGE,PAGE,0)==0);yield();
    CHECK(call(169,a+PAGE,0,0,0,0,0)==-14);
    CHECK(protect(a+PAGE,PAGE,3)==0);yield();store(a+PAGE,22);
  }
  CHECK(unmap(a,3*PAGE)==0);
  a=anon(PAGE,0);CHECK(valid(a));access_fault(a,0,11);
  CHECK(protect(a,PAGE,3)==0 && load(a)==0);store(a,44);
  CHECK(protect(a,PAGE,0)==0 && unmap(a,PAGE)==0);
  // The software NONE marker also distinguishes ordinary ELF pages from guards.
  word elf=(word)elf_page;store(elf,55);CHECK(protect(elf,PAGE,0)==0);
  CHECK(call(66,1,elf,1,0,0,0)==-14);
  CHECK(protect(elf,PAGE,3)==0 && load(elf)==55);
  word limit[2]={0};
  CHECK(call(261,0,3,0,(word)limit,0,0)==0 && limit[0]==128*PAGE && limit[1]==limit[0]);
  word heap=call(214,0,0,0,0,0,0),guard=heap-limit[0]-PAGE;
  CHECK(protect(guard,PAGE,0)==-12 && protect(guard,PAGE,3)==-12);
  message("linux_protecttest: NONE/access/fork/guard PASS\n");
}

static void fixed_tests(const char *path)
{
  word a=anon(3*PAGE,3);CHECK(valid(a));
  store(a,11);store(a+PAGE,22);store(a+2*PAGE,33);
  CHECK(fixed_map(a+PAGE,PAGE,3,0x22,-1,0)==a+PAGE);
  CHECK(load(a)==11 && load(a+PAGE)==0 && load(a+2*PAGE)==33);
  store(a+PAGE,44);
  CHECK(fixed_map(a+1,PAGE,3,0x22,-1,0)==(word)-22);
  CHECK(fixed_map(DOWN((word)_start),PAGE,3,0x22,-1,0)==(word)-22);
  CHECK(fixed_map(TOP-PAGE,PAGE,3,0x22,-1,0)==(word)-22);
  CHECK(fixed_map(a+PAGE,PAGE,1,2,-1,0)==(word)-9);
  CHECK(fixed_map(a+PAGE,PAGE,1,0x422,-1,0)==(word)-22);
  CHECK(load(a)==11 && load(a+PAGE)==44 && load(a+2*PAGE)==33);
  create_file(path);long fd=open_file(path,0);CHECK(fd>=0);
  CHECK(fixed_map(a+PAGE,PAGE,1,2,fd,PAGE)==a+PAGE);close_file(fd);
  CHECK(load(a)==11 && load(a+PAGE)=='b' && load(a+2*PAGE)==33);
  access_fault(a+PAGE,1,11);CHECK(unmap(a,3*PAGE)==0);

  // A fully occupied interval table cannot silently destroy the old middle.
  word maps[8192];
  for(int i=0;i<8192;i++){maps[i]=anon(i?PAGE:3*PAGE,(i&1)?1:3);CHECK(valid(maps[i]));}
  a=maps[0];store(a,66);store(a+PAGE,77);store(a+2*PAGE,88);
  CHECK(fixed_map(a+PAGE,PAGE,1,0x22,-1,0)==(word)-12);
  CHECK(unmap(maps[8191],PAGE)==0);
  CHECK(fixed_map(a+PAGE,PAGE,1,0x22,-1,0)==(word)-12);
  CHECK(load(a)==66 && load(a+PAGE)==77 && load(a+2*PAGE)==88);
  CHECK(unmap(maps[8190],PAGE)==0);
  CHECK(fixed_map(a+PAGE,PAGE,1,0x22,-1,0)==a+PAGE);
  CHECK(load(a)==66 && load(a+PAGE)==0 && load(a+2*PAGE)==88);
  CHECK(unmap(a,3*PAGE)==0);
  for(int i=1;i<8190;i++)CHECK(unmap(maps[i],PAGE)==0);

  fd=open_file(path,2);CHECK(fd>=0);a=file_map(fd,3*PAGE,3,1);CHECK(valid(a));close_file(fd);
  store(a,'L');store(a+PAGE,'M');store(a+2*PAGE,'N');
  CHECK(fixed_map(a+PAGE,PAGE,3,0x22,-1,0)==a+PAGE);
  CHECK(load(a)=='L' && load(a+PAGE)==0 && load(a+2*PAGE)=='N');
  CHECK(unmap(a,3*PAGE)==0);read_file(path,'L','M','N');truncate_file(path);
  message("linux_protecttest: FIXED/split/shared/writeback PASS\n");
}

static void fixed_oom_test(void)
{
  word a=anon(3*PAGE,3);CHECK(valid(a));
  store(a,11);store(a+PAGE,22);store(a+2*PAGE,33);
  word maps[128],lengths[128];int count=0;
  const word sizes[]={32*1024*1024,1024*1024,65536,PAGE};
  for(int s=0;s<4;s++)for(;;) {
    word m=anon(sizes[s],3);
    if(!valid(m)){CHECK(m==(word)-12);break;}
    CHECK(count<128);maps[count]=m;lengths[count++]=sizes[s];
  }
  CHECK(fixed_map(a,3*PAGE,3,0x22,-1,0)==(word)-12);
  CHECK(load(a)==11 && load(a+PAGE)==22 && load(a+2*PAGE)==33);
  for(int i=0;i<count;i++)CHECK(unmap(maps[i],lengths[i])==0);
  CHECK(unmap(a,3*PAGE)==0);
  a=anon(3*PAGE,3);CHECK(valid(a) && unmap(a,3*PAGE)==0);
  message("linux_protecttest: FIXED OOM rollback/recovery PASS\n");
}

static void ext4_tests(const char *self,const char *path)
{
  const char *library="/glibc/lib/libm.so.6";
  long fd=open_file(library,0);CHECK(fd>=0);
  word size=call(62,fd,0,2,0,0,0),rounded=(size+PAGE-1)&~(PAGE-1);
  CHECK(valid(size) && size>PAGE && rounded<32*1024*1024-PAGE);
  CHECK(call(62,fd,0,0,0,0,0)==0);
  CHECK(call(63,fd,(word)buffer,PAGE,0,0,0)==PAGE);
  CHECK(call(62,fd,17,0,0,0,0)==17);
  word a=call(222,0,rounded+PAGE,1,0x802,fd,0);CHECK(valid(a));
  CHECK(call(62,fd,0,1,0,0,0)==17);
  for(word i=0;i<PAGE;i++)CHECK(load(a+i)==buffer[i]);
  for(word i=size;i<rounded;i++)CHECK(load(a+i)==0);
  CHECK(call(66,1,a+rounded,1,0,0,0)==-14); // EOF pages stay absent to copyin.
  CHECK(call(169,a+rounded,0,0,0,0,0)==-14);
  access_fault(a+rounded,0,7);access_fault(a+rounded,1,11); // protection checked first
  CHECK(protect(a+rounded,PAGE,3)==0);access_fault(a+rounded,1,7);
  CHECK(protect(a+rounded,PAGE,0)==0);access_fault(a+rounded,0,11);
  CHECK(protect(a+rounded,PAGE,1)==0);
  CHECK(fixed_map(a+rounded,PAGE,3,0x22,-1,0)==a+rounded);
  CHECK(load(a+rounded)==0);store(a+rounded,77);
  CHECK(protect(a,PAGE,3)==0);store(a,buffer[0]^0xff);
  CHECK(call(62,fd,0,0,0,0,0)==0 && call(63,fd,(word)(buffer+PAGE),1,0,0,0)==1);
  CHECK(buffer[PAGE]==buffer[0]); // PRIVATE writes never alter the official file.
  word b=call(222,0,PAGE,3,0x802,fd,PAGE);CHECK(valid(b));
  CHECK(call(62,fd,PAGE,0,0,0,0)==PAGE && call(63,fd,(word)buffer,1,0,0,0)==1);
  CHECK(load(b)==buffer[0]);close_file(fd);
  char *missing[]={"/linux_protecttest/absent",0};
  CHECK(call(221,(word)missing[0],(word)missing,0,0,0,0)<0 && load(a+rounded)==77);
  long pid=clone();CHECK(pid>=0);
  if(!pid) {
    CHECK(load(a+rounded)==77 && load(b)==buffer[0]);store(b,buffer[0]^0xff);
    char *args[]={(char *)self,(char *)path,"after-mapping-exec",0};
    call(221,(word)self,(word)args,0,0,0,0);quit(2);
  }
  CHECK(wait_child(pid)==0 && load(b)==buffer[0]);
  CHECK(unmap(a,rounded+PAGE)==0 && unmap(b,PAGE)==0);
  // This reproduces the loader's alignment reservation and file replacement.
  a=call(222,0,8*PAGE,0,0x822,-1,0);CHECK(valid(a));
  b=(a+4*PAGE-1)&~(4*PAGE-1);fd=open_file(library,0);CHECK(fd>=0);
  CHECK(fixed_map(b,2*PAGE,5,0x802,fd,0)==b);close_file(fd);
  CHECK(load(b)==0x7f && load(b+1)=='E');CHECK(unmap(a,8*PAGE)==0);
  message("linux_protecttest: ext4 PRIVATE/offset/EOF/SIGBUS/lifecycle PASS\n");
}

static word cached_kib(void)
{
  char text[1024];long fd=open_file("/proc/meminfo",0);CHECK(fd>=0);
  long n=call(63,fd,(word)text,sizeof(text)-1,0,0,0);close_file(fd);CHECK(n>0);text[n]=0;
  for(char *p=text;*p;p++) {
    const char *key="Cached:";char *q=p;while(*key && *q==*key){q++;key++;}
    if(*key)continue;
    while(*q==' ' || *q=='\t')q++;
    CHECK(*q>='0' && *q<='9');word value=0;
    while(*q>='0' && *q<='9')value=value*10+*q++-'0';
    return value;
  }
  CHECK(0);return 0;
}

static void roshare_probe(word a,word b)
{
  // getpid ignores these arguments. A private observation overlay checks the
  // two actual PTE frames; the same user ELF also runs on the public kernel.
  CHECK(call(172,a,b,0x4c4d325253414d45UL,0,0,0)>0);
}

static void roshare_race(const char *path,word before)
{
  int start[2],ready[2],release[2];long children[2];char bytes[2]={'x','x'};
  CHECK(call(59,(word)start,0,0,0,0,0)==0 && call(59,(word)ready,0,0,0,0,0)==0);
  CHECK(call(59,(word)release,0,0,0,0,0)==0);
  for(int i=0;i<2;i++) {
    children[i]=clone();CHECK(children[i]>=0);
    if(!children[i]) {
      long fd=open_file(path,0);CHECK(fd>=0);
      CHECK(call(63,start[0],(word)bytes,1,0,0,0)==1);
      word a=call(222,0,PAGE,1,1,fd,16*PAGE);CHECK(valid(a));close_file(fd);
      roshare_probe(a,a);
      CHECK(call(64,ready[1],(word)bytes,1,0,0,0)==1);
      CHECK(call(63,release[0],(word)bytes,1,0,0,0)==1);
      CHECK(unmap(a,PAGE)==0);quit(0);
    }
  }
  CHECK(call(64,start[1],(word)bytes,2,0,0,0)==2);
  for(int i=0;i<2;i++)CHECK(call(63,ready[0],(word)bytes,1,0,0,0)==1);
  CHECK(cached_kib()==before+4);
  CHECK(call(64,release[1],(word)bytes,2,0,0,0)==2);
  for(int i=0;i<2;i++)CHECK(wait_child(children[i])==0);
  close_file(start[0]);close_file(start[1]);close_file(ready[0]);close_file(ready[1]);
  close_file(release[0]);close_file(release[1]);CHECK(cached_kib()==before);
}

static void roshare_tests(const char *self,const char *path)
{
  word before=cached_kib();long fd=open_file(path,0),other=open_file(path,0);CHECK(fd>=0 && other>=0);
  word size=call(62,fd,0,2,0,0,0),rounded=(size+PAGE-1)&~(PAGE-1);
  CHECK(valid(size) && size>129*PAGE);
  CHECK(call(67,fd,(word)buffer,sizeof(buffer),0,0,0)==sizeof(buffer));
  CHECK(call(62,fd,17,0,0,0,0)==17);
  CHECK(file_map(fd,PAGE,3,1)==(word)-13);
  word a=file_map(fd,3*PAGE,1,1),b=file_map(other,3*PAGE,1,1);CHECK(valid(a) && valid(b));
  CHECK(call(62,fd,0,1,0,0,0)==17 && cached_kib()==before+12);
  for(word i=0;i<3*PAGE;i++)CHECK(load(a+i)==buffer[i] && load(b+i)==buffer[i]);
  for(int i=0;i<3;i++)roshare_probe(a+i*PAGE,b+i*PAGE);
  word none=file_map(other,PAGE,0,1);CHECK(valid(none));access_fault(none,0,11);
  CHECK(protect(none,PAGE,5)==0 && load(none)==buffer[0]);roshare_probe(a,none);
  CHECK(unmap(none,PAGE)==0 && cached_kib()==before+12);
  word rx=file_map(other,PAGE,5,1);CHECK(valid(rx) && load(rx)==buffer[0]);
  roshare_probe(a,rx);CHECK(protect(rx,PAGE,7)==-13 && unmap(rx,PAGE)==0);
  word private=file_map(fd,PAGE,3,2);CHECK(valid(private));store(private,buffer[0]^0xff);
  CHECK(load(a)==buffer[0] && unmap(private,PAGE)==0);
  close_file(fd);close_file(other);
  CHECK(protect(a,PAGE,3)==-13);access_fault(a,1,11);
  char *missing[]={"/linux_protecttest/absent",0};
  CHECK(call(221,(word)missing[0],(word)missing,0,0,0,0)<0 && load(a)==buffer[0]);
  long child=clone();CHECK(child>=0);
  if(!child) {
    CHECK(load(a+PAGE)==buffer[PAGE] && cached_kib()==before+12);
    roshare_probe(a,b);CHECK(protect(a+PAGE,PAGE,0)==0);
    CHECK(unmap(b,PAGE)==0);
    char *args[]={(char *)self,(char *)path,"after-roshare-exec",0};
    call(221,(word)self,(word)args,0,0,0,0);quit(2);
  }
  CHECK(wait_child(child)==0 && load(a+PAGE)==buffer[PAGE]);
  // The cache's first OFD must remain pinned after its own VMA/fd vanish.
  CHECK(unmap(a,3*PAGE)==0);fd=open_file(path,0);CHECK(fd>=0);
  a=file_map(fd,3*PAGE,1,1);CHECK(valid(a));close_file(fd);roshare_probe(a,b);
  CHECK(protect(a+PAGE,PAGE,0)==0);access_fault(a+PAGE,0,11);
  CHECK(protect(a+PAGE,PAGE,1)==0 && load(a+PAGE)==buffer[PAGE]);
  CHECK(unmap(a+PAGE,PAGE)==0 && unmap(b,3*PAGE)==0 && cached_kib()==before+8);
  CHECK(fixed_map(a,PAGE,3,0x22,-1,0)==a);store(a,91);
  CHECK(cached_kib()==before+4 && load(a+2*PAGE)==buffer[2*PAGE]);
  CHECK(unmap(a,3*PAGE)==0 && cached_kib()==before);
  roshare_race(path,before);

  fd=open_file(path,0);CHECK(fd>=0);
  a=call(222,0,3*PAGE,1,1,fd,rounded-PAGE);CHECK(valid(a));
  word tail=size-(rounded-PAGE);
  CHECK(call(67,fd,(word)buffer,PAGE,rounded-PAGE,0,0)==(long)tail);
  for(word i=0;i<tail;i++)CHECK(load(a+i)==buffer[i]);
  for(word i=tail;i<PAGE;i++)CHECK(load(a+i)==0);
  close_file(fd);CHECK(cached_kib()==before+4);
  CHECK(call(66,1,a+PAGE,1,0,0,0)==-14);
  access_fault(a+PAGE,0,7);access_fault(a+PAGE,1,11);
  CHECK(protect(a+PAGE,PAGE,3)==-13 && protect(a+PAGE,PAGE,0)==0);
  access_fault(a+PAGE,0,11);CHECK(protect(a+PAGE,PAGE,1)==0);
  CHECK(fixed_map(a+PAGE,PAGE,3,0x22,-1,0)==a+PAGE);store(a+PAGE,92);
  CHECK(unmap(a,3*PAGE)==0 && cached_kib()==before);

  fd=open_file(path,0);CHECK(fd>=0);
  a=file_map(fd,128*PAGE,1,1);CHECK(valid(a) && cached_kib()==before+512);
  CHECK(call(222,0,2*PAGE,1,1,fd,127*PAGE)==-12); // Cached hit then failed cold page.
  CHECK(cached_kib()==before+512 && load(a)==0x7f);
  child=clone();CHECK(child>=0);
  if(!child){CHECK(load(a)==0x7f);quit(0);}CHECK(wait_child(child)==0);
  CHECK(unmap(a,PAGE)==0);
  b=call(222,0,PAGE,1,1,fd,128*PAGE);CHECK(valid(b));
  CHECK(call(67,fd,(word)buffer,1,128*PAGE,0,0)==1 && load(b)==buffer[0]);
  close_file(fd);CHECK(unmap(a,128*PAGE)==0 && unmap(b,PAGE)==0 && cached_kib()==before);
  for(int i=0;i<140;i++) {
    fd=open_file(path,0);CHECK(fd>=0);a=file_map(fd,PAGE,1,1);CHECK(valid(a));
    close_file(fd);CHECK(load(a)==0x7f && unmap(a,PAGE)==0);
  }
  CHECK(cached_kib()==before);
  message("linux_protecttest: readonly SHARED aliases/fork/permissions/EOF/FIXED/capacity/pins PASS\n");
}

static void roshare_failure(const char *path,long expected)
{
  long fd=open_file(path,0);CHECK(fd>=0);word before=cached_kib();
  // Private overlays fail the second cold page, after the first was staged.
  CHECK(file_map(fd,3*PAGE,1,1)==(word)expected && cached_kib()==before);
  word a=file_map(fd,3*PAGE,1,1);CHECK(valid(a) && load(a)==0x7f);
  close_file(fd);CHECK(unmap(a,3*PAGE)==0 && cached_kib()==before);
  message("linux_protecttest: readonly SHARED injected failure rollback/retry PASS\n");
}

static void roshare_oom(const char *path)
{
  long fd=open_file(path,0);CHECK(fd>=0);word before=cached_kib();
  word maps[128],lengths[128];int count=0;
  const word sizes[]={32*1024*1024,1024*1024,65536,PAGE};
  for(int s=0;s<4;s++)for(;;) {
    word a=anon(sizes[s],3);
    if(!valid(a)){CHECK(a==(word)-12);break;}
    CHECK(count<128);maps[count]=a;lengths[count++]=sizes[s];
  }
  CHECK(file_map(fd,3*PAGE,1,1)==(word)-12);
  for(int i=0;i<count;i++)CHECK(unmap(maps[i],lengths[i])==0);
  word a=file_map(fd,3*PAGE,1,1);CHECK(valid(a) && load(a)==0x7f);
  close_file(fd);CHECK(unmap(a,3*PAGE)==0 && cached_kib()==before);
  message("linux_protecttest: readonly SHARED real OOM rollback/recovery PASS\n");
}

void __attribute__((noreturn)) protect_entry(word *initial)
{
  CHECK(initial[0]==3);
  const char *self=(void *)initial[1],*path=(void *)initial[2],*mode=(void *)initial[3];
  if(equal(mode,"after-exec")){read_file(path,'L','y','z');truncate_file(path);quit(0);}
  if(equal(mode,"after-mapping-exec"))quit(0);
  if(equal(mode,"after-roshare-exec"))quit(0);
  if(equal(mode,"roshare")){roshare_tests(self,path);quit(0);}
  if(equal(mode,"roshare-oom")){roshare_oom(path);quit(0);}
  if(equal(mode,"roshare-alloc-fail")){roshare_failure(path,-12);quit(0);}
  if(equal(mode,"roshare-read-fail")){roshare_failure(path,-5);quit(0);}
  if(equal(mode,"io-fail")){io_failure_test(path);quit(0);}
  if(equal(mode,"mapping")) {
    none_tests();fixed_tests(path);fixed_oom_test();ext4_tests(self,path);quit(0);
  }
  CHECK(equal(mode,"normal"));
  memory_tests();execution_tests();capacity_tests();file_tests(self,path);quit(0);
}

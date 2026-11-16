#include "syscall_arch.h"
typedef unsigned long word;
#define PAGE 4096UL
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0, $sp\n b vm_entry\n");
#else
__asm__(".global _start\n_start:\n mv a0, sp\n tail vm_entry\n");
#endif

static long
call(word nr, word x0, word x1, word x2, word x3, word x4, word x5)
{
  register word a0 asm(UREG("a0"))=x0, a1 asm(UREG("a1"))=x1;
  register word a2 asm(UREG("a2"))=x2, a3 asm(UREG("a3"))=x3;
  register word a4 asm(UREG("a4"))=x4, a5 asm(UREG("a5"))=x5;
  register word a7 asm(UREG("a7"))=nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3),
               "r"(a4), "r"(a5), "r"(a7) : "memory");
  return a0;
}
static void __attribute__((noreturn)) quit(int n)
{ call(94,n,0,0,0,0,0); for (;;) {} }
static void message(const char *s)
{ word n=0; while(s[n])n++; call(64,1,(word)s,n,0,0,0); }
static void check(int ok, int line)
{
  if (ok) return;
  char out[16]; int n=0;
  do { out[n++]='0'+line%10; line/=10; } while(line);
  message("linux_vmtest: FAIL line=");
  while(n)call(64,1,(word)&out[--n],1,0,0,0);
  message("\n"); quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)
static int valid(word address) { return address < (word)-4095; }
static word anon(word length, word prot)
{ return call(222,0,length,prot,0x22,-1,0); }
static long unmap(word start, word length)
{ return call(215,start,length,0,0,0,0); }
static long clone(void) { return call(220,17,0,0,0,0,0); }
static int wait_child(long pid)
{
  int status=-1;
  CHECK(call(260,pid,(word)&status,0,0,0,0)==pid);
  return status;
}
static long open_file(const char *name, int flags)
{ return call(56,-100,(word)name,flags,0666,0,0); }
static void close_file(long fd) { CHECK(call(57,fd,0,0,0,0,0)==0); }
static word file_map(long fd, word size, word prot, word flags, word offset)
{ return call(222,0,size,prot,flags,fd,offset); }
static char buffer[3*PAGE];

static void
file_tests(void)
{
  const char *name="/vm_map_test";
  word length=3*PAGE-17;
  for(word i=0;i<length;i++)buffer[i]='a'+i/PAGE;
  long fd=open_file(name,0x242); CHECK(fd>=0);
  CHECK(call(64,fd,(word)buffer,length,0,0,0)==(long)length);
  CHECK(file_map(-1,PAGE,3,1,0)==(word)-9);
  CHECK(file_map(fd,PAGE,3,1,1)==(word)-22);
  CHECK(file_map(fd,4*PAGE,3,1,0)==(word)-22);
  long rd=open_file(name,0); CHECK(rd>=0);
  CHECK(file_map(rd,PAGE,3,1,0)==(word)-13);
  close_file(rd);
  word a=file_map(fd,length,3,1,0), b=file_map(fd,PAGE,3,1,0);
  CHECK(valid(a) && valid(b));
  volatile char *p=(void *)a,*q=(void *)b;
  p[0]='S'; p[PAGE]='M'; p[2*PAGE]='T';
  CHECK(q[0]=='S' && p[length]==0);
  p[length]='!'; // EOF tail is memory only; writeback must not extend the file.
  word c=file_map(fd,PAGE,3,2,0); CHECK(valid(c));
  volatile char *private=(void *)c;
  CHECK(private[0]=='S');
  close_file(fd); // All three mappings must independently keep their inode alive.
  rd=open_file(name,0); CHECK(rd>=0);
  CHECK(call(63,rd,(word)buffer,sizeof(buffer),0,0,0)==(long)length);
  CHECK(buffer[0]=='S' && buffer[PAGE]=='M' && buffer[2*PAGE]=='T');
  close_file(rd);
  fd=open_file(name,2); CHECK(fd>=0);
  char value='W'; CHECK(call(64,fd,(word)&value,1,0,0,0)==1);
  CHECK(p[0]=='W' && q[0]=='W' && private[0]=='S');
  CHECK(open_file(name,0x202)==-16);
  close_file(fd);
  fd=open_file(name,2); CHECK(fd>=0);
  p[0]='D'; p[4]='K';
  word invalid=anon(PAGE,3); CHECK(valid(invalid) && unmap(invalid,PAGE)==0);
  CHECK(call(64,fd,invalid,1,0,0,0)<0 && p[0]=='D');
  word source=anon(2*PAGE,3); CHECK(valid(source));
  char *last=(void *)(source+PAGE-4);
  last[0]='1'; last[1]='2'; last[2]='3'; last[3]='4';
  CHECK(unmap(source+PAGE,PAGE)==0);
  CHECK(call(64,fd,(word)last,8,0,0,0)==4);
  CHECK(p[0]=='1' && p[3]=='4' && p[4]=='K' && q[4]=='K');
  CHECK(unmap(source,PAGE)==0); close_file(fd);
  p[0]='W';
  long pid=clone(); CHECK(pid>=0);
  if (!pid) { p[0]='C'; private[0]='P'; quit(0); }
  CHECK(wait_child(pid)==0 && p[0]=='C' && q[0]=='C' && private[0]=='S');
  CHECK(unmap(a+PAGE,PAGE)==0);
  p[2*PAGE]='X';
  CHECK(unmap(b,PAGE)==0 && unmap(a,PAGE)==0 && unmap(a+2*PAGE,PAGE)==0);
  // A private mapping keeps the file alive and also prevents truncation.
  CHECK(open_file(name,0x202)==-16 && unmap(c,PAGE)==0);
  rd=open_file(name,0); CHECK(rd>=0);
  CHECK(call(63,rd,(word)buffer,sizeof(buffer),0,0,0)==(long)length);
  CHECK(buffer[0]=='C' && buffer[PAGE]=='M' && buffer[2*PAGE]=='X');
  close_file(rd);

  fd=open_file("/vm_unlinked",0x242); CHECK(fd>=0);
  value='U'; CHECK(call(64,fd,(word)&value,1,0,0,0)==1);
  a=file_map(fd,1,3,1,0); CHECK(valid(a));
  CHECK(call(35,-100,(word)"/vm_unlinked",0,0,0,0)==0);
  close_file(fd); CHECK(*(volatile char *)a=='U');
  *(volatile char *)a='L'; CHECK(unmap(a,1)==0);
  CHECK(open_file("/vm_unlinked",0)==-2);

  // The executable loader uses readi too: dirty mapped ELF bytes must be seen
  // before unmap/writeback, while failed exec preserves the old mappings.
  fd=open_file("/linux_vmtest",2); CHECK(fd>=0);
  a=file_map(fd,PAGE,3,1,0); CHECK(valid(a));
  p=(void *)a; CHECK((unsigned char)p[0]==0x7f);
  p[0]='?';
  char *badargs[]={"linux_vmtest",0};
  CHECK(call(221,(word)badargs[0],(word)badargs,0,0,0,0)<0 && p[0]=='?');
  p[0]=0x7f; CHECK(unmap(a,PAGE)==0); close_file(fd);

  pid=clone(); CHECK(pid>=0);
  if (!pid) {
    fd=open_file(name,2); CHECK(fd>=0);
    a=file_map(fd,PAGE,3,1,0); CHECK(valid(a)); close_file(fd);
    *(volatile char *)a='E';
    char *args[]={"linux_vmtest","after-exec",0};
    call(221,(word)args[0],(word)args,0,0,0,0);
    quit(2);
  }
  CHECK(wait_child(pid)==0);
  pid=clone(); CHECK(pid>=0);
  if (!pid) {
    fd=open_file(name,2); CHECK(fd>=0);
    a=file_map(fd,1,3,1,0); CHECK(valid(a)); close_file(fd);
    *(volatile char *)a='Z'; quit(0); // exit must write back and release refs.
  }
  CHECK(wait_child(pid)==0);
  rd=open_file(name,0); CHECK(rd>=0);
  CHECK(call(63,rd,(word)buffer,1,0,0,0)==1 && buffer[0]=='Z'); close_file(rd);
  fd=open_file(name,0x202); CHECK(fd>=0); close_file(fd);
  CHECK(call(35,-100,(word)name,0,0,0,0)==0);
  message("linux_vmtest: file/shared/lifecycle PASS\n");
}

static void
cache_limit_tests(void)
{
  // Consume distinct cache keys from existing read-only native files. This
  // tests the 128-page cache bound without needing another 512 KiB of disk.
  const char *names[]={"/usertests","/grind","/linux_vmtest","/sh","/linux_elf",
    "/linux_probe","/bench","/fp_test","/cat","/ls","/echo","/wc","/grep",
    "/stressfs","/forktest","/init","/logstress","/abi_test","/linux_static",
    "/linux_dyn","/linux_p0","/forphan","/dorphan","/rm","/mkdir","/basic_run"};
  word maps[26], sizes[26], attributes[32]; int count=0; word pages=0;
  for(;count<26 && pages<128;count++) {
    long fd=open_file(names[count],0); CHECK(fd>=0);
    CHECK(call(291,fd,(word)"",0x1000,0x200,(word)attributes,0)==0);
    word take=(attributes[5]+PAGE-1)/PAGE; CHECK(take>0);
    if(take>128-pages)take=128-pages;
    sizes[count]=take*PAGE;
    maps[count]=file_map(fd,sizes[count],1,1,0); CHECK(valid(maps[count]));
    pages+=take; close_file(fd);
  }
  CHECK(pages==128);
  long fd=open_file("/README",0); CHECK(fd>=0);
  CHECK(file_map(fd,1,1,1,0)==(word)-12);
  CHECK(unmap(maps[0],sizes[0])==0);
  word recovered=file_map(fd,1,1,1,0); CHECK(valid(recovered));
  close_file(fd); CHECK(unmap(recovered,1)==0);
  for(int k=1;k<count;k++)CHECK(unmap(maps[k],sizes[k])==0);
  message("linux_vmtest: cache limit/recovery PASS\n");
}

static void
anonymous_tests(void)
{
  CHECK(anon(0,3)==(word)-22);
  word none=anon(PAGE,0); CHECK(valid(none));
  CHECK(call(64,1,none,1,0,0,0)==-14); // Resident NONE must reject kernel copyin.
  CHECK(unmap(none,PAGE)==0);
  CHECK(call(222,0,PAGE,3,0x32,-1,0)==-22);
  word a=anon(3*PAGE,3); CHECK(valid(a));
  volatile char *p=(void *)a;
  word discard=anon(2*PAGE,3); CHECK(valid(discard));
  volatile char *d=(void *)discard; d[0]='X'; d[PAGE]='Y';
  CHECK(call(233,discard,2*PAGE,4,0,0,0)==0 && d[0]==0 && d[PAGE]==0);
  CHECK(call(233,discard,2*PAGE,0,0,0,0)==-22);
  CHECK(unmap(discard,2*PAGE)==0);
  p[0]='A'; p[PAGE]='B'; p[2*PAGE]='C';
  CHECK(unmap(a+1,PAGE)==-22 && unmap(a,0)==-22);
  CHECK(unmap(a+PAGE,1)==0);
  long pid=clone(); CHECK(pid>=0);
  if (!pid) { volatile char bad=p[PAGE]; (void)bad; quit(0); }
  CHECK(wait_child(pid)!=0);
  CHECK(p[0]=='A' && p[2*PAGE]=='C');
  word hole=anon(PAGE,3); CHECK(hole==a+PAGE && *(char *)hole==0);
  pid=clone(); CHECK(pid>=0);
  if (!pid) { p[0]='Z'; quit(0); }
  CHECK(wait_child(pid)==0 && p[0]=='A');
  char *args[]={"missing-vm-exec",0};
  CHECK(call(221,(word)args[0],(word)args,0,0,0,0)<0 && p[0]=='A');
  CHECK(unmap(a,3*PAGE)==0 && unmap(a,3*PAGE)==0);
  word ro=anon(PAGE,1); CHECK(valid(ro));
  CHECK(call(169,ro,0,0,0,0,0)==-14);
  pid=clone(); CHECK(pid>=0);
  if (!pid) { *(volatile char *)ro=1; quit(0); }
  CHECK(wait_child(pid)!=0 && unmap(ro,PAGE)==0);
  word left=anon(PAGE,3), middle=anon(PAGE,1), right=anon(PAGE,3);
  CHECK(valid(left) && middle==left+PAGE && right==left+2*PAGE);
  CHECK(unmap(middle,PAGE)==0 && unmap(left,3*PAGE)==0);
  word joined=anon(3*PAGE,3); CHECK(joined==left && unmap(joined,3*PAGE)==0);
  word slots[32];
  for(int i=0;i<32;i++) { slots[i]=anon(i?PAGE:3*PAGE,(i&1)?1:3); CHECK(valid(slots[i])); }
  CHECK(anon(PAGE,3)==(word)-12);
  CHECK(unmap(slots[0]+PAGE,PAGE)==-12);
  *(volatile char *)(slots[0]+PAGE)=9;
  for(int i=0;i<32;i++)CHECK(unmap(slots[i],i?PAGE:3*PAGE)==0);
  for(int i=0;i<128;i++) {
    word page=anon(1024*1024,3); CHECK(valid(page));
    *(volatile char *)page=7;
    CHECK(unmap(page,1024*1024)==0);
  }
  message("linux_vmtest: anonymous PASS\n");
}

static void
memory_rollback_tests(void)
{
  long fd=open_file("/vm_oom",0x242); CHECK(fd>=0);
  CHECK(call(64,fd,(word)"Q",1,0,0,0)==1);
  word shared=file_map(fd,1,3,1,0); CHECK(valid(shared)); close_file(fd);
  word memory[16]; int count=0;
  for(;count<16;count++) {
    memory[count]=anon(32*1024*1024,3);
    if(!valid(memory[count]))break;
    *(volatile char *)memory[count]='A';
  }
  CHECK(count>0 && count<16);
  long pid=clone();
  if (!pid)quit(0);
  if (pid>0)wait_child(pid);
  CHECK(pid==-11 && *(volatile char *)shared=='Q');
  for(int i=0;i<count;i++) {
    CHECK(*(volatile char *)memory[i]=='A');
    CHECK(unmap(memory[i],32*1024*1024)==0);
  }
  CHECK(unmap(shared,1)==0);
  fd=open_file("/vm_oom",0x202); CHECK(fd>=0); close_file(fd);
  CHECK(call(35,-100,(word)"/vm_oom",0,0,0,0)==0);
  message("linux_vmtest: OOM fork rollback PASS\n");
}

void __attribute__((noreturn))
vm_entry(word *initial)
{
  if (initial[0]==2) {
    const char *arg=(void *)initial[2];
    CHECK(arg[0]=='a' && arg[1]=='f');
    long fd=open_file("/vm_map_test",0); CHECK(fd>=0);
    CHECK(call(63,fd,(word)buffer,1,0,0,0)==1 && buffer[0]=='E'); close_file(fd);
    fd=open_file("/vm_map_test",0x202); CHECK(fd>=0);
    CHECK(call(64,fd,(word)"new",3,0,0,0)==3); close_file(fd);
    quit(0);
  }
  anonymous_tests();
  file_tests();
  cache_limit_tests();
  memory_rollback_tests();
  quit(0);
}

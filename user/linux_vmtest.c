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
  CHECK(call(233,a,PAGE,4,0,0,0)==-22); // File mappings are outside this slice.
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

struct vm_snapshot {word bytes,rss,free_pages;};
static struct vm_snapshot
vm_snapshot(void)
{
  struct vm_snapshot view={0};
  long fd=open_file("/proc/self/stat",0);CHECK(fd>=0);
  long n=call(63,fd,(word)buffer,sizeof(buffer)-1,0,0,0);
  CHECK(n>0 && n<(long)sizeof(buffer));buffer[n]=0;close_file(fd);
  char *end=0;
  for(char *q=buffer;*q;q++)if(*q==')')end=q;
  CHECK(end && end[1]==' ' && end[2] && end[3]==' ');
  char *q=end+3;
  for(int field=4;field<=24;field++) {
    while(*q==' ')q++;
    if(*q=='-')q++;
    CHECK(*q>='0' && *q<='9');word value=0;
    while(*q>='0' && *q<='9')value=value*10+*q++-'0';
    if(field==23)view.bytes=value;
    if(field==24)view.rss=value;
  }
  fd=open_file("/proc/meminfo",0);CHECK(fd>=0);
  n=call(63,fd,(word)buffer,sizeof(buffer)-1,0,0,0);
  CHECK(n>0 && n<(long)sizeof(buffer));buffer[n]=0;close_file(fd);
  const char key[]="MemFree:";int found=0;
  for(long i=0;i+8<n;i++) {
    if(i && buffer[i-1]!='\n')continue;
    int match=1;for(int j=0;j<8;j++)if(buffer[i+j]!=key[j])match=0;
    if(!match)continue;
    q=buffer+i+8;while(*q==' ')q++;
    CHECK(*q>='0' && *q<='9');word kib=0;
    while(*q>='0' && *q<='9')kib=kib*10+*q++-'0';
    CHECK(kib%(PAGE/1024)==0);view.free_pages=kib/(PAGE/1024);found=1;break;
  }
  CHECK(found && view.bytes && view.rss);return view;
}

static void
discard_tests(void)
{
  word a=anon(4*PAGE,3);CHECK(valid(a));volatile char *p=(void *)a;
  for(word i=0;i<4*PAGE;i++)p[i]='D';
  struct vm_snapshot before=vm_snapshot();
  CHECK(call(233,a+1,PAGE,4,0,0,0)==-22);
  CHECK(call(233,a,PAGE,0,0,0,0)==0 && p[0]=='D'); // MADV_NORMAL preserves data.
  CHECK(call(233,a,PAGE,-1,0,0,0)==-22);
  CHECK(call(233,a,~0UL,4,0,0,0)==-22);
  CHECK(call(233,a,0,4,0,0,0)==0 && p[0]=='D');
  // The non-page length rounds up. Query before touching either discarded
  // page: RSS and real allocator free pages prove physical release.
  CHECK(call(233,a+PAGE,PAGE+1,4,0,0,0)==0);
  struct vm_snapshot after=vm_snapshot();
  CHECK(after.bytes==before.bytes && after.rss+2==before.rss &&
        after.free_pages==before.free_pages+2);
  int gate[2];CHECK(call(59,(word)gate,0,0,0,0,0)==0);
  CHECK(call(64,gate[1],a+PAGE,1,0,0,0)==1); // copyin must restore a zero page.
  char byte='!';CHECK(call(63,gate[0],(word)&byte,1,0,0,0)==1 && byte==0);
  CHECK(call(64,gate[1],(word)"Z",1,0,0,0)==1);
  CHECK(call(63,gate[0],a+2*PAGE,1,0,0,0)==1); // copyout restores original RW.
  CHECK(p[2*PAGE]=='Z' && p[2*PAGE+1]==0 && p[0]=='D' && p[3*PAGE]=='D');
  close_file(gate[0]);close_file(gate[1]);
  after=vm_snapshot();CHECK(after.bytes==before.bytes && after.rss==before.rss &&
                          after.free_pages==before.free_pages);
  CHECK(call(233,a+PAGE,PAGE,4,0,0,0)==0 && p[PAGE]==0); // User read fault.
  CHECK(call(233,a+2*PAGE,PAGE,4,0,0,0)==0);
  p[2*PAGE]='W';CHECK(p[2*PAGE]=='W' && p[2*PAGE+1]==0); // User write fault.
  CHECK(unmap(a+PAGE,PAGE)==0);
  CHECK(call(233,a,3*PAGE,4,0,0,0)==-12 && p[0]=='D' && p[2*PAGE]=='W');
  CHECK(unmap(a,4*PAGE)==0); // Failed range must not discard its valid prefix.

  a=anon(2*PAGE,0);CHECK(valid(a));
  CHECK(call(233,a,2*PAGE,4,0,0,0)==0); // Resident NONE pages may be discarded.
  CHECK(call(169,a,0,0,0,0,0)==-14); // The hole must keep NONE permissions.
  CHECK(call(226,a,PAGE,1,0,0,0)==0);
  CHECK(call(226,a+PAGE,PAGE,3,0,0,0)==0);
  long pid=clone();CHECK(pid>=0);
  if(!pid) {
    CHECK(*(volatile char *)a==0 && *(volatile char *)(a+PAGE)==0);
    *(volatile char *)(a+PAGE)='C';quit(0);
  }
  CHECK(wait_child(pid)==0 && *(volatile char *)(a+PAGE)==0);
  CHECK(call(169,a,0,0,0,0,0)==-14); // A restored read-only page still rejects W.
  CHECK(call(233,a,PAGE,4,0,0,0)==0);
  CHECK(call(226,a,2*PAGE,3,0,0,0)==0 && *(volatile char *)a==0);
  CHECK(unmap(a,2*PAGE)==0);

  word executable=anon(PAGE,5);CHECK(valid(executable));
  CHECK(call(233,executable,PAGE,4,0,0,0)==0);
  pid=clone();CHECK(pid>=0);
  if(!pid){((void (*)(void))executable)();quit(0);}
  // Zero bytes are an illegal instruction on both architectures. SIGILL,
  // rather than SIGSEGV, proves an instruction fault restored the RX page.
  CHECK(wait_child(pid)==4 && unmap(executable,PAGE)==0);
  message("linux_vmtest: DONTNEED release/refault/copy/protection/fork/RX PASS\n");
}

static void
capacity_tests(void)
{
  // This is the public capacity, not a kernel-header dependency. Alternating
  // protections prevent neighbouring anonymous intervals from coalescing.
  enum { SLOTS=8192 };
  const char *name="/vm_capacity";
  long fd=open_file(name,0x242);CHECK(fd>=0);
  for(word i=0;i<sizeof(buffer);i++)buffer[i]='F';
  CHECK(call(64,fd,(word)buffer,sizeof(buffer),0,0,0)==(long)sizeof(buffer));
  close_file(fd);
  // Empty page-table levels may be cached after munmap. Warm the complete
  // arena span before comparing allocator pages across repeated transactions.
  word warm=anon(SLOTS*PAGE,3);CHECK(valid(warm));
  word tail=anon(2*PAGE,3);CHECK(valid(tail));
  // Lazy anonymous mappings create leaf tables only on first access.
  for(word i=0;i<SLOTS;i++) *(volatile char *)(warm+i*PAGE)=0;
  *(volatile char *)tail=0;
  *(volatile char *)(tail+PAGE)=0;
  CHECK(unmap(warm,SLOTS*PAGE)==0 && unmap(tail,2*PAGE)==0);
  word slots[SLOTS];
  // Commit the test's own stack before comparing mapping and allocator counts.
  // Touch the last word too when the array spans two partial endpoint pages.
  volatile word *stack_slots = slots;
  for(word i=0;i<SLOTS;i+=PAGE/sizeof(*stack_slots))stack_slots[i]=0;
  stack_slots[SLOTS-1]=0;
  struct vm_snapshot baseline=vm_snapshot();
  for(int shared=0;shared<=1;shared++)for(int round=0;round<2;round++) {
    if(shared) {
      fd=open_file(name,2);CHECK(fd>=0);
      slots[0]=file_map(fd,3*PAGE,3,1,0);close_file(fd);
    } else slots[0]=anon(3*PAGE,3);
    CHECK(valid(slots[0]));
    volatile char *first=(void *)slots[0];
    first[0]='A';first[PAGE]='B';first[2*PAGE]='C';
    for(int i=1;i<SLOTS;i++) {
      slots[i]=anon(PAGE,(i&1)?1:3);CHECK(valid(slots[i]));
      if(!(i&1))*(volatile char *)slots[i]='a'+i%26;
    }
    struct vm_snapshot full=vm_snapshot();
    CHECK(anon(PAGE,3)==(word)-12);
    CHECK(unmap(slots[0]+PAGE,PAGE)==-12);
    CHECK(call(226,slots[0]+PAGE,PAGE,0,0,0,0)==-12);
    CHECK(call(222,slots[0]+PAGE,PAGE,1,0x32,-1,0)==-12);
    // Every failed preparation must keep all old data, PTE permissions and
    // references. A write would fault if failed mprotect had installed NONE.
    CHECK(first[0]=='A' && first[PAGE]=='B' && first[2*PAGE]=='C');
    first[PAGE]='D';CHECK(first[PAGE]=='D');
    CHECK(call(169,slots[1],0,0,0,0,0)==-14);
    for(int i=2;i<SLOTS;i+=2)
      CHECK(*(volatile char *)slots[i]=='a'+i%26);
    struct vm_snapshot failed=vm_snapshot();
    CHECK(failed.bytes==full.bytes && failed.rss==full.rss &&
          failed.free_pages==full.free_pages);
    if(shared)CHECK(open_file(name,0x202)==-16);

    // Two free descriptors allow the same middle-page protection split.
    CHECK(unmap(slots[SLOTS-1],PAGE)==0);
    CHECK(unmap(slots[SLOTS-2],PAGE)==0);
    CHECK(call(226,slots[0]+PAGE,PAGE,1,0,0,0)==0);
    CHECK(first[PAGE]=='D' && call(169,slots[0]+PAGE,0,0,0,0,0)==-14);
    CHECK(call(226,slots[0],3*PAGE,3,0,0,0)==0);
    first[PAGE]='R';CHECK(first[PAGE]=='R');
    for(int i=1;i<SLOTS-2;i++)CHECK(unmap(slots[i],PAGE)==0);
    CHECK(unmap(slots[0],3*PAGE)==0);
    // SHARED split/merge paths duplicate and drop real file/cache references.
    // Truncation becoming legal proves no mapping reference survived unmap.
    if(shared) {
      fd=open_file(name,0x202);CHECK(fd>=0);
      for(word i=0;i<sizeof(buffer);i++)buffer[i]='F';
      CHECK(call(64,fd,(word)buffer,sizeof(buffer),0,0,0)==(long)sizeof(buffer));
      close_file(fd);
    }
    struct vm_snapshot recovered=vm_snapshot();
    CHECK(recovered.bytes==baseline.bytes && recovered.rss==baseline.rss &&
          recovered.free_pages==baseline.free_pages);
  }
  CHECK(call(35,-100,(word)name,0,0,0,0)==0);
  message("linux_vmtest: 8192 VMA/full-table rollback/split/reference recovery PASS\n");
}

static void
reservation_tests(void)
{
  const word length=128UL*1024*1024;
  word warm=anon(3*PAGE,3);CHECK(valid(warm));CHECK(unmap(warm,3*PAGE)==0);
  struct vm_snapshot before=vm_snapshot();
  word area=call(222,0,length,0,0x4022,-1,0);CHECK(valid(area));
  struct vm_snapshot reserved=vm_snapshot();
  CHECK(reserved.bytes==before.bytes+length && reserved.rss==before.rss);
  long child=clone();CHECK(child>=0);
  if(!child){*(volatile char *)area='X';quit(99);}
  CHECK(wait_child(child)==11);
  CHECK(call(226,area+PAGE,2*PAGE,3,0,0,0)==0);
  volatile char *page=(void *)(area+PAGE);
  CHECK(page[0]==0);page[0]='R';
  child=clone();CHECK(child>=0);
  if(!child){CHECK(page[0]=='R');page[0]='C';quit(0);}
  CHECK(wait_child(child)==0 && page[0]=='R');
  CHECK(call(233,area+PAGE,PAGE,4,0,0,0)==0 && page[0]==0);
  CHECK(unmap(area,length)==0);
  struct vm_snapshot after=vm_snapshot();
  CHECK(after.bytes==before.bytes && after.rss==before.rss && after.free_pages==before.free_pages);
  CHECK(call(222,0,length+PAGE,0,0x4022,-1,0)==(word)-22);
  CHECK(call(222,0,33UL*1024*1024,3,0x4022,-1,0)==(word)-22);
  message("linux_vmtest: bounded PROT_NONE reservation/lazy permission/fork/discard/recovery PASS\n");
}

// Cross a leaf-table boundary, with both a live page and an inaccessible
// neighbour in the stream. Prefaulting must never replace either one.
static void
anonymous_run_tests(void)
{
  enum { pages = 528 };
  word base = anon(pages * PAGE, 3);
  CHECK(valid(base));
  volatile unsigned char *p = (void *)base;
  p[6*PAGE] = 77;
  CHECK(call(226,base+13*PAGE,PAGE,0,0,0,0)==0);
  for (int i=0; i<pages; i++) {
    if (i==6 || i==13) continue;
    p[i*PAGE] = i+1;
    CHECK(p[i*PAGE+PAGE-1]==0);
  }
  CHECK(p[6*PAGE]==77 && call(64,1,base+13*PAGE,1,0,0,0)==-14);
  CHECK(call(233,base+2*PAGE,4*PAGE,4,0,0,0)==0);
  CHECK(p[2*PAGE]==0 && p[5*PAGE]==0 && p[6*PAGE]==77);
  long pid = clone();
  CHECK(pid>=0);
  if (!pid) { p[510*PAGE]=42; quit(0); }
  CHECK(wait_child(pid)==0 && p[510*PAGE]==255);
  CHECK(unmap(base,pages*PAGE)==0);
}

static void
anonymous_tests(void)
{
  anonymous_run_tests();
  discard_tests();
  reservation_tests();
  CHECK(anon(0,3)==(word)-22);
  // glibc pthread stacks pass Linux's advisory MAP_STACK. Real allocation,
  // guard permissions, mprotect and anonymous discard semantics still apply.
  word stack=call(222,0,3*PAGE,0,0x20022,-1,0);CHECK(valid(stack));
  CHECK(call(64,1,stack,1,0,0,0)==-14);
  CHECK(call(226,stack+PAGE,2*PAGE,3,0,0,0)==0);
  volatile char *stack_data=(void *)(stack+PAGE);
  stack_data[0]='S';stack_data[2*PAGE-1]='T';
  CHECK(call(233,stack+PAGE,2*PAGE,4,0,0,0)==0);
  CHECK(stack_data[0]==0 && stack_data[2*PAGE-1]==0 && unmap(stack,3*PAGE)==0);
  CHECK(call(222,0,PAGE,3,0x40022,-1,0)==-22);
  CHECK(call(222,0,PAGE,0,0x22,0,PAGE)==-22);
  word none=call(222,0,PAGE,0,0x22,0,0); CHECK(valid(none));
  CHECK(call(64,1,none,1,0,0,0)==-14); // Resident NONE must reject kernel copyin.
  CHECK(unmap(none,PAGE)==0);
  CHECK(call(222,0,PAGE,3,0x32,-1,0)==-22);
  word a=anon(3*PAGE,3); CHECK(valid(a));
  volatile char *p=(void *)a;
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
  capacity_tests();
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
  // Fault in real pages. Leave room for task creation but fewer pages
  // than the child needs for its leaf tables, even with COW fork.
  word memory[40],sizes[40],left;
  int count=0;
  while((left=vm_snapshot().free_pages)>48) {
    CHECK(count<40);
    word pages=left-40;
    if(pages>8192)pages=8192;
    if(pages>1024 && pages<8192)pages-=32;
    sizes[count]=pages*PAGE;
    memory[count]=anon(sizes[count],3);
    CHECK(valid(memory[count]));
    for(word i=0;i<sizes[count];i+=PAGE)
      *(volatile char *)(memory[count]+i)='A';
    count++;
  }
  CHECK(count>0 && left>=16);
  long pid=clone();
  if (!pid)quit(0);
  if (pid>0)wait_child(pid);
  // The task slot can be allocated; copying this large private mm exhausts
  // physical pages. Preserve ENOMEM rather than the former generic EAGAIN.
  CHECK(pid==-12 && *(volatile char *)shared=='Q');
  for(int i=0;i<count;i++) {
    CHECK(*(volatile char *)memory[i]=='A');
    CHECK(unmap(memory[i],sizes[i])==0);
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

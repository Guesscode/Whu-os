// Standard Linux ELF: real proc snapshots, memory/load accounting and kernel log.
// Run alone in a guest: the free-page and idle-load comparisons require no
// unrelated allocating/runnable user workload. No persistent files are created.
#include "syscall_arch.h"

typedef unsigned long word;
enum { CWD=-100, DIRECTORY=0x10000, CLOEXEC=0x80000, PAGE=4096 };
#define GUARD 0x6c83519ad4e207bfUL

#if defined(__loongarch__)
__asm__(".text\n.global _start\n_start:\n move $a0,$sp\n b system_entry\n"
        ".global system_clone\nsystem_clone:\n li.d $a7,220\n syscall 0\n bnez $a0,1f\n"
        " ld.d $t0,$sp,0\n addi.d $sp,$sp,16\n jirl $ra,$t0,0\n"
        " li.d $a0,125\n li.d $a7,93\n syscall 0\n2: b 2b\n1: jirl $zero,$ra,0\n");
#else
__asm__(".text\n.global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail system_entry\n"
        ".global system_clone\nsystem_clone:\n li a7,220\n ecall\n bnez a0,1f\n"
        " ld t0,0(sp)\n addi sp,sp,16\n jalr t0\n"
        " li a0,125\n li a7,93\n ecall\n2: j 2b\n1: ret\n");
#endif
long system_clone(word,word,word,word,word);

struct timespec64 { long sec,nsec; };
struct sysinfo64 {
  long uptime;word loads[3],totalram,freeram,sharedram,bufferram,totalswap,freeswap;
  unsigned short procs,pad;unsigned int pad2;
  word totalhigh,freehigh;unsigned int mem_unit,tail;
};
struct stat64 {
  word dev,ino;unsigned int mode,nlink,uid,gid;word rdev,pad1;
  long size;int blksize,pad2;
  long blocks,atime,atime_ns,mtime,mtime_ns,ctime,ctime_ns;unsigned int unused[2];
};
struct process_stat { long pid,field[25];char state,comm[16]; };
struct directory_info {
  int own,child,meminfo,mounts,stat,status,comm,maps,self,exe,sys,task,fds,dot,parent;
  word own_ino,child_ino,self_ino,exe_ino,status_ino;
};
_Static_assert(sizeof(struct sysinfo64)==112 &&
               __builtin_offsetof(struct sysinfo64,procs)==80 &&
               __builtin_offsetof(struct sysinfo64,mem_unit)==104,"Linux LP64 sysinfo");
_Static_assert(sizeof(struct stat64)==128,"Linux generic stat");

static long call(word nr,word x0,word x1,word x2,word x3,word x4,word x5)
{
  register word a0 asm(UREG("a0"))=x0,a1 asm(UREG("a1"))=x1;
  register word a2 asm(UREG("a2"))=x2,a3 asm(UREG("a3"))=x3;
  register word a4 asm(UREG("a4"))=x4,a5 asm(UREG("a5"))=x5;
  register word a7 asm(UREG("a7"))=nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1),"r"(a2),"r"(a3),
               "r"(a4),"r"(a5),"r"(a7) : "memory");
  return a0;
}
static word length(const char *s) { word n=0;while(s[n])n++;return n; }
static int equal(const void *a,const void *b,word n)
{ const unsigned char *x=a,*y=b;for(word i=0;i<n;i++)if(x[i]!=y[i])return 0;return 1; }
static int same(const char *a,const char *b) { return length(a)==length(b)&&equal(a,b,length(a)); }
static void copy(char *d,const char *s) { while((*d++=*s++)){} }
void *memset(void *p,int c,word n)
{ volatile unsigned char *d=p;while(n--)*d++=c;return p; }
static void decimal(char *out,word value)
{
  char reverse[24];int n=0,i=0;
  do {reverse[n++]='0'+value%10;value/=10;}while(value);
  while(n)out[i++]=reverse[--n];
  out[i]=0;
}
static void print(const char *s) { call(64,1,(word)s,length(s),0,0,0); }
static void __attribute__((noreturn)) quit(int status)
{ call(94,status,0,0,0,0,0);for(;;){} }
static long own,child;
static long expected_pgid,expected_sid;
static const char *group="entry";
static const char *executable;
static char own_path[64],own_number[24],expected_comm[16];
static char text[4096],saved[4096];
static void check(int ok,int line)
{
  if(ok)return;
  char number[24];decimal(number,line);
  print("linux_systemtest: FAIL group=");print(group);print(" line=");print(number);print("\n");
  if(child>0 && call(172,0,0,0,0,0,0)==own) {
    call(129,child,9,0,0,0,0);call(260,child,0,0,0,0,0);
  }
  quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)
static long open_at(int fd,const char *path,int flags)
{ return call(56,fd,(word)path,flags,0,0,0); }
static long open_file(const char *path,int flags)
{ long fd=open_at(CWD,path,flags);CHECK(fd>=0);return fd; }
static void close_fd(long fd) { CHECK(call(57,fd,0,0,0,0,0)==0); }
static long seek(long fd,long offset,int whence) { return call(62,fd,offset,whence,0,0,0); }
static long read_all(long fd,char *out,word capacity)
{
  word used=0;
  for(;;) {
    CHECK(used+1<capacity);
    long n=call(63,fd,(word)(out+used),capacity-used-1,0,0,0);CHECK(n>=0);
    if(!n)break;
    used+=n;
  }
  out[used]=0;return used;
}
static struct timespec64 now(void)
{ struct timespec64 t;CHECK(call(113,1,(word)&t,0,0,0,0)==0);return t; }
static word elapsed_ns(void)
{ struct timespec64 t=now();return (word)t.sec*1000000000UL+t.nsec; }
static void pause_seconds(long seconds)
{
  struct timespec64 req={seconds,0},rem;long rc;
  while((rc=call(101,(word)&req,(word)&rem,0,0,0,0))==-4)req=rem;
  CHECK(rc==0);
}
static word map(word n)
{ long p=call(222,0,n,3,0x22,-1,0);CHECK(p>0 && !(p&(PAGE-1)));return p; }
static void unmap(word p,word n) { CHECK(call(215,p,n,0,0,0,0)==0); }
static void proc_path(char *out,long pid,const char *suffix)
{ copy(out,"/proc/");decimal(out+6,pid);copy(out+length(out),suffix); }
static struct stat64 metadata(long fd)
{ struct stat64 st;CHECK(call(80,fd,(word)&st,0,0,0,0)==0);return st; }
static long integer(const char **cursor)
{
  const char *s=*cursor;int negative=*s=='-';if(negative)s++;
  CHECK(*s>='0'&&*s<='9');word value=0;
  while(*s>='0'&&*s<='9') {
    CHECK(value<=(0x7fffffffffffffffUL-(*s-'0'))/10);value=value*10+*s++-'0';
  }
  *cursor=s;return negative?-(long)value:(long)value;
}
static struct process_stat parse_stat(const char *s)
{
  struct process_stat p;memset(&p,0,sizeof(p));p.pid=integer(&s);CHECK(*s++==' '&&*s++=='(');
  const char *end=0;for(const char *q=s;*q;q++)if(*q==')')end=q;
  CHECK(end && end>s && end-s<16);int n=end-s;
  for(int i=0;i<n;i++)p.comm[i]=s[i];
  p.comm[n]=0;s=end+1;
  CHECK(*s++==' ');p.state=*s++;CHECK(p.state=='R'||p.state=='S'||p.state=='T'||p.state=='Z');
  for(int field=4;field<=24;field++){CHECK(*s++==' ');p.field[field]=integer(&s);}
  CHECK(*s=='\n'||*s==' ');return p;
}
static struct process_stat process(long pid)
{
  char path[64];proc_path(path,pid,"/stat");long fd=open_file(path,0);
  read_all(fd,text,sizeof(text));close_fd(fd);return parse_stat(text);
}
static void valid_process(const struct process_stat *p,long pid,long ppid)
{
  CHECK(p->pid==pid && p->field[4]==ppid && same(p->comm,expected_comm));
  CHECK(p->field[5]==expected_pgid && p->field[6]==expected_sid &&
        p->field[7]==0 && p->field[8]==-1);
  CHECK(p->field[14]>=0 && p->field[15]>=0 && p->field[18]==20 &&
        p->field[19]==0 && p->field[20]==1);
  CHECK(p->field[22]>=0 && (word)p->field[22]<=elapsed_ns()/10000000UL);
  CHECK(p->field[23]>0 && p->field[24]>0 &&
        (word)p->field[24]*PAGE<=(word)p->field[23]);
}
static word wire_word(const char *p)
{ word result=0;for(int i=7;i>=0;i--)result=result*256+(unsigned char)p[i];return result; }
static struct directory_info scan_directory(long fd,long target,int root)
{
  struct directory_info found;memset(&found,0,sizeof(found));
  char data[128];long previous=seek(fd,0,1);CHECK(previous>=0);
  for(int calls=0;;calls++) {
    CHECK(calls<128);long n=call(61,fd,(word)data,sizeof(data),0,0,0);CHECK(n>=0);
    if(!n)break;
    for(long at=0;at<n;) {
      CHECK(n-at>=24);unsigned size=(unsigned char)data[at+16]|((unsigned char)data[at+17]<<8);
      CHECK(size>=24 && !(size&7) && size<=n-at);
      const char *name=data+at+19;unsigned available=size-19,k=0;
      while(k<available && name[k])k++;
      CHECK(k<available);
      word ino=wire_word(data+at),next=wire_word(data+at+8);unsigned type=(unsigned char)data[at+18];
      CHECK(ino && next>(word)previous);previous=next;
      if(same(name,".")){found.dot++;CHECK(type==4);}
      else if(same(name,"..")){found.parent++;CHECK(type==4);}
      else if(same(name,"meminfo")){found.meminfo++;CHECK(root && type==8);}
      else if(same(name,"mounts")){found.mounts++;CHECK(root && type==8);}
      else if(same(name,"stat")){found.stat++;CHECK(!root && type==8);}
      else if(same(name,"status")){found.status++;found.status_ino=ino;CHECK(!root && type==8);}
      else if(same(name,"comm")){found.comm++;CHECK(!root && type==8);}
      else if(same(name,"maps")){found.maps++;CHECK(!root && type==8);}
      else if(same(name,"self")){found.self++;found.self_ino=ino;CHECK(root && type==10);}
      else if(same(name,"exe")){found.exe++;found.exe_ino=ino;CHECK(!root && type==10);}
      else if(same(name,"sys")){found.sys++;CHECK(root && type==4);}
      else if(same(name,"task")){found.task++;CHECK(!root && type==4);}
      else if(same(name,"fd")){found.fds++;CHECK(!root && type==4);}
      else {
        const char *end=name;long pid=integer(&end);CHECK(root && !*end && pid>0 && type==4);
        if(pid==own){found.own++;found.own_ino=ino;}
        if(pid==target){found.child++;found.child_ino=ino;}
      }
      at+=size;
    }
    CHECK(seek(fd,0,1)==previous);
  }
  CHECK(found.dot==1 && found.parent==1);
  if(root)CHECK(found.meminfo==1 && found.mounts==1 && found.self==1 && found.sys==1);
  else CHECK(found.stat==1 && found.status==1 && found.comm==1 && found.maps==1 && found.exe==1);
  return found;
}

static const char *
status_field(const char *body,const char *label)
{
  word n=length(label);
  for (const char *line=body; *line;) {
    const char *end=line;
    while (*end && *end!='\n') end++;
    if ((word)(end-line)>=n && equal(line,label,n)) return line+n;
    line=*end ? end+1 : end;
  }
  CHECK(0);
  return "";
}

static void expect_link(long directory,const char *name,const char *expected)
{
  char actual[128];memset(actual,0x5a,sizeof(actual));word n=length(expected);
  CHECK(n<sizeof(actual));
  CHECK(call(78,directory,(word)name,(word)actual,sizeof(actual),0,0)==(long)n);
  CHECK(equal(actual,expected,n) && actual[n]==0x5a); // readlink does not append NUL.
}
static struct sysinfo64 system_info(void)
{
  struct {word before;struct sysinfo64 info;word after;} guarded;
  memset(&guarded,0xa5,sizeof(guarded));guarded.before=guarded.after=GUARD;
  struct timespec64 before=now();CHECK(call(179,(word)&guarded.info,0,0,0,0,0)==0);
  struct timespec64 after=now();struct sysinfo64 s=guarded.info;
  CHECK(guarded.before==GUARD && guarded.after==GUARD);
  CHECK(s.uptime>=before.sec && s.uptime<=after.sec+1 && s.mem_unit==PAGE);
  CHECK(s.totalram>0 && s.freeram<s.totalram && s.procs>0 && s.bufferram<=s.totalram-s.freeram);
  CHECK(!s.sharedram && !s.totalswap && !s.freeswap && !s.totalhigh && !s.freehigh);
  CHECK(!s.pad && !s.pad2 && !s.tail);return s;
}
static word memfield(const char *s,const char *name)
{
  word n=length(name);int seen=0;word value=0;
  while(*s) {
    const char *line=s;while(*s && *s!='\n')s++;const char *end=s;if(*s)s++;
    if(end-line>(long)n && equal(line,name,n) && line[n]==':') {
      line+=n+1;while(*line==' '||*line=='\t')line++;
      long number=integer(&line);CHECK(number>=0);while(*line==' ')line++;
      CHECK(end-line==2 && equal(line,"kB",2));value=number;seen++;
    }
  }
  CHECK(seen==1);return value;
}

static void proc_tests(void)
{
  group="proc";long fd=open_file("/proc",DIRECTORY);struct stat64 root=metadata(fd);
  CHECK((root.mode&0177777)==0040555 && !root.uid && !root.gid);
  CHECK(call(61,fd,(word)text,1,0,0,0)==-22 && seek(fd,0,1)==0);
  CHECK(call(61,fd,~0UL,128,0,0,0)==-14 && seek(fd,0,1)==0);
  CHECK(call(63,fd,(word)text,1,0,0,0)==-21);
  struct directory_info list=scan_directory(fd,0,1);
  CHECK(list.own==1 && list.meminfo==1 && list.mounts==1 && !list.stat && list.self==1 && !list.exe);
  expect_link(fd,"self",own_number);expect_link(CWD,"/proc/self",own_number);
  struct stat64 link;
  CHECK(call(79,fd,(word)"self",(word)&link,0x100,0,0)==0);
  CHECK((link.mode&0170000)==0120000 && link.ino==list.self_ino && link.dev==root.dev);
  long pidfd=open_at(fd,own_number,DIRECTORY);CHECK(pidfd>=0);
  struct stat64 directory=metadata(pidfd);
  CHECK(directory.ino==list.own_ino && directory.dev==root.dev && (directory.mode&0177777)==0040555);
  struct directory_info files=scan_directory(pidfd,0,0);
  CHECK(files.stat==1 && !files.meminfo && !files.mounts && !files.self && files.exe==1 && files.task==1 && files.fds==1);
  char expected_exe[128];word path_length=length(executable);
  CHECK(path_length<sizeof(expected_exe));
  if(executable[0]=='/')copy(expected_exe,executable);
  else {
    CHECK(call(17,(word)expected_exe,sizeof(expected_exe),0,0,0,0)>0);
    word prefix=length(expected_exe);
    CHECK(prefix>0 && prefix+path_length+1<sizeof(expected_exe));
    if(expected_exe[prefix-1]!='/')expected_exe[prefix++]='/';
    copy(expected_exe+prefix,executable);
  }
  expect_link(pidfd,"exe",expected_exe);expect_link(CWD,"/proc/self/exe",expected_exe);
  CHECK(call(79,pidfd,(word)"exe",(word)&link,0x100,0,0)==0);
  CHECK((link.mode&0170000)==0120000 && link.ino==files.exe_ino && link.dev==root.dev);
  long statfd=open_at(pidfd,"stat",0);CHECK(statfd>=0);struct stat64 st=metadata(statfd);
  CHECK((st.mode&0177777)==0100444 && st.dev==root.dev && st.size>0);
  CHECK(call(61,statfd,(word)text,sizeof(text),0,0,0)==-20);
  CHECK(call(63,statfd,~0UL,1,0,0,0)==-14 && seek(statfd,0,1)==0);
  long n=read_all(statfd,text,sizeof(text));CHECK(n==st.size);
  struct process_stat self=parse_stat(text);valid_process(&self,own,call(173,0,0,0,0,0,0));
  CHECK(self.state=='R');
  long statusfd=open_at(pidfd,"status",0);
  CHECK(statusfd>=0);
  struct stat64 status=metadata(statusfd);
  CHECK(status.ino==files.status_ino && status.ino!=st.ino && status.dev==root.dev &&
        (status.mode&0177777)==0100444);
  CHECK(read_all(statusfd,text,sizeof(text))==status.size);
  const char *value=status_field(text,"Tgid:\t");
  CHECK(integer(&value)==own && *value=='\n');
  value=status_field(text,"Pid:\t");
  CHECK(integer(&value)==own && *value=='\n');
  value=status_field(text,"PPid:\t");
  CHECK(integer(&value)==self.field[4] && *value=='\n');
  value=status_field(text,"Threads:\t");
  CHECK(integer(&value)==self.field[20] && *value=='\n');
  CHECK(equal(status_field(text,"Uid:\t"),"0\t0\t0\t0\n",8));
  CHECK(equal(status_field(text,"Gid:\t"),"0\t0\t0\t0\n",8));
  long via_self=open_file("/proc/self/status",0);
  CHECK(metadata(via_self).ino==status.ino);
  close_fd(via_self);
  close_fd(statusfd);
  CHECK(open_at(pidfd,"cmdline",0)==-2);
  CHECK(call(79,pidfd,(word)"cmdline",(word)&st,0,0,0)==-2);
  close_fd(statfd);close_fd(pidfd);close_fd(fd);
  char cwd[128];CHECK(call(17,(word)cwd,sizeof(cwd),0,0,0,0)>0);
  CHECK(call(49,(word)"/proc",0,0,0,0,0)==0);
  fd=open_file("meminfo",0);close_fd(fd);
  CHECK(call(49,(word)cwd,0,0,0,0,0)==0);
}

static void memory_tests(void)
{
  group="memory";CHECK(call(179,~0UL,0,0,0,0,0)==-14);
  // Use an unmapped guard to exercise a user range that crosses a real hole.
  word boundary=map(2*PAGE);unmap(boundary+PAGE,PAGE);
  CHECK(call(179,boundary+PAGE-112,0,0,0,0,0)==0);
  CHECK(call(179,boundary+PAGE-56,0,0,0,0,0)==-14);unmap(boundary,PAGE);
  long fd=open_file("/proc/meminfo",0);read_all(fd,text,sizeof(text));
  struct sysinfo64 info=system_info();
  word total=memfield(text,"MemTotal"),free=memfield(text,"MemFree");
  CHECK(total==info.totalram*(info.mem_unit/1024) && free==info.freeram*(info.mem_unit/1024));
  CHECK(memfield(text,"MemAvailable")==free && memfield(text,"Buffers")==info.bufferram*(info.mem_unit/1024));
  CHECK(memfield(text,"Cached")<=total && !memfield(text,"SReclaimable"));
  CHECK(!memfield(text,"SwapTotal") && !memfield(text,"SwapFree") && !memfield(text,"SwapCached") && !memfield(text,"Shmem"));
  close_fd(fd);
  // The optional diagnostic ELF is installed on the private native test disk.
  // Map its first page read-only: exercise real shared-file Cached accounting
  // without creating a file or writing executable/disk contents.
  fd=open_file("/proc/meminfo",0);long snapshot=read_all(fd,saved,sizeof(saved));
  word cached=memfield(saved,"Cached");long program=open_file(executable,0);
  long shared=call(222,0,PAGE,1,1,program,0);CHECK(shared>0);
  CHECK(*(volatile unsigned char *)(word)shared==0x7f);close_fd(program);
  long fresh=open_file("/proc/meminfo",0);read_all(fresh,text,sizeof(text));close_fd(fresh);
  CHECK(memfield(text,"Cached")==cached+PAGE/1024);
  CHECK(seek(fd,0,0)==0 && read_all(fd,text,sizeof(text))==snapshot && equal(text,saved,snapshot));
  unmap(shared,PAGE);fresh=open_file("/proc/meminfo",0);read_all(fresh,text,sizeof(text));close_fd(fresh);
  CHECK(memfield(text,"Cached")==cached);close_fd(fd);
  struct process_stat before=process(own);struct sysinfo64 a=system_info();
  const word pages=16,bytes=pages*PAGE;word allocation=map(bytes);
  for(word i=0;i<bytes;i+=PAGE)*(volatile unsigned char *)(allocation+i)=0x7d;
  struct sysinfo64 b=system_info();struct process_stat during=process(own);
  CHECK(a.totalram==b.totalram && b.freeram+pages<=a.freeram);
  CHECK(during.field[23]>=before.field[23]+(long)bytes && during.field[24]>=before.field[24]+(long)pages);
  unmap(allocation,bytes);struct sysinfo64 c=system_info();struct process_stat after=process(own);
  CHECK(c.totalram==a.totalram && c.freeram>=b.freeram+pages);
  CHECK(after.field[23]==before.field[23] && after.field[24]==before.field[24]);
  // A read snapshot page and file-table slot must be released on final close.
  a=system_info();
  for(int i=0;i<128;i++){fd=open_file("/proc/meminfo",0);CHECK(call(63,fd,(word)text,1,0,0,0)==1);close_fd(fd);}
  b=system_info();CHECK(a.totalram==b.totalram && a.freeram==b.freeram);
}

static void pipe_new(int p[2]) { CHECK(call(59,(word)p,0,0,0,0,0)==0); }
static void put_byte(int fd) { char x='!';CHECK(call(64,fd,(word)&x,1,0,0,0)==1); }
static void get_byte(int fd) { char x=0;CHECK(call(63,fd,(word)&x,1,0,0,0)==1 && x=='!'); }
static void snapshot_tests(void)
{
  group="snapshots";long oldroot=open_file("/proc",DIRECTORY),shared=open_file(own_path,0);
  long size=read_all(shared,saved,sizeof(saved));CHECK(size>24 && seek(shared,0,0)==0);
  long duplicate=call(23,shared,0,0,0,0,0);CHECK(duplicate>=0);
  CHECK(call(63,shared,(word)text,5,0,0,0)==5 && equal(text,saved,5));close_fd(shared);
  int ready[2],gate[2];pipe_new(ready);pipe_new(gate);struct sysinfo64 before=system_info();
  word start=elapsed_ns()/10000000UL;
  child=call(220,17,0,0,0,0,0);CHECK(child>=0);
  if(!child) {
    close_fd(ready[0]);close_fd(gate[1]);
    CHECK(call(63,duplicate,(word)text,7,0,0,0)==7 && equal(text,saved+5,7));
    put_byte(ready[1]);get_byte(gate[0]);
    // The parent closed its last descriptor while this inherited OFD survived.
    CHECK(call(63,duplicate,(word)text,7,0,0,0)==7 && equal(text,saved+12,7));
    close_fd(duplicate);close_fd(ready[1]);close_fd(gate[0]);close_fd(oldroot);quit(0);
  }
  close_fd(ready[1]);close_fd(gate[0]);get_byte(ready[0]);
  CHECK(seek(duplicate,0,1)==12);close_fd(duplicate);
  struct sysinfo64 alive=system_info();CHECK(alive.procs==before.procs+1);
  struct directory_info prior=scan_directory(oldroot,child,1);CHECK(prior.own==1 && !prior.child);
  long live=open_file("/proc",DIRECTORY);struct directory_info list=scan_directory(live,child,1);CHECK(list.child==1);
  char path[64];proc_path(path,child,"/stat");long held=open_file(path,0);
  long n=read_all(held,saved,sizeof(saved));struct process_stat snapshot=parse_stat(saved);
  valid_process(&snapshot,child,own);CHECK((word)snapshot.field[22]>=start);
  CHECK(call(155,child,0,0,0,0,0)==snapshot.field[5]);
  CHECK(call(156,child,0,0,0,0,0)==snapshot.field[6]);
  put_byte(gate[1]);close_fd(gate[1]);close_fd(ready[0]);
  int status=-1;CHECK(call(260,child,(word)&status,0,0,0,0)==child && status==0);
  CHECK(call(155,child,0,0,0,0,0)==-3 && call(156,child,0,0,0,0,0)==-3);
  CHECK(open_at(CWD,path,0)==-2);proc_path(path,child,"");struct stat64 st;
  CHECK(call(79,CWD,(word)path,(word)&st,0,0,0)==-2);
  CHECK(seek(held,0,0)==0 && read_all(held,text,sizeof(text))==n && equal(text,saved,n));
  CHECK(metadata(held).size==n);close_fd(held);
  CHECK(seek(live,0,0)==0);list=scan_directory(live,child,1);CHECK(list.child==1);close_fd(live);
  long fresh=open_file("/proc",DIRECTORY);list=scan_directory(fresh,child,1);CHECK(!list.child);close_fd(fresh);
  close_fd(oldroot);child=0;struct sysinfo64 gone=system_info();CHECK(gone.procs==before.procs);
}

static void load_tests(void)
{
  group="load";struct process_stat first=process(own);word start=elapsed_ns();
  // Stay runnable across at least one 5-second sampling interval, then leave
  // every test process asleep across another. No instantaneous-load shortcut.
  volatile word work=1;
  while(elapsed_ns()-start<6000000000UL)for(int i=0;i<20000;i++)work=work*33+i;
  (void)work;struct sysinfo64 busy=system_info();struct process_stat used=process(own);
  CHECK(used.field[14]+used.field[15]>first.field[14]+first.field[15]);
  for(int i=0;i<3;i++)CHECK(busy.loads[i]>0);
  pause_seconds(6);struct sysinfo64 idle=system_info();
  CHECK(idle.uptime>=busy.uptime+5);
  for(int i=0;i<3;i++)CHECK(idle.loads[i]<busy.loads[i]);
}

static long log_read(void *p,long count) { return call(116,3,(word)p,count,0,0,0); }
static int contains(const char *data,word bytes,const char *needle)
{ word n=length(needle);for(word i=0;i+n<=bytes;i++)if(equal(data+i,needle,n))return 1;return 0; }
static void log_tests(void)
{
  group="klog";long capacity=call(116,10,~0UL,-1,0,0,0);CHECK(capacity>0 && capacity<1024*1024);
  word bytes=((word)capacity*2+64+PAGE-1)&~(word)(PAGE-1),memory=map(bytes);
  char *a=(char *)memory+16,*b=a+capacity+16;
  memset((void *)memory,0x6b,bytes);long n=log_read(a,capacity);CHECK(n>0 && n<=capacity);
  CHECK(log_read(b,capacity)==n && equal(a,b,n)); // Action 3 is non-destructive.
  for(int i=0;i<16;i++)CHECK(a[-16+i]==0x6b && a[n+i]==0x6b);
  char token[96];copy(token,"system-user-output-");decimal(token+length(token),own);
  copy(token+length(token),"-");decimal(token+length(token),elapsed_ns());print(token);print("\n");
  long after=log_read(b,capacity);CHECK(after>0 && !contains(b,after,token));
  CHECK(log_read((void *)~0UL,1)==-14 && log_read((void *)~0UL,0)==0 && log_read(a,-1)==-22);
  CHECK(call(116,4,~0UL,1,0,0,0)==-95); // No clearing or fake success.
  char tail[32];long suffix=log_read(tail,sizeof(tail));CHECK(suffix>0 && suffix<=32);
  after=log_read(b,capacity);CHECK(after>=suffix && equal(tail,b+after-suffix,suffix));
  unmap(memory,bytes);
}

static void readonly_tests(void)
{
  group="readonly";CHECK(open_at(CWD,"/proc/meminfo",1)==-30 && open_at(CWD,own_path,2)==-30);
  long fd=open_file("/proc/meminfo",CLOEXEC);CHECK(call(25,fd,1,0,0,0,0)==1);
  CHECK(call(64,fd,(word)"x",1,0,0,0)==-9);
  CHECK(call(35,CWD,(word)"/proc/meminfo",0,0,0,0)==-30);close_fd(fd);
  CHECK(call(63,fd,(word)text,1,0,0,0)==-9);
  CHECK(open_at(CWD,"/proc/meminfo/",0)==-20);
  CHECK(open_at(CWD,"/proc/meminfo",DIRECTORY)==-20);
  CHECK(open_at(CWD,"/proc/0/stat",0)==-2);
}

static unsigned task_gate;

static void task_worker(void)
{
  CHECK(call(172,0,0,0,0,0,0)==own && call(178,0,0,0,0,0,0)!=own);
  CHECK(call(98,(word)&task_gate,128,0,0,0,0)==0);
  call(93,0,0,0,0,0,0);
  for(;;){}
}

static unsigned task_entries(long fd, const long tids[3])
{
  unsigned seen=0;
  long previous=0;
  CHECK(seek(fd,0,0)==0);
  for(;;) {
    // Two long numeric IDs cannot fit in this buffer. Exercise byte cookies.
    long n=call(61,fd,(word)text,48,0,0,0);CHECK(n>=0);
    if(!n)break;
    for(long at=0;at<n;) {
      CHECK(at+19<n);
      unsigned size=(unsigned char)text[at+16]|((unsigned char)text[at+17]<<8);
      CHECK(size>=24 && at+size<=n && text[at+18]==4);
      long off=previous+size;
      word recorded=0;
      for(int byte=0;byte<8;byte++) recorded|=(word)(unsigned char)text[at+8+byte]<<(8*byte);
      CHECK(recorded==(word)off);
      previous=off;
      const char *name=text+at+19;
      if(!same(name,".") && !same(name,"..")) {
        long id=integer(&name);CHECK(!*name);
        unsigned slot=0;while(slot<3 && tids[slot]!=id)slot++;
        CHECK(slot<3 && !(seen&(1U<<slot)));seen|=1U<<slot;
      }
      at+=size;
    }
    CHECK(seek(fd,0,1)==previous);
  }
  return seen;
}

static void task_tests(void)
{
  group="proc-task";
  own=call(172,0,0,0,0,0,0);CHECK(own>0);
  char task_path[64];proc_path(task_path,own,"/task");
  long tids[3]={own,0,0};
  word stacks[2];
  for(int i=0;i<2;i++) {
    stacks[i]=map(2*PAGE);
    word *sp=(void *)(stacks[i]+2*PAGE-16);
    *sp=(word)task_worker;
    tids[i+1]=system_clone(0x10000|0x800|0x100,(word)sp,0,0,0);
    CHECK(tids[i+1]>0 && tids[i+1]!=own);
  }

  long directory=open_file(task_path,DIRECTORY);
  long via_self=open_file("/proc/self/task",DIRECTORY);
  CHECK(metadata(directory).ino==metadata(via_self).ino);
  CHECK(task_entries(via_self,tids)==7);close_fd(via_self);
  long files[2];char names[2][24];
  word deadline=elapsed_ns()+5000000000UL;
  for(int i=0;i<2;i++) {
    decimal(names[i],tids[i+1]);
    long thread=open_at(directory,names[i],DIRECTORY);CHECK(thread>=0);
    for(;;) {
      files[i]=open_at(thread,"stat",0);CHECK(files[i]>=0);
      CHECK(read_all(files[i],text,sizeof(text))>0);
      struct process_stat stat=parse_stat(text);
      CHECK(stat.pid==tids[i+1] && stat.field[20]==3);
      if(stat.state=='S')break;
      close_fd(files[i]);CHECK(elapsed_ns()<deadline);
      CHECK(call(124,0,0,0,0,0,0)==0);
    }
    close_fd(thread);
  }
  long foreign=call(173,0,0,0,0,0,0);
  char wrong[64];proc_path(wrong,foreign,"/task/");copy(wrong+length(wrong),names[0]);
  CHECK(open_at(CWD,wrong,DIRECTORY)==-2);
  __atomic_store_n(&task_gate,1,__ATOMIC_RELEASE);
  CHECK(call(98,(word)&task_gate,129,2,0,0,0)==2);
  for(int i=0;i<2;i++) {
    for(;;) {
      long fd=open_at(directory,names[i],DIRECTORY);
      if(fd==-2)break;
      CHECK(fd>=0);close_fd(fd);CHECK(elapsed_ns()<deadline);
      CHECK(call(124,0,0,0,0,0,0)==0);
    }
    CHECK(seek(files[i],0,0)==0 && read_all(files[i],text,sizeof(text))>0);
    struct process_stat preserved=parse_stat(text);
    CHECK(preserved.pid==tids[i+1] && preserved.state=='S');
    close_fd(files[i]);unmap(stacks[i],2*PAGE);
  }
  CHECK(task_entries(directory,tids)==7);close_fd(directory);
  directory=open_file(task_path,DIRECTORY);
  CHECK(task_entries(directory,tids)==1);close_fd(directory);
  print("linux_systemtest: PASS proc task TIDs states and snapshot retirement\n");
}

static unsigned fd_entries(long fd, long cookie, unsigned char slots[256])
{
  memset(slots,0,256);
  CHECK(seek(fd,cookie,0)==cookie);
  unsigned count=0;
  for(;;) {
    long n=call(61,fd,(word)text,48,0,0,0);CHECK(n>=0);
    if(!n)break;
    for(long at=0;at<n;) {
      CHECK(at+19<n);
      unsigned size=(unsigned char)text[at+16]|((unsigned char)text[at+17]<<8);
      CHECK(size>=24 && at+size<=n);
      word offset=0;
      for(int byte=0;byte<8;byte++) offset|=(word)(unsigned char)text[at+8+byte]<<(8*byte);
      CHECK(offset>(word)cookie && offset<=258);
      cookie=offset;
      const char *name=text+at+19;
      if(same(name,".") || same(name,"..")) {
        CHECK(text[at+18]==4);
      } else {
        long id=integer(&name);
        CHECK(!*name && id>=0 && id<256 && !slots[id] && text[at+18]==10 && offset==(word)id+3);
        slots[id]=1;count++;
      }
      at+=size;
    }
    CHECK(seek(fd,0,1)>=cookie);
  }
  return count;
}

static void fd_tests(void)
{
  group="proc-fd";
  own=call(172,0,0,0,0,0,0);CHECK(own>0);
  unsigned char slots[256];
  long directory=open_file("/proc/self/fd",DIRECTORY);
  long high=call(25,directory,0,200,0,0,0);CHECK(high==200);
  unsigned observed=fd_entries(directory,0,slots);
  struct stat64 meta=metadata(directory);
  CHECK(meta.size==observed && meta.mode==0040500 && slots[directory] && slots[high]);
  CHECK(fd_entries(directory,high+2,slots)==1 && slots[high]);

  long worker=call(220,17,0,0,0,0,0);CHECK(worker>=0);
  if(!worker) {
    close_fd(high);
    CHECK(fd_entries(directory,0,slots)==observed && slots[high]);
    long local=open_file("/proc/self/fd",DIRECTORY);
    CHECK(fd_entries(local,0,slots)==observed && slots[local] && !slots[high]);
    close_fd(local);quit(0);
  }
  int status=-1;
  CHECK(call(260,worker,(word)&status,0,0,0,0)==worker && status==0);
  close_fd(high);
  CHECK(fd_entries(directory,0,slots)==observed-1 && !slots[high]);
  CHECK(fd_entries(directory,high+2,slots)==0);
  CHECK(call(25,directory,0,high,0,0,0)==high);
  CHECK(fd_entries(directory,high+2,slots)==1 && slots[high]);
  close_fd(high);close_fd(directory);
  print("linux_systemtest: PASS proc fd live slots and inherited directory\n");
}

static word
map_address(const char **cursor)
{
  const char *s = *cursor;
  word result = 0;
  for (; (*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f'); s++) {
    unsigned digit = *s <= '9' ? *s - '0' : *s - 'a' + 10;
    CHECK(result <= (~0UL - digit) / 16);
    result = result * 16 + digit;
  }
  CHECK(s != *cursor);
  *cursor = s;
  return result;
}

static void
map_records(const char *line, word address, word span)
{
  word previous = 0, expected = address;
  while (*line) {
    word start = map_address(&line);
    CHECK(*line++ == '-');
    word end = map_address(&line);
    CHECK(start >= previous && end > start && *line++ == ' ');
    previous = end;
    if (start >= address && start < address + span) {
      CHECK(start == expected && end == start + PAGE);
      CHECK(equal(line, ((start - address) / PAGE) % 2 ? "-w-p " : "rw-p ", 5));
      expected = end;
    }
    while (*line && *line != '\n') line++;
    CHECK(*line++ == '\n');
  }
  CHECK(expected == address + span);
}

static void
maps_tests(void)
{
  group = "proc-maps";
  static char before[3 * PAGE], after[3 * PAGE];
  const word span = 160 * PAGE;
  word address = map(span);
  for (word offset = PAGE; offset < span; offset += 2 * PAGE)
    CHECK(call(226, address + offset, PAGE, 2, 0, 0, 0) == 0);
  long fd = open_file("/proc/self/maps", 0);
  struct stat64 st = metadata(fd);
  CHECK((st.mode & 0177777) == 0100444 && st.size == 0);
  CHECK(seek(fd, 0, 2) == -22);
  CHECK(call(63, fd, ~0UL, 1, 0, 0, 0) == -14 && seek(fd, 0, 1) == 0);
  long length = read_all(fd, before, sizeof(before));
  CHECK(length > PAGE);
  map_records(before, address, span);
  long duplicate = call(23, fd, 0, 0, 0, 0, 0);
  CHECK(duplicate >= 0 && seek(duplicate, PAGE - 11, 0) == PAGE - 11);
  CHECK(call(63, fd, (word)after, 63, 0, 0, 0) == 63);
  CHECK(equal(after, before + PAGE - 11, 63) && seek(duplicate, 0, 1) == PAGE + 52);
  close_fd(duplicate);
  unmap(address, span);
  CHECK(seek(fd, 0, 0) == 0);
  CHECK(read_all(fd, after, sizeof(after)) == length && equal(before, after, length));
  close_fd(fd);
  fd = open_file("/proc/self/maps", 0);
  CHECK(read_all(fd, after, sizeof(after)) < PAGE);
  close_fd(fd);
  char foreign[64];
  proc_path(foreign, call(173, 0, 0, 0, 0, 0, 0), "/maps");
  CHECK(open_at(CWD, foreign, 0) == -13);
  print("linux_systemtest: PASS proc maps snapshot permissions offsets and release\n");
}

void __attribute__((noreturn)) system_entry(word *stack)
{
  if(stack[0]==2 && same((char *)stack[2],"proc-fd")) {
    fd_tests();quit(0);
  }
  if (stack[0] == 2 && same((char *)stack[2], "proc-maps")) {
    maps_tests();quit(0);
  }
  if (stack[0] == 2 && same((char *)stack[2], "proc-maps-fd")) {
    group = "proc-maps-fd";
    long dir = open_file("/proc/self", DIRECTORY);
    CHECK(scan_directory(dir, 0, 0).fds == 1);
    close_fd(dir);
    maps_tests();fd_tests();quit(0);
  }
  if(stack[0]==2 && same((char *)stack[2],"proc-task")) {
    task_tests();quit(0);
  }
  CHECK(stack[0]==1);own=call(172,0,0,0,0,0,0);CHECK(own>0);
  struct process_stat inherited=process(call(173,0,0,0,0,0,0));
  expected_pgid=inherited.field[5];expected_sid=inherited.field[6];
  CHECK(expected_pgid>0 && expected_sid>0);
  CHECK(call(155,0,0,0,0,0,0)==expected_pgid && call(156,0,0,0,0,0,0)==expected_sid);
  CHECK(call(155,-1,0,0,0,0,0)==-3 && call(156,-1,0,0,0,0,0)==-3);
  decimal(own_number,own);proc_path(own_path,own,"/stat");
  executable=(char *)stack[1];
  const char *name=executable;for(const char *p=name;*p;p++)if(*p=='/')name=p+1;
  int n=0;while(name[n]&&n<15){expected_comm[n]=name[n];n++;}expected_comm[n]=0;
  proc_tests();memory_tests();snapshot_tests();load_tests();log_tests();readonly_tests();task_tests();fd_tests();
  print("linux_systemtest: PASS proc snapshots sysinfo meminfo load klog readonly\n");quit(0);
}

// Linux exec errno, bounded shebang and lifecycle probe; no libc.
// Modes separate ordinary errors, script rewriting and real-memory exhaustion.
#include "syscall_arch.h"
#include "kernel/param.h"
typedef unsigned long word;
#define PAGE 4096UL
#define CWD (-100)
#define BIT(n) (1UL << ((n)-1))
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a0,$sp\n b execerr_entry\n");
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail execerr_entry\n");
#endif
static long call(word n,word x,word y,word z,word a,word b,word c)
{
  register word a0 asm(UREG("a0"))=x,a1 asm(UREG("a1"))=y;
  register word a2 asm(UREG("a2"))=z,a3 asm(UREG("a3"))=a;
  register word a4 asm(UREG("a4"))=b,a5 asm(UREG("a5"))=c;
  register word a7 asm(UREG("a7"))=n;
  asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7):"memory");
  return a0;
}
static word length(const char *s){word n=0;while(s[n])n++;return n;}
static void copy(char *d,const char *s){while((*d++=*s++)){} }
static int equal(const char *a,const char *b){while(*a&&*a==*b){a++;b++;}return *a==*b;}
static void print(const char *s){call(64,1,(word)s,length(s),0,0,0);}
static int number(char *s,word n)
{char r[24];int k=0,i=0;do{r[k++]='0'+n%10;n/=10;}while(n);while(k)s[i++]=r[--k];s[i]=0;return i;}
static int decimal(const char *s){int n=0;while(*s){if(*s<'0'||*s>'9')return -1;n=n*10+*s++-'0';if(n>=NOFILE)return -1;}return n;}
static void __attribute__((noreturn)) quit(int s){call(94,s,0,0,0,0,0);for(;;){} }
static char directory[64], paths[21][96], self[MAXPATH];
static long owner,fixture_owner,keep,closed;
static int files,created;
static volatile word *marker;
static const char *phase="setup";
static void cleanup(void)
{
  if(created && fixture_owner==call(172,0,0,0,0,0,0)) {
    for(int i=0;i<files;i++)call(35,CWD,(word)paths[i],0,0,0,0);
    call(35,CWD,(word)directory,0x200,0,0,0);
  }
}
static void check(int ok,int line)
{
  if(ok)return;
  char text[24];number(text,line);print("linux_execerrtest: FAIL ");
  print(phase);print(" line=");print(text);print("\n");cleanup();quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)
static long pid(void){return call(172,0,0,0,0,0,0);}
static long ctl(int fd,int cmd,word arg){return call(25,fd,cmd,arg,0,0,0);}
static void closefd(int fd){CHECK(call(57,fd,0,0,0,0,0)==0);}
static long map(word bytes){return call(222,0,bytes,3,0x22,~0UL,0);}
static void waitfor(long child)
{int status=-1;CHECK(child>0 && call(260,child,(word)&status,0,0,0,0)==child && status==0);}
static void filetext(int slot,const char *name,const char *text,int mode)
{
  CHECK(slot>=0&&slot<21);copy(paths[slot],directory);copy(paths[slot]+length(directory),"/");
  copy(paths[slot]+length(paths[slot]),name);if(files<=slot)files=slot+1;
  long fd=call(56,CWD,(word)paths[slot],0xc1,mode,0,0);CHECK(fd>=0);
  CHECK(call(64,fd,(word)text,length(text),0,0,0)==(long)length(text));closefd(fd);
}
struct action {word handler,flags,mask;};
static void handler(int sig){(void)sig;}
static void signals(void)
{
  struct action caught={(word)handler,0,BIT(12)},ignored={1,0,0};word blocked=BIT(10);
  CHECK(call(134,10,(word)&caught,0,8,0,0)==0);
  CHECK(call(134,12,(word)&ignored,0,8,0,0)==0);
  CHECK(call(135,2,(word)&blocked,0,8,0,0)==0);
  CHECK(call(129,pid(),10,0,0,0,0)==0);
}
static void signalcheck(int executed)
{
  struct action got={0};word mask=0,pending=0;
  CHECK(call(134,10,0,(word)&got,8,0,0)==0);
  CHECK(got.handler==(executed?0:(word)handler));
  CHECK(got.mask==(executed?0:BIT(12)) && got.flags==0);
  CHECK(call(134,12,0,(word)&got,8,0,0)==0 && got.handler==1);
  CHECK(call(135,2,0,(word)&mask,8,0,0)==0 && mask==BIT(10));
  CHECK(call(136,(word)&pending,8,0,0,0,0)==0 && (pending&BIT(10)));
}
static void preserved(void)
{
  CHECK(pid()==owner && marker[0]==0x12345678UL && marker[PAGE/sizeof(word)-1]==0x87654321UL);
  CHECK(ctl(keep,1,0)==0 && ctl(closed,1,0)==1);
  CHECK(call(62,keep,0,1,0,0,0)==1 && call(62,closed,0,1,0,0,0)==2);
  signalcheck(0);
}
static void failure(const char *label,const char *path,char **argv,char **env,long expected)
{
  phase=label;long rc=call(221,(word)path,(word)argv,(word)env,0,0,0);
  if(rc!=expected){char a[24],b[24];number(a,-rc);number(b,-expected);print("exec errno actual=-");print(a);print(" expected=-");print(b);print("\n");}
  CHECK(rc==expected);preserved();
}
static const char *getenv_value(char **env,const char *key)
{
  for(;*env;env++){word i=0;while(key[i]&&key[i]==(*env)[i])i++;if(!key[i]&&(*env)[i]=='=')return *env+i+1;}
  return 0;
}
static void child_entry(word *initial,char **env)
{
  phase="after-success";
  char **argv=(void *)(initial+1);
  const char *token=getenv_value(env,"TOKEN"),*kept_text=getenv_value(env,"KEEP");
  const char *gone_text=getenv_value(env,"CLOSE"),*writer_text=getenv_value(env,"PIPE");
  const char *mode=getenv_value(env,"EXECERR_MODE"),*original=getenv_value(env,"EXECERR_PATH");
  CHECK(token&&kept_text&&gone_text&&writer_text&&mode&&original&&equal(token," preserved space "));
  int extra=equal(mode,"direct")?0:equal(mode,"optional")?2:equal(mode,"chain4")?4:1;
  CHECK(initial[0]==(word)(3+extra) && equal(argv[0],"/linux_execerrtest"));
  if(equal(mode,"chain4")) {
    char expected[96];copy(expected,original);word n=length(expected);CHECK(n&&expected[n-1]=='0');
    for(int i=1;i<=4;i++){expected[n-1]='4'-i;CHECK(equal(argv[i],expected));}
  } else {
    if(extra==2)CHECK(equal(argv[1],"option with spaces"));
    if(extra)CHECK(equal(argv[extra],original));
  }
  CHECK(equal(argv[1+extra],"tail-one") && equal(argv[2+extra],"tail two") && !argv[3+extra]);
  int kept=decimal(kept_text),gone=decimal(gone_text),writer=decimal(writer_text);
  CHECK(kept>=0&&gone>=0&&writer>=0);
  CHECK(ctl(kept,1,0)==0 && ctl(gone,1,0)==-9 && ctl(writer,1,0)==-9);
  char byte=0;CHECK(call(63,kept,(word)&byte,1,0,0,0)==1&&byte=='b');
  signalcheck(1);
  word *aux=(void *)(env+8); // Seven supplied variables followed by NULL.
  CHECK(env[7]==0);int found=0;
  for(int i=0;i<16 && aux[2*i];i++)if(aux[2*i]==31){CHECK(equal((char *)aux[2*i+1],original));found=1;}
  CHECK(found);quit(0);
}
static void success(const char *target,const char *mode)
{
  phase=mode;int pipes[2];CHECK(call(59,(word)pipes,0x80000,0,0,0,0)==0);
  CHECK(call(62,keep,1,0,0,0,0)==1);
  long child=call(220,17,0,0,0,0,0);CHECK(child>=0);
  if(!child){
    signals();char keepenv[24],closeenv[24],pipeenv[24],modeenv[40],pathenv[144];
    copy(keepenv,"KEEP=");copy(closeenv,"CLOSE=");copy(pipeenv,"PIPE=");
    copy(modeenv,"EXECERR_MODE=");copy(modeenv+13,mode);
    copy(pathenv,"EXECERR_PATH=");copy(pathenv+13,target);
    number(keepenv+5,keep);number(closeenv+6,closed);number(pipeenv+5,pipes[1]);
    char *env[]={"EXECERR_CHILD=1",modeenv,pathenv,keepenv,closeenv,pipeenv,"TOKEN= preserved space ",0};
    char *args[]={"discard-original-argv0","tail-one","tail two",0};
    if(equal(mode,"direct"))args[0]=self;
    call(221,(word)target,(word)args,(word)env,0,0,0);CHECK(0);
  }
  closefd(pipes[1]);waitfor(child);char c;
  // EOF also detects an fd slot cleared without releasing its file reference.
  CHECK(call(63,pipes[0],(word)&c,1,0,0,0)==0);closefd(pipes[0]);
  CHECK(ctl(keep,1,0)==0&&ctl(closed,1,0)==1);
  CHECK(call(62,keep,0,1,0,0,0)==2);CHECK(call(62,keep,1,0,0,0,0)==1);
  preserved();
}
static void errno_tests(void)
{
  char *args[]={self,0},*empty[]={0};
  static char longarg[PAGE+1],longpath[MAXPATH+1];
  for(word i=0;i<PAGE;i++)longarg[i]='a';
  longarg[PAGE]=0;
  for(int i=0;i<MAXPATH;i++)longpath[i]='a';
  longpath[MAXPATH]=0;
  char *many[MAXARG+1];for(int i=0;i<MAXARG;i++)many[i]="arg";many[MAXARG]=0;
  char *badstr[]={(char *)~0UL,0},*large[]={longarg,0};
  for(int repeat=0;repeat<3;repeat++){
    failure("missing","/execerr-absent",args,empty,-2);
    failure("not-directory",paths[4],args,empty,-20);
    failure("non-ELF",paths[0],args,empty,-8);
    failure("script-with-missing-interpreter",paths[2],args,empty,-2);
    failure("no-execute-bit",paths[1],args,empty,-13);
    failure("directory",directory,args,empty,-13);
    failure("bad-path",(char *)~0UL,args,empty,-14);
    failure("bad-argv",self,(char **)~0UL,empty,-14);
    failure("bad-arg",self,badstr,empty,-14);
    failure("bad-envp",self,args,(char **)~0UL,-14);
    failure("bad-env",self,args,badstr,-14);
    failure("long-path",longpath,args,empty,-36);
    failure("long-arg",self,large,empty,-7);
    failure("long-env",self,args,large,-7);
    failure("many-args",self,many,empty,-7);
    failure("many-env",self,args,many,-7);
  }
  // The approved 512 KiB stack admits all individually legal argv/env
  // strings under the existing 31-entry limits, including both sets together.
  // Keep the length/count E2BIG cases above; prove the newly valid large image.
  longarg[PAGE-1]=0;
  char *bigargs[MAXARG],*bigenv[MAXARG];
  bigargs[0]=self;bigargs[1]="large-stack-after";
  for(int i=2;i<MAXARG-1;i++)bigargs[i]=longarg;
  for(int i=0;i<MAXARG-1;i++)bigenv[i]=longarg;
  bigargs[MAXARG-1]=bigenv[MAXARG-1]=0;
  long child=call(220,17,0,0,0,0,0);CHECK(child>=0);
  if(!child){call(221,(word)self,(word)bigargs,(word)bigenv,0,0,0);quit(127);}
  waitfor(child);preserved();
  long memory=map(2*PAGE);CHECK(memory>0);CHECK(call(215,memory+PAGE,PAGE,0,0,0,0)==0);
  char *edge=(char *)(memory+PAGE-length(paths[0])-1);copy(edge,paths[0]);
  failure("NUL-before-hole",edge,args,empty,-8);
  CHECK(call(215,memory,PAGE,0,0,0,0)==0);
  success(self,"direct");
}
// Build only private native fixtures; neither official script nor disk changes.
static void script_fixture(int slot,const char *name,const char *interpreter)
{
  char line[144];copy(line,"#!");copy(line+2,interpreter);copy(line+length(line),"\n");
  filetext(slot,name,line,0755);
}
static void script_tests(void)
{
  char *args[]={"discard-original-argv0","tail",0},*empty[]={0};
  filetext(6,"empty","#! \t\n",0755);
  char line[512];copy(line,"#!/linux_execerrtest ");word n=length(line);
  while(n<sizeof(line)-2)line[n++]='x';
  line[n++]='\n';line[n]=0;filetext(7,"long",line,0755);
  copy(line,"#!");copy(line+2,directory);copy(line+length(line),"/loop\n");filetext(8,"loop",line,0755);
  filetext(9,"optional","#! \t/linux_execerrtest \toption with spaces \t\n",0755);
  script_fixture(10,"bad-interp",paths[0]);script_fixture(11,"denied-interp",paths[1]);
  for(int i=3;i>=0;i--){char name[16];copy(name,"chain");number(name+5,i);script_fixture(12+i,name,i==3?self:paths[13+i]);}
  script_fixture(16,"five",paths[12]);
  copy(line,"#!/linux_execerrtest option with spaces");n=length(line);
  while(n<255)line[n++]=' ';
  line[n++]='\n';line[n]=0;filetext(17,"boundary",line,0755);
  line[255]=' ';line[256]='\n';line[257]=0;filetext(18,"over-boundary",line,0755);
  filetext(19,"no-newline","#!/linux_execerrtest",0755);
  script_fixture(20,"directory-interp",directory);
  for(int repeat=0;repeat<3;repeat++) {
    failure("missing-interpreter",paths[2],args,empty,-2);
    failure("empty-shebang",paths[6],args,empty,-8);
    failure("long-shebang",paths[7],args,empty,-8);
    failure("script-loop",paths[8],args,empty,-40);
    failure("non-ELF-interpreter",paths[10],args,empty,-8);
    failure("denied-interpreter",paths[11],args,empty,-13);
    failure("fifth-script",paths[16],args,empty,-40);
    failure("header-over-boundary",paths[18],args,empty,-8);
    failure("directory-interpreter",paths[20],args,empty,-13);
  }
  char *many[MAXARG];for(int i=0;i<MAXARG-1;i++)many[i]="arg";many[MAXARG-1]=0;
  failure("rewritten-argv-too-large",paths[9],many,empty,-7);
  success(paths[3],"plain");success(paths[9],"optional");success(paths[12],"chain4");
  success(paths[17],"optional");success(paths[19],"plain");
}
static word freepages(void)
{word info[14];CHECK(call(179,(word)info,0,0,0,0,0)==0);return info[5];}
static void oom_tests(void)
{
  phase="OOM";word before=freepages();long child=call(220,17,0,0,0,0,0);CHECK(child>=0);
  if(!child){
    owner=pid();signals();word sizes[]={2*1024*1024UL,64*1024UL,PAGE},total=0;
    for(int s=0;s<3;s++)for(;;){long a=map(sizes[s]);if(a<0){CHECK(a==-12);break;}total+=sizes[s];}
    CHECK(total>32*PAGE);char *args[]={self,0},*env[]={0};
    failure("OOM-input-allocation",self,args,env,-12);quit(0);
  }
  waitfor(child);CHECK(freepages()>=before);preserved();
}
void __attribute__((noreturn)) execerr_entry(word *initial)
{
  char **argv=(void *)(initial+1),**env=argv+initial[0]+1;
  if(initial[0]==MAXARG-1 && equal(argv[1],"large-stack-after")) {
    CHECK(!argv[MAXARG-1] && !env[MAXARG-1]);
    for(int i=2;i<MAXARG-1;i++){CHECK(length(argv[i])==PAGE-1);for(word j=0;j<PAGE-1;j++)CHECK(argv[i][j]=='a');}
    for(int i=0;i<MAXARG-1;i++){CHECK(length(env[i])==PAGE-1);for(word j=0;j<PAGE-1;j++)CHECK(env[i][j]=='a');}
    quit(0);
  }
  if(getenv_value(env,"EXECERR_CHILD"))child_entry(initial,env);
  CHECK(initial[0]==2 && (equal(argv[1],"errno")||equal(argv[1],"script")||equal(argv[1],"oom")));
  // Install the optional ELF at this stable test path; no official file changes.
  copy(self,"/linux_execerrtest");fixture_owner=owner=pid();copy(directory,"/execerr-");number(directory+9,owner);
  CHECK(call(34,CWD,(word)directory,0700,0,0,0)==0);created=1;
  filetext(0,"text","not an ELF\n",0755);filetext(1,"denied","#!/linux_execerrtest\n",0644);
  filetext(2,"missing","#!/no-such-interpreter\n",0755);
  filetext(3,"script","#!/linux_execerrtest\n",0755);
  copy(paths[4],paths[0]);copy(paths[4]+length(paths[4]),"/child");
  // Keep the descriptor contents independent of the executable fixtures.
  filetext(5,"fd","abc",0600);
  keep=call(56,CWD,(word)paths[5],0,0,0,0);closed=call(56,CWD,(word)paths[5],0x80000,0,0,0);
  CHECK(keep>=0&&closed>=0&&call(62,keep,1,0,0,0,0)==1&&call(62,closed,2,0,0,0,0)==2);
  long m=map(PAGE);CHECK(m>0);marker=(void *)m;marker[0]=0x12345678;marker[PAGE/sizeof(word)-1]=0x87654321;
  signals();preserved();
  if(equal(argv[1],"errno"))errno_tests();else if(equal(argv[1],"script"))script_tests();else oom_tests();
  closefd(keep);closefd(closed);CHECK(call(215,(word)marker,PAGE,0,0,0,0)==0);
  cleanup();created=0;print("linux_execerrtest: PASS ");print(argv[1]);print("\n");quit(0);
}

#include "syscall_arch.h"
typedef unsigned long word;

// a0/a1 reach C untouched; a2 captures sp before the C prologue changes it.
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n move $a2,$sp\n b entry_check\n");
#else
__asm__(".global _start\n_start:\n mv a2,sp\n tail entry_check\n");
#endif
extern char _start[];
const char entry_interp_path[] __attribute__((section(".interp"),aligned(1),used)) = "/entryinterp";
static volatile word marker = 73;

static long call(word n,word x,word y,word z)
{
  register word a0 asm(UREG("a0"))=x,a1 asm(UREG("a1"))=y;
  register word a2 asm(UREG("a2"))=z,a7 asm(UREG("a7"))=n;
  asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a7):"memory");
  return a0;
}
static int personality(void)
{
  volatile unsigned char *ident=(void *)0x10000;
  return ident[7]==0xff ? ident[8] : 0;
}
static void __attribute__((noreturn)) quit(int code)
{ call(personality()==1?2:93,code,0,0); for(;;){} }
static void check(int ok,int line)
{
  if(ok)return;
  char out[]="linux_entrytest: FAIL line=000\n";
  out[27]='0'+line/100;out[28]='0'+line/10%10;out[29]='0'+line%10;
  call(personality()==1?16:64,1,(word)out,sizeof(out)-1);
  quit(1);
}
#define CHECK(x) check(!!(x),__LINE__)
static int equal(const char *a,const char *b)
{ while(*a && *a==*b){a++;b++;} return *a==*b; }
static void path(char *out,const char *dir,const char *leaf)
{ while(*dir)*out++=*dir++;*out++='/';while((*out++=*leaf++)){} }

void __attribute__((noreturn)) entry_check(word first,word second,word initial_sp)
{
  int kind=personality();
  word *initial=(word *)initial_sp;
  CHECK((initial_sp&15)==0 && kind>=0 && kind<=2);
  word argc=kind?first:initial[0];
  CHECK(argc==4 || argc==5);
  char **argv=kind?(char **)second:(char **)(initial+1);
  if(kind)CHECK(second==initial_sp && first==argc);
  else CHECK(second==0);
  CHECK(argv[argc]==0 && equal(argv[3],"stamp"));
  if(argc==5)CHECK(equal(argv[4],"again"));
  char **env=argv+argc+1;
  word *aux=0,base=0,random=0;
  if(!kind) {
    CHECK(env[0] && equal(env[0],"ENTRY=value") && env[1]==0);
    aux=(word *)(env+2);
    int mask=0,ended=0;
    for(int i=0;i<16;i++) {
      word type=aux[2*i],value=aux[2*i+1];
      if(!type){CHECK(!value);ended=1;break;}
      if(type==3){CHECK(value==0x10040);mask|=1;}
      if(type==4){CHECK(value==56);mask|=2;}
      if(type==5){CHECK(value==3);mask|=4;}
      if(type==6){CHECK(value==4096);mask|=8;}
      if(type==7){base=value;mask|=16;}
      if(type==9){CHECK(value==(word)_start);mask|=32;}
      if(type==25){CHECK(value!=0);random=value;mask|=64;}
      if(type==31){CHECK(equal((char *)value,argv[0]));mask|=128;}
    }
    CHECK(ended && mask==255);
    if(base) {
      // The kernel enters the interpreter with zero; it supplies a real finalizer.
      CHECK(first>=base && first-base<4096);
      CHECK(((word (*)(void))first)()==42);
    } else CHECK(first==0);
  }

  char bad[40];path(bad,argv[2],"bad");
  char *empty[]={0};
  long pid=call(kind==1?11:172,0,0,0);
  CHECK(pid>0 && marker==73);
  marker=91;
  CHECK(call(kind==1?24:221,(word)bad,(word)argv,(word)empty)==(kind==1?-1:-8));
  CHECK(call(kind==1?11:172,0,0,0)==pid && marker==91);
  CHECK((kind?first:initial[0])==argc && argv[argc]==0 && equal(argv[3],"stamp"));
  if(!kind) {
    CHECK(env[0] && equal(env[0],"ENTRY=value") && env[1]==0);
    int found=0;
    for(int i=0;i<16 && aux[2*i];i++)if(aux[2*i]==25)found=aux[2*i+1]==random;
    CHECK(found);
  }
  if(equal(argv[1],"done"))quit(42);
  CHECK(!kind && argc==4);
  char next[40];
  if(equal(argv[1],"again")) {
    const char *s="/linux_entrytest";char *d=next;while((*d++=*s++)){}
  } else {
    CHECK(equal(argv[1],"interp") || equal(argv[1],"native") || equal(argv[1],"private"));
    path(next,argv[2],argv[1]);
  }
  char *args[]={next,"done",argv[2],"stamp","again",0};
  char *nextenv[]={"ENTRY=value",0};
  call(221,(word)next,(word)args,(word)nextenv);
  CHECK(0);
  quit(1);
}

#include "syscall_arch.h"
#include "kernel/types.h"
#include "kernel/param.h"
#include "kernel/fs.h"
typedef unsigned long word;
#define PAGE 4096UL
#define MAXIMUM 0x7fffffffffffffffUL
#if defined(__loongarch__)
#define TOP (1UL<<46)
__asm__(".global _start\n_start:\n move $a0,$sp\n b pread_entry\n");
#else
#define TOP (1UL<<38)
__asm__(".global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp,__global_pointer$\n .option pop\n mv a0,sp\n tail pread_entry\n");
#endif
static long call(word n,word a,word b,word c,word d,word e,word f)
{
  register word a0 asm(UREG("a0"))=a,a1 asm(UREG("a1"))=b,a2 asm(UREG("a2"))=c;
  register word a3 asm(UREG("a3"))=d,a4 asm(UREG("a4"))=e,a5 asm(UREG("a5"))=f;
  register word a7 asm(UREG("a7"))=n;
  asm volatile(USER_SYSCALL:"+r"(a0):"r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a7):"memory");
  return a0;
}
static word length(const char *s){word n=0;while(s[n])n++;return n;}
static void copy(char *d,const char *s){while((*d++=*s++)){}}
static void print(const char *s){call(64,1,(word)s,length(s),0,0,0);}
static void __attribute__((noreturn)) quit(int n){call(94,n,0,0,0,0,0);for(;;){}}
static void check(int ok,int line)
{if(ok)return;char n[20];int k=0;do{n[k++]='0'+line%10;line/=10;}while(line);print("linux_preadtest: FAIL line=");while(k)call(64,1,(word)&n[--k],1,0,0,0);print("\n");quit(1);}
#define CHECK(x) check(!!(x),__LINE__)
static unsigned char data[3*PAGE],buffer[3*PAGE];
static unsigned char pattern(word at){return (at*13+7)&255;}
static long openfile(const char *p,int flags){return call(56,-100,(word)p,flags,0666,0,0);}
static void closefile(long fd){CHECK(call(57,fd,0,0,0,0,0)==0);}
static long seek(long fd,long at,int whence){return call(62,fd,at,whence,0,0,0);}
static long preadfile(long fd,void *b,word n,word at){return call(67,fd,(word)b,n,at,0,0);}
static long pwritefile(long fd,const void *b,word n,word at){return call(68,fd,(word)b,n,at,0,0);}
static long forkchild(void){return call(220,17,0,0,0,0,0);}
static void waitfor(long pid){int s=-1;CHECK(pid>0&&call(260,pid,(word)&s,0,0,0,0)==pid&&s==0);}
struct iovec {word base,len;};
static void scalar(long fd,const char *path)
{
  CHECK(seek(fd,17,0)==17);
  long alias=call(23,fd,0,0,0,0,0);CHECK(alias>=0);
  CHECK(preadfile(fd,buffer,16,3)==16);
  for(int i=0;i<16;i++)CHECK(buffer[i]==pattern(i+3));
  CHECK(seek(fd,0,1)==17&&seek(alias,0,1)==17);
  CHECK(call(63,alias,(word)buffer,1,0,0,0)==1&&buffer[0]==pattern(17));
  CHECK(seek(fd,0,1)==18);
  CHECK(preadfile(-1,buffer,1,0)==-9);
  long only_write=openfile(path,1);CHECK(only_write>=0&&preadfile(only_write,buffer,1,0)==-9);closefile(only_write);
  only_write=openfile(path,1);CHECK(only_write>=0&&pwritefile(only_write,data+20,1,20)==1);closefile(only_write);
  CHECK(preadfile(fd,buffer,1,20)==1&&buffer[0]==pattern(20));
  CHECK(preadfile(fd,(void *)(~0UL-8),16,0)==-14);
  CHECK(preadfile(fd,(void *)TOP,4,0)==-14&&seek(fd,0,1)==18);
  CHECK(preadfile(fd,buffer,0,0)==0&&preadfile(fd,buffer,1,~0UL)==-22);
  CHECK(preadfile(fd,buffer,1,1UL<<63)==-22&&seek(fd,0,1)==18);
  CHECK(pwritefile(-1,data,1,0)==-9);
  CHECK(pwritefile(fd,"changed",7,64)==7&&seek(fd,0,1)==18);
  CHECK(preadfile(fd,buffer,7,64)==7&&seek(fd,0,1)==18);
  for(int i=0;i<7;i++)CHECK(buffer[i]=="changed"[i]);
  CHECK(pwritefile(fd,data+64,7,64)==7&&seek(fd,0,1)==18);
  CHECK(pwritefile(fd,(void *)TOP,4,0)==-14&&seek(fd,0,1)==18);
  CHECK(pwritefile(fd,data,1,~0UL)==-22&&seek(fd,0,1)==18);
  CHECK(pwritefile(fd,data,1,3*PAGE+1)==-22&&seek(fd,0,1)==18);
  CHECK(pwritefile(fd,data,0,0)==0&&seek(fd,0,1)==18);
  CHECK(preadfile(fd,buffer,~0UL,0)==3*PAGE&&seek(fd,0,1)==18);
  CHECK(preadfile(fd,buffer,10,3*PAGE-3)==3);
  for(int i=0;i<3;i++)CHECK(buffer[i]==pattern(3*PAGE-3+i));
  word memory=call(222,0,2*PAGE,3,0x22,~0UL,0);CHECK(memory<(word)-4095);
  CHECK(call(226,memory+PAGE,PAGE,0,0,0,0)==0);
  CHECK(preadfile(fd,(void *)(memory+PAGE-4),8,0)==4);
  for(int i=0;i<4;i++)CHECK(*(unsigned char *)(memory+PAGE-4+i)==pattern(i));
  CHECK(seek(fd,0,1)==18&&call(215,memory,2*PAGE,0,0,0,0)==0);
  closefile(alias);
}
static void positioned_vectors(long fd)
{
  struct iovec input[] = {{(word)buffer, 3}, {0, 0}, {(word)(buffer + 8), 4}};
  struct iovec output[] = {{(word)"abc", 3}, {(word)"DEFG", 4}};
  long alias = call(23, fd, 0, 0, 0, 0, 0);
  CHECK(alias >= 0 && seek(fd, 29, 0) == 29);
  CHECK(call(70, alias, (word)output, 2, 5, ~0UL, 0) == 7);
  CHECK(call(69, fd, (word)input, 3, 5, ~0UL, 0) == 7);
  for (int i = 0; i < 3; i++) CHECK(buffer[i] == "abc"[i]);
  for (int i = 0; i < 4; i++) CHECK(buffer[8 + i] == "DEFG"[i]);
  CHECK(seek(alias, 0, 1) == 29);
  CHECK(pwritefile(alias, data + 5, 7, 5) == 7);

  CHECK(call(286, alias, (word)input, 3, 5, ~0UL, 0) == 7);
  CHECK(buffer[0] == pattern(5) && buffer[11] == pattern(11));
  CHECK(seek(fd, 0, 1) == 29);
  CHECK(call(287, alias, (word)output, 2, -1, 0, 0) == 7);
  CHECK(seek(fd, 0, 1) == 36);
  CHECK(call(286, fd, (word)input, 3, -1, 0, 0) == 7);
  CHECK(buffer[0] == pattern(36) && buffer[11] == pattern(42));
  CHECK(seek(alias, 0, 1) == 43);
  CHECK(call(287, fd, (word)output, 2, 5, 0, -1) == -95);
  CHECK(call(286, alias, (word)input, 3, -1, 0, 8) == -95);
  CHECK(call(286, fd, (word)input, 3, -2, 0, 0) == -22);
  CHECK(preadfile(fd, buffer, 1, 29) == 1 && buffer[0] == 'a');
  CHECK(preadfile(fd, buffer, 1, 5) == 1 && buffer[0] == pattern(5));
  CHECK(seek(alias, 0, 1) == 43);
  CHECK(pwritefile(fd, data + 29, 7, 29) == 7 && seek(fd, 29, 0) == 29);

  // A range outside the address space fails during vector import. An
  // inaccessible mapped page instead faults when its segment is consumed.
  input[2].base = TOP;
  CHECK(call(69, fd, (word)input, 3, 5, 0, 0) == -14);
  word guard = call(222, 0, PAGE, 0, 0x22, ~0UL, 0);
  CHECK(guard < (word)-4095);
  input[2].base = guard;
  CHECK(call(69, fd, (word)input, 3, 5, 0, 0) == 3);
  CHECK(call(69, fd, (word)input, 3, 0x100000005UL, 0, 0) == 0);
  CHECK(call(69, fd, (word)input, 3, MAXIMUM, 0, 0) == -22);
  output[1].base = TOP;
  CHECK(call(70, fd, (word)output, 2, 5, 0, 0) == -14);
  output[1].base = guard;
  CHECK(call(70, fd, (word)output, 2, 5, 0, 0) == 3);
  CHECK(call(215, guard, PAGE, 0, 0, 0, 0) == 0);
  CHECK(pwritefile(alias, data + 5, 3, 5) == 3);
  CHECK(seek(fd, 0, 1) == 29);
  closefile(alias);
}
static void large_positions(long fd)
{
  const word positions[]={0x7fffffffUL,0x80000000UL,0xffffffffUL,0x100000001UL,0x1ffffffffUL,MAXIMUM};
  struct iovec v={(word)buffer,8};
  for(unsigned i=0;i<sizeof(positions)/sizeof(positions[0]);i++){
    word p=positions[i];CHECK(seek(fd,p,0)==(long)p&&seek(fd,0,1)==(long)p);
    CHECK(call(63,fd,(word)buffer,8,0,0,0)==0&&seek(fd,0,1)==(long)p);
    CHECK(call(65,fd,(word)&v,1,0,0,0)==0&&seek(fd,0,1)==(long)p);
    CHECK(preadfile(fd,buffer,8,p)==0&&seek(fd,0,1)==(long)p);
    CHECK(preadfile(fd,buffer,4,0)==4&&buffer[0]==pattern(0)&&seek(fd,0,1)==(long)p);
    CHECK(call(64,fd,(word)data,1,0,0,0)==-22&&seek(fd,0,1)==(long)p);
    CHECK(call(66,fd,(word)&v,1,0,0,0)==-22&&seek(fd,0,1)==(long)p);
  }
  CHECK(seek(fd,1,1)==-75&&seek(fd,0,1)==(long)MAXIMUM);
  CHECK(seek(fd,MAXIMUM,2)==-75&&seek(fd,0,1)==(long)MAXIMUM);
  CHECK(seek(fd,(long)(1UL<<63),1)==-22&&seek(fd,0,1)==(long)MAXIMUM);
  CHECK(seek(fd,-1,0)==-22&&seek(fd,0,1)==(long)MAXIMUM);
  CHECK(seek(fd,-(long)MAXIMUM,1)==0);
  CHECK(seek(fd,-3,2)==3*PAGE-3);
  CHECK(seek(fd,-(long)(3*PAGE+1),2)==-22&&seek(fd,0,1)==3*PAGE-3);
  CHECK(seek(fd,0,2)==3*PAGE); // Rejected writes did not create holes or extend.
}
static void concurrent_position(long fd)
{
  CHECK(seek(fd,0,0)==0);
  int gate[2];CHECK(call(59,(word)gate,0,0,0,0,0)==0);
  long child=forkchild();CHECK(child>=0);
  if(!child){
    closefile(gate[1]);unsigned char ready;
    CHECK(call(63,gate[0],(word)&ready,1,0,0,0)==1);closefile(gate[0]);
    for(int i=0;i<512;i++){
      CHECK(call(63,fd,(word)buffer,8,0,0,0)==8);
      for(int j=0;j<8;j++)CHECK(buffer[j]==pattern(8*i+j));
    }
    quit(0);
  }
  closefile(gate[0]);CHECK(call(64,gate[1],(word)"g",1,0,0,0)==1);closefile(gate[1]);
  for(int i=0;i<512;i++){
    word at=PAGE+(i%97);CHECK(preadfile(fd,buffer,32,at)==32);
    for(int j=0;j<32;j++)CHECK(buffer[j]==pattern(at+j));
  }
  waitfor(child);CHECK(seek(fd,0,1)==PAGE);
}
static void backend_edges(const char *directory)
{
  int pipefd[2];CHECK(call(59,(word)pipefd,0,0,0,0,0)==0);
  CHECK(call(82,pipefd[0],0,0,0,0,0)==-22&&call(83,pipefd[1],0,0,0,0,0)==-22);
  CHECK(preadfile(pipefd[0],buffer,1,0)==-29&&preadfile(pipefd[0],buffer,0,0)==-29);
  CHECK(call(69,pipefd[0],0,0,0,0,0)==-29 && call(70,pipefd[1],0,0,0,0,0)==-29);
  struct iovec stream = {(word)buffer, 1};
  buffer[0] = 'q';
  CHECK(call(287,pipefd[1],(word)&stream,1,0,0,0) == -29);
  CHECK(call(287,pipefd[1],(word)&stream,1,-1,0,0) == 1);
  buffer[0] = 0;
  CHECK(call(286,pipefd[0],(word)&stream,1,-1,0,0) == 1 && buffer[0] == 'q');
  CHECK(preadfile(pipefd[1],buffer,1,0)==-9);closefile(pipefd[0]);closefile(pipefd[1]);
  long fd=openfile(directory,0x10000);CHECK(fd>=0);
  CHECK(preadfile(fd,buffer,1,0)==-21);
  CHECK(seek(fd,0x100000001UL,0)==0x100000001UL);
  CHECK(call(61,fd,(word)buffer,sizeof(buffer),0,0,0)==-22&&seek(fd,0,1)==0x100000001UL);
  closefile(fd);
  fd=openfile("/musl/busybox",0);CHECK(fd>=0&&seek(fd,37,0)==37);
  CHECK(preadfile(fd,buffer,4,0)==4&&buffer[0]==0x7f&&buffer[1]=='E'&&buffer[2]=='L'&&buffer[3]=='F');
  CHECK(seek(fd,0,1)==37&&preadfile(fd,buffer,8,0x100000001UL)==0&&seek(fd,0,1)==37);
  CHECK(seek(fd,0x100000001UL,0)==0x100000001UL&&call(63,fd,(word)buffer,8,0,0,0)==0);
  closefile(fd);
  fd=openfile("/proc/meminfo",0);CHECK(fd>=0&&seek(fd,3,0)==3);
  CHECK(preadfile(fd,buffer,8,0)==8&&buffer[0]=='M'&&buffer[1]=='e'&&buffer[2]=='m');
  CHECK(seek(fd,0,1)==3&&preadfile(fd,buffer,8,0x100000001UL)==0&&seek(fd,0,1)==3);
  closefile(fd);
}
static void truncate_boundaries(long fd,const char *path)
{
  long ro=openfile(path,0);CHECK(ro>=0);
  CHECK(call(46,ro,0,0,0,0,0)==-22&&call(46,ro,~0UL,0,0,0,0)==-22);
  closefile(ro);
  CHECK(call(46,-1,~0UL,0,0,0,0)==-22);
  CHECK(call(46,fd,MAXFILE*BSIZE+1UL,0,0,0,0)==-27);
  word size=5*PAGE,keep=NDIRECT*BSIZE+37;
  long position=seek(fd,0,1);
  CHECK(call(46,fd,size,0,0,0,0)==0&&seek(fd,0,1)==position);
  CHECK(pwritefile(fd,data,sizeof(data),0)==sizeof(data));
  for(word i=0;i<2*PAGE;i++)buffer[i]=pattern(3*PAGE+i);
  CHECK(pwritefile(fd,buffer,2*PAGE,3*PAGE)==2*PAGE);
  CHECK(call(46,fd,keep,0,0,0,0)==0&&call(46,fd,size,0,0,0,0)==0);
  CHECK(preadfile(fd,buffer,10,keep-5)==10);
  for(int i=0;i<10;i++)CHECK(buffer[i]==(i<5?pattern(keep-5+i):0));
  CHECK(preadfile(fd,buffer,size-keep,keep)==(long)(size-keep));
  for(word i=0;i<size-keep;i++)CHECK(buffer[i]==0);
  CHECK(seek(fd,0,1)==position&&call(46,fd,0,0,0,0,0)==0);
  CHECK(preadfile(fd,buffer,1,0)==0&&seek(fd,0,2)==0);
}
void __attribute__((noreturn)) pread_entry(word *stack)
{
  CHECK(stack[0]==2);const char *directory=(char *)stack[2];char path[MAXPATH];
  CHECK(length(directory)<MAXPATH-8);copy(path,directory);copy(path+length(path),"/data");
  for(word i=0;i<sizeof(data);i++)data[i]=pattern(i);
  long fd=openfile(path,0x242);CHECK(fd>=0);
  CHECK(call(64,fd,(word)data,sizeof(data),0,0,0)==sizeof(data));
  CHECK(call(82,fd,0,0,0,0,0)==0&&call(83,fd,0,0,0,0,0)==0);
  CHECK(call(82,-1,0,0,0,0,0)==-9);
  scalar(fd,path);positioned_vectors(fd);large_positions(fd);concurrent_position(fd);backend_edges(directory);
  CHECK(seek(fd,0,1)==PAGE);
  word mapping=call(222,0,PAGE,1,1,fd,0);CHECK(mapping<(word)-4095);
  CHECK(call(46,fd,128,0,0,0,0)==-16&&call(45,(word)path,128,0,0,0,0)==-16);
  CHECK(call(215,mapping,PAGE,0,0,0,0)==0);
  CHECK(call(46,-1,100,0,0,0,0)==-9&&call(46,fd,~0UL,0,0,0,0)==-22);
  CHECK(call(46,fd,128,0,0,0,0)==0&&seek(fd,0,1)==PAGE);
  CHECK(preadfile(fd,buffer,8,120)==8);
  for(int i=0;i<8;i++)CHECK(buffer[i]==pattern(120+i));
  CHECK(preadfile(fd,buffer,1,128)==0);
  CHECK(call(46,fd,300,0,0,0,0)==0);
  CHECK(preadfile(fd,buffer,172,128)==172);
  for(int i=0;i<172;i++)CHECK(buffer[i]==0);
  CHECK(pwritefile(fd,"Z",1,200)==1&&preadfile(fd,buffer,1,200)==1&&buffer[0]=='Z');
  CHECK(call(45,(word)path,96,0,0,0,0)==0&&seek(fd,0,2)==96);
  CHECK(preadfile(fd,buffer,1,96)==0&&call(45,(word)path,~0UL,0,0,0,0)==-22);
  CHECK(call(45,(word)"/musl/busybox",0,0,0,0,0)==-30);
  long rofd=openfile("/musl/busybox",0);CHECK(rofd>=0&&call(46,rofd,0,0,0,0,0)==-22);
  CHECK(call(46,rofd,~0UL,0,0,0,0)==-22);
  CHECK(call(82,rofd,0,0,0,0,0)==0);closefile(rofd);
  truncate_boundaries(fd,path);
  closefile(fd);CHECK(call(35,-100,(word)path,0,0,0,0)==0);
  print("linux_preadtest: pread/pwrite/truncate/fsync/fdatasync/offsets/dup/fork/EOF/short/EFAULT/limits/backends PASS\n");quit(0);
}

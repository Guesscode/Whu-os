// Independent UnixBench U0 guest supervisor, installed only on its private disk.
#include "user/syscall_arch.h"
#include "kernel/param.h"
#include "kernel/syscall.h"

typedef unsigned long word;
#if defined(__loongarch__)
__asm__(".global _start\n_start:\n bl u0_entry\n");
#define LOADER_DIR "/lib64"
#define LOADER LOADER_DIR "/ld-musl-loongarch-lp64d.so.1"
#else
__asm__(".global _start\n_start:\n .option push\n .option norelax\n"
        " lla gp,__global_pointer$\n .option pop\n tail u0_entry\n");
#define LOADER_DIR "/lib"
#define LOADER LOADER_DIR "/ld-musl-riscv64-sf.so.1"
#endif
#define LIBC_SO "/musl/lib/libc.so"

static long
call(word nr, word x, word y, word z, word w, word v)
{
  register word a0 asm(UREG("a0"))=x, a1 asm(UREG("a1"))=y;
  register word a2 asm(UREG("a2"))=z, a3 asm(UREG("a3"))=w;
  register word a4 asm(UREG("a4"))=v, a5 asm(UREG("a5"))=0, a7 asm(UREG("a7"))=nr;
  asm volatile(USER_SYSCALL : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3),
               "r"(a4), "r"(a5), "r"(a7) : "memory");
  return a0;
}

static char *
copy(char *out, const char *s)
{
  while ((*out = *s++)) out++;
  return out;
}

static char *
number(char *out, long value)
{
  word n = value;
  char digits[24];
  int i=0;
  if (value < 0) { *out++='-'; n=0-n; }
  do { digits[i++]='0'+n%10; n/=10; } while(n);
  while (i) *out++=digits[--i];
  *out=0;
  return out;
}

#include "user/linux_runner_lifecycle.h"

static void __attribute__((noreturn))
finish(int status)
{
  call(LINUX_SYS_exit_group,status,0,0,0,0);
  for (;;) {}
}

static void
put(const char *s)
{
  word size=0;
  while (s[size]) size++;
  while (size) {
    long n=call(LINUX_SYS_write,1,(word)s,size,0,0);
    if (n==-4) continue;
    if (n<=0) finish(125);
    s+=n;
    size-=n;
  }
}

static void
field(const char *label, long value)
{
  char digits[24];
  number(digits,value);
  put(label);
  put(digits);
}

static long
monotonic_ms(void)
{
  long t[2];
  if (call(LINUX_SYS_clock_gettime,1,(word)t,0,0,0)<0) finish(125);
  return t[0]*1000+t[1]/1000000;
}

#ifdef UNIXBENCH_FULL
#include "unixbench-cases.h"  // Generated from the two scripts on this disk.
#include "unixbench-fstime.h"
#include "unixbench-shell.h"
static int case_number,disk_only;
static const char *case_libc;
#ifdef UNIXBENCH_SHELL_RECHECK
static const int shell_recheck=1;
#else
static const int shell_recheck=0;
#endif
static int is_fstime(void) { return case_number>=8 && case_number<=16; }
static int is_shell(void) { return !disk_only && case_number>=17 && case_number<=19; }
#endif

static void
pause_for_observation(void)
{
  long pause[2]={0,100000000};
  long rc=call(LINUX_SYS_nanosleep,(word)pause,0,0,0,0);
  if (rc && rc!=-4) finish(125);
}

// Each original ELF gets its own deadline and raw wait4 record.  A timeout is
// recorded even when SIGKILL succeeds. Continue only after the child is reaped.
static int
run(const char *directory, char **argv, char **env, long budget_ms)
{
  int before[PID_SNAPSHOT_CAPACITY],count;
  if (process_snapshot(before,&count)<0) finish(125);
#ifdef UNIXBENCH_FULL
  put(disk_only?"UB-DISK-BEGIN ":"UB-BEGIN ");put(case_libc);field(" item=",case_number);put(" cwd=");put(directory);
  put(" argv=");
  for (int i=0; argv[i]; i++) { if (i) put(" ");put(argv[i]); }
  put("\n");
  int observation_error=0;
#else
  put("U0-BEGIN "); put(directory); put(" "); put(argv[0]); put(" "); put(argv[1]); put("\n");
#endif
  long started=monotonic_ms();
  long pid=call(LINUX_SYS_clone,17,0,0,0,0);
  if (pid<0) {field("U0-CLONE rc=",pid);put("\n");finish(125);}
  if (!pid) {
    long rc=call(LINUX_SYS_chdir,(word)directory,0,0,0,0);
    if (rc<0) {field("U0-CHDIR rc=",rc);put("\n");finish(126);}
    rc=call(LINUX_SYS_execve,(word)argv[0],(word)argv,(word)env,0,0);
    field("U0-EXEC rc=",rc);put("\n");finish(127);
  }
  int raw=-1,timed_out=0;
  long waited;
  for (;;) {
    waited=call(LINUX_SYS_wait4,pid,(word)&raw,1,0,0);
    if (waited==-4) continue;
    if (waited!=0) break;
    if (monotonic_ms()-started>=budget_ms) {
      timed_out=1;
      long killed=call(LINUX_SYS_kill,pid,9,0,0,0);
      if (killed<0 && killed!=-3) finish(125);
      do { waited=call(LINUX_SYS_wait4,pid,(word)&raw,0,0,0); } while (waited==-4);
      break;
    }
#ifdef UNIXBENCH_FULL
    if (is_fstime() && !observation_error && fstime_observe(pid,argv)) observation_error=1;
    if (!shell_recheck && is_shell() && !observation_error && shell_observe()) observation_error=1;
#endif
    pause_for_observation();
  }
  long elapsed=monotonic_ms()-started;
#ifdef UNIXBENCH_FULL
  // context1's peer and looper's last worker may close after the measured
  // parent. Keep their output inside this item and let init reap them.
  long drain_started=monotonic_ms();
  while (waited==pid && new_processes_closed(before,count)!=0 &&
         monotonic_ms()-drain_started<120000) {
    if (!shell_recheck && is_shell() && !observation_error && shell_observe()) observation_error=1;
    pause_for_observation();
  }
#endif
  int closed=waited==pid && new_processes_closed(before,count)==0 &&
             call(LINUX_SYS_wait4,-1,0,1,0,0)==-10;
#ifdef UNIXBENCH_FULL
  if (closed && is_fstime() && fstime_after_item()) observation_error=1;
  if (closed && is_shell() && shell_end_item(shell_recheck)) observation_error=1;
  put(disk_only?"UB-DISK-END ":"UB-END ");put(case_libc);field(" item=",case_number);
  field(" observe_error=",observation_error);field(" drain_ms=",monotonic_ms()-started-elapsed);
#else
  put("U0-END ");put(directory);put(" ");put(argv[0]);
#endif
  field(" pid=",pid);field(" waited=",waited);field(" raw=",raw);
  field(" elapsed_ms=",elapsed);field(" timeout=",timed_out);
  field(" closed=",closed);put("\n");
  if (!closed) finish(125);
#ifdef UNIXBENCH_FULL
  return raw!=0 || timed_out || observation_error;
#else
  return raw!=0 || timed_out;
#endif
}

void __attribute__((noreturn))
u0_entry(void)
{
#ifndef UNIXBENCH_FULL
  char *programs[]={"./dhry2reg","./whetstone-double","./syscall"};
#endif
  int failed=0;
  for (int i=0;i<2;i++) {
    int musl=i==0;
    char *directory=musl?"/musl":"/glibc";
    char *env[]={musl?"PATH=/musl":"PATH=/glibc", "LC_ALL=C",
                 musl?"LD_LIBRARY_PATH=/musl/lib":"LD_LIBRARY_PATH=/glibc/lib",0};
    if (musl) {
      // The fresh private root has no loader directory or link. Only delete
      // the objects created here, after all observed descendants have closed.
      long made=call(LINUX_SYS_mkdirat,-100,(word)LOADER_DIR,0755,0,0);
      if (made!=0) {field("U0-MKDIR rc=",made);put("\n");finish(125);}
      long linked=call(LINUX_SYS_symlinkat,(word)LIBC_SO,-100,(word)LOADER,0,0);
      if (linked!=0) {field("U0-SYMLINK rc=",linked);put("\n");finish(125);}
    }
#ifdef UNIXBENCH_FULL
    case_libc=directory;
    for (case_number=shell_recheck?17:1;case_number<=(shell_recheck?19:27);case_number++) {
      char **argv=original_argv[i][case_number-1];
      if (case_number==8 && fstime_prepare(directory)) {
        put("UB-PREPARE fstime failed\n");fstime_cleanup();finish(125);
      }
      if (case_number==17 && shell_prepare(directory)) { put("UB-PREPARE shell failed\n");finish(125); }
      if (case_number==27 && true_prepare(directory)) { put("UB-PREPARE true failed\n");finish(125); }
      char *item_env[]={env[0],env[1],env[2],case_number==7?"UB_BINDIR=./":0,0};
      const char *cwd=is_fstime()?FSTIME_CWD:is_shell()?SHELL_CWD:directory;
      failed|=run(cwd,argv,item_env,is_fstime()?300000:90000);
      if (case_number==16 && fstime_cleanup()) { put("UB-CLEANUP fstime failed\n");finish(125); }
      if (case_number==19) {
        if (shell_cleanup()) { put("UB-CLEANUP shell failed\n");finish(125); }
        put("UB-SHELL-RELEASE ");put(directory);put("\n");
      }
      if (case_number==27 && true_cleanup()) { put("UB-CLEANUP true failed\n");finish(125); }
    }
    // Separately run the original three looper commands from the unmodified
    // image directory with a working /bin/sh. Record its script mode and
    // missing sort input alongside the actual upstream exits.
    if (!shell_recheck) {
      if (shell_bin(directory,"/bin/sh")) finish(125);
      char path[40];
      struct fstime_stat st;
      copy(copy(path,directory),"/multi.sh");
      if (fstime_stat_path(path,&st)) finish(125);
      put("UB-DISK-INPUT ");put(directory);field(" multi_mode=",st.mode&0777);
      copy(copy(path,directory),"/sort.src");field(" sort_lookup=",fstime_stat_path(path,&st));put("\n");
      disk_only=1;
      for (case_number=17;case_number<=19;case_number++)
        run(directory,original_argv[i][case_number-1],env,90000);
      disk_only=0;
      if (shell_remove("/bin/sh",0) || shell_remove("/bin",1)) finish(125);
    }
#else
    for (unsigned j=0;j<sizeof(programs)/sizeof(*programs);j++) {
      char *argv[]={programs[j],"10",0};
      failed|=run(directory,argv,env,90000);
    }
#endif
    if (musl) {
      if (call(LINUX_SYS_unlinkat,-100,(word)LOADER,0,0,0) ||
          call(LINUX_SYS_unlinkat,-100,(word)LOADER_DIR,0x200,0,0)) finish(125);
      put("U0-LOADER removed\n");
    }
  }
  // Independent syscall witness for the unchecked umask(022) in the original
  // mix loop. Restore the supervisor mask when this kernel implements it.
  long mask=call(166,022,0,0,0,0);
  field("U0-WITNESS umask(022)=",mask);put("\n");
  if (mask>=0 && call(166,mask,0,0,0,0)!=022) finish(125);
#ifndef UNIXBENCH_FULL
  char *resource[]={"/linux_ext4test","fstime_resources",0};
  char *empty[]={0};
  failed|=run("/",resource,empty,600000);
#endif
  finish(failed);
}

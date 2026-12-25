#include "kernel/types.h"
#include "user/user.h"
#include "ltp_runtest.h"

// Order from pre-20250615 /{musl,glibc}/basic/run-all.sh. This reproduces
// that script's invocations, not its results; each test is a real disk ELF.
static char *cases[] = {
  "brk", "chdir", "clone", "close", "dup2", "dup", "execve", "exit",
  "fork", "fstat", "getcwd", "getdents", "getpid", "getppid",
  "gettimeofday", "mkdir_", "mmap", "mount", "munmap", "openat", "open",
  "pipe", "read", "sleep", "times", "umount", "uname", "unlink", "wait",
  "waitpid", "write", "yield",
};

// There are ten global ticks per second in the current boot clock contract.
#define CASE_TIMEOUT_TICKS 300

// 0: child exited zero; 1: child failed; 2: stop (timeout/harness error).
static int
run_case_with_exit(char *path, char *program, char *argument, char *argument2,
                   int timeout_ticks, int *exit_code)
{
  printf("contest: start %s\n", path);
  int gate[2];
  if(pipe(gate)<0) {
    printf("contest: error %s startup pipe failed\n",path);
    return 2;
  }
  int child = fork();
  if (child < 0) {
    close(gate[0]);close(gate[1]);
    printf("contest: error %s fork failed\n", path);
    return 2;
  }
  if (child == 0) {
    close(gate[1]);
    char ready;
    int released=read(gate[0],&ready,1);
    close(gate[0]);
    if(released!=1) exit(126);
    char *args[] = {program, argument, argument2, 0};
    exec(program, args);
    printf("contest: error %s launcher exec failed\n", path);
    exit(127);
  }
  close(gate[0]);

  int watchdog = fork();
  if (watchdog < 0) {
    kill(child);
    close(gate[1]);
    printf("contest: error %s watchdog fork failed\n", path);
    return 2;
  }
  if (watchdog == 0) {
    close(gate[1]);
    pause(timeout_ticks);
    exit(124);
  }
  // The full libctest launcher observes a private process baseline. Publish
  // the stable watchdog before allowing it to exec; a delay is not a barrier.
  int released=write(gate[1],"g",1);
  close(gate[1]);
  if(released!=1) {
    kill(child);kill(watchdog);
    printf("contest: error %s startup release failed\n",path);
    return 2;
  }

  int child_status = -1;
  int child_done = 0;
  for (int remaining = 2; remaining; remaining--) {
    int status;
    int pid = wait(&status);
    if (pid == child) {
      child_status = status;
      child_done = 1;
      // Reap the watchdog before starting another case; its PID cannot leak
      // into a later run. Killing a zombie does not overwrite its exit code.
      kill(watchdog);
    } else if (pid == watchdog && status == 124) {
      kill(child);
      printf("contest: timeout %s\n", path);
      // A test may have descendants and xv6 has no process-group kill. Stop
      // the suite and power off instead of running another test beside them.
      return 2;
    } else if (pid != watchdog || !child_done) {
      kill(child);
      kill(watchdog);
      printf("contest: error %s wait failed\n", path);
      return 2;
    }
  }
  printf("contest: end %s exit=%d\n", path, child_status);
  if (exit_code)
    *exit_code = child_status;
  return child_status != 0;
}

static int
run_case(char *path, char *program, char *argument, char *argument2, int timeout_ticks)
{
  return run_case_with_exit(path, program, argument, argument2, timeout_ticks, 0);
}

int
main(void)
{
  char *libcs[] = {"musl", "glibc"};
  int executed = 0, failed = 0;
  for (uint libc = 0; libc < sizeof(libcs) / sizeof(libcs[0]); libc++) {
    printf("submission: libc=%s\n", libcs[libc]);
    printf("#### OS COMP TEST GROUP START basic-%s ####\n", libcs[libc]);
    for (uint i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
      char path[128];
      strcpy(path, "/");
      strcpy(path + strlen(path), libcs[libc]);
      strcpy(path + strlen(path), "/basic/");
      strcpy(path + strlen(path), cases[i]);
      printf("Testing %s :\n", cases[i]);
      int result = run_case(path,"basic_prep",path,0,CASE_TIMEOUT_TICKS);
      if (result == 2) {
        printf("#### OS COMP TEST GROUP END basic-%s ####\n", libcs[libc]);
        printf("submission: aborted; remaining tests not run\n");
        exit(2);
      }
      executed++;
      failed += result;
    }
    printf("#### OS COMP TEST GROUP END basic-%s ####\n", libcs[libc]);
  }
  int busybox_groups=0;
  for(uint libc=0;libc<sizeof(libcs)/sizeof(libcs[0]);libc++) {
    char path[128];
    strcpy(path,"/");strcpy(path+strlen(path),libcs[libc]);
    strcpy(path+strlen(path),"/busybox_testcode.sh");
    // The unchanged disk script prints its own group markers. linux_suite
    // establishes cwd/PATH and waits for the actual shell, pipes and children.
    int result=run_case(path,"linux_suite",libcs[libc],0,2400);
    if(result==2) {
      printf("submission: aborted; remaining tests not run\n");exit(2);
    }
    busybox_groups++;failed+=result;
  }
  int lua_groups=0;
  for(uint libc=0;libc<sizeof(libcs)/sizeof(libcs[0]);libc++) {
    char path[128];
    strcpy(path,"/");strcpy(path+strlen(path),libcs[libc]);
    strcpy(path+strlen(path),"/lua_testcode.sh");
    // The independent Lua runner passed both libc groups within its existing
    // 180-second limit. Keep that bound and abort on residual descendants.
    int result=run_case(path,"linux_lua",libcs[libc],0,1800);
    if(result==2) {
      printf("submission: aborted; remaining tests not run\n");exit(2);
    }
    lua_groups++;failed+=result;
  }
  int libctest_groups=0;
  for(uint libc=0;libc<sizeof(libcs)/sizeof(libcs[0]);libc++) {
    char path[128];
    strcpy(path,"/");strcpy(path+strlen(path),libcs[libc]);
    strcpy(path+strlen(path),"/libctest_testcode.sh");
    // The original script retains its own 5s per-case runtest deadline and
    // static/dynamic order. This bound supervises only the complete script.
    int result=run_case(path,"linux_libctest",libcs[libc],"suite",18000);
    if(result) {
      // A nonzero full launcher includes uncertain descendant lifetime; it
      // must stop the VM instead of overlapping the next libc workload.
      printf("submission: aborted; remaining tests not run\n");exit(2);
    }
    libctest_groups++;
  }
  int libcbench_groups=0;
  for(uint libc=0;libc<sizeof(libcs)/sizeof(libcs[0]);libc++) {
    char path[128];
    strcpy(path,"/");strcpy(path+strlen(path),libcs[libc]);
    strcpy(path+strlen(path),"/libcbench_testcode.sh");
    // Whole-script bound only. The original 27 RUN workloads are unchanged.
    int result=run_case(path,"linux_libcbench",libcs[libc],0,6000);
    if(result) {
      printf("submission: aborted; remaining tests not run\n");exit(2);
    }
    libcbench_groups++;
  }
  int iozone_groups=0;
  for(uint libc=0;libc<sizeof(libcs)/sizeof(libcs[0]);libc++) {
    char path[128];
    strcpy(path,"/");strcpy(path+strlen(path),libcs[libc]);
    strcpy(path+strlen(path),"/iozone_testcode.sh");
    // Original eight invocations, unchanged sizes/workers/stonewall. This
    // whole-script watchdog is separate from libctest's per-case budget.
    int result=run_case(path,"linux_iozone",libcs[libc],0,18000);
    if(result) {
      printf("submission: aborted; remaining tests not run\n");exit(2);
    }
    iozone_groups++;
  }
  static const struct {
    const char *script;
    char *mode;
  } network[] = {
    {"/iperf_testcode.sh", "iperf-platform"},
    {"/netperf_testcode.sh", "netperf-platform"},
  };
  int network_groups[sizeof(network) / sizeof(network[0])] = {0};
  for (uint suite = 0; suite < sizeof(network) / sizeof(network[0]); suite++) {
    for (uint libc = 0; libc < sizeof(libcs) / sizeof(libcs[0]); libc++) {
      char path[128];
      strcpy(path, "/");
      strcpy(path + strlen(path), libcs[libc]);
      strcpy(path + strlen(path), network[suite].script);
      // Cover the 45 s workload deadline and 6 s process cleanup.
      if (run_case(path, "linux_netbench", libcs[libc], network[suite].mode, 550)) {
        printf("submission: aborted; remaining tests not run\n");
        exit(2);
      }
      network_groups[suite]++;
    }
  }
  int ltp_groups = 0;
  for (uint libc = 0; libc < sizeof(libcs) / sizeof(libcs[0]); libc++) {
    char path[128];
    strcpy(path, "/");
    strcpy(path + strlen(path), libcs[libc]);
    strcpy(path + strlen(path), "/ltp_testcode.sh");
    int started = uptime();
    // linux_ltp enforces the original argument list and each case's deadline.
    int result = run_case(path, "linux_ltp", libcs[libc], 0, LTP_GROUP_SECONDS * 10);
    printf("contest: ltp %s ticks=%d\n", libcs[libc], uptime() - started);
    if (result) {
      printf("submission: aborted; remaining tests not run\n");
      exit(2);
    }
    ltp_groups++;
  }
#ifdef SUBMISSION_LMBENCH
  int lmbench_groups=0;
  for(uint libc=0;libc<sizeof(libcs)/sizeof(libcs[0]);libc++) {
    char path[128];
    strcpy(path,"/");strcpy(path+strlen(path),libcs[libc]);
    strcpy(path+strlen(path),"/lmbench_testcode.sh");
    // The watchdog bounds the complete launcher, including p3 cleanup.
    int started=uptime();
    int result=run_case(path,"linux_lmbench",libcs[libc],0,36000);
    printf("contest: lmbench %s ticks=%d\n",libcs[libc],uptime()-started);
    if(result) {
      printf("submission: aborted; remaining tests not run\n");exit(2);
    }
    lmbench_groups++;
  }
#endif
  int cyclictest_groups = 0;
  for (uint libc = 0; libc < sizeof(libcs) / sizeof(libcs[0]); libc++) {
    char path[128];
    strcpy(path, "/");
    strcpy(path + strlen(path), libcs[libc]);
    strcpy(path + strlen(path), "/cyclictest_testcode.sh");
    int child_status = -1;
    int result = run_case_with_exit(path, "linux_cyclictest", libcs[libc], 0,
                                   2250, &child_status);
    // The launcher reserves exit 1 for failures with verified recovery.
    if (result == 2 || child_status < 0 || child_status > 1) {
      printf("submission: aborted; remaining tests not run\n");
      exit(2);
    }
    cyclictest_groups++;
    failed += child_status;
  }
  printf("contest: complete basic=%d busybox-groups=%d lua-groups=%d libctest-groups=%d libcbench-groups=%d iozone-groups=%d"
         " iperf-groups=%d netperf-groups=%d ltp-groups=%d"
#ifdef SUBMISSION_LMBENCH
         " lmbench-groups=%d"
#endif
         " cyclictest-groups=%d nonzero=%d\n",
         executed,busybox_groups,lua_groups,libctest_groups,libcbench_groups,iozone_groups,
         network_groups[0],network_groups[1],ltp_groups,
#ifdef SUBMISSION_LMBENCH
         lmbench_groups,
#endif
         cyclictest_groups,failed);
  exit(failed != 0);
}

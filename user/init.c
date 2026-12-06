// init: The initial user-level program

#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/spinlock.h"
#include "kernel/sleeplock.h"
#include "kernel/fs.h"
#include "kernel/file.h"
#include "user/user.h"
#include "kernel/fcntl.h"
#include "kernel/linux_device.h"
#include "kernel/linux_mount.h"
#if defined(LTP_AUX_P4)
#include "kernel/disk.h"
#endif

#ifdef PLATFORM_SUBMISSION
char *argv[] = {"contest", 0};
#else
char *argv[] = {"sh", 0};
#endif

int
main(void)
{
  int pid, wpid;

  if (open("console", O_RDWR) < 0) {
    mknod("console", CONSOLE, 0);
    open("console", O_RDWR);
  }
  // These are actual character-device nodes, shared by all Linux workloads.
  mkdir("/dev");
  mknod("/dev/null",LINUX_DEVICE_NULL,0);
  mknod("/dev/zero",LINUX_DEVICE_ZERO,0);
  mknod("/dev/urandom",LINUX_DEVICE_URANDOM,0);
  mknod("/dev/tty",CONSOLE,0);
  mknod("/dev/rtc",LINUX_DEVICE_RTC,0);
  mknod("/dev/rtc0",LINUX_DEVICE_RTC,0);
  mknod("/dev/vda",LINUX_BLOCK_MAJOR,0);
  mknod("/dev/vda1",LINUX_BLOCK_MAJOR,1);
  mknod("/dev/vda2",LINUX_BLOCK_MAJOR,2);
  mknod("/dev/vda3",LINUX_BLOCK_MAJOR,3);
#if defined(LTP_AUX_P4)
  mknod("/dev/vda4", LINUX_BLOCK_MAJOR, DISK_TEST);
#endif
  dup(0); // stdout
  dup(0); // stderr

#ifdef PLATFORM_SUBMISSION
#ifdef SUBMISSION_LMBENCH
  printf("init: starting official basic BusyBox Lua libctest libcbench iozone iperf netperf and lmbench tests\n");
#else
  printf("init: starting official basic BusyBox Lua libctest libcbench iozone iperf and netperf tests\n");
#endif
  pid = fork();
  if (pid == 0) {
    exec("contest", argv);
    printf("init: exec contest failed\n");
    exit(127);
  }
  int status = -1;
  if (pid < 0) {
    printf("init: contest fork failed\n");
  } else {
    // Reap any orphaned test children while the runner is alive.
    do {
      wpid = wait(&status);
    } while (wpid >= 0 && wpid != pid);
    if (wpid != pid) status = -1;
  }
  printf("submission: runner exit=%d; powering off\n", status);
  sync();
  poweroff();
  // init must never exit, even if the firmware cannot power off.
  for (;;) pause(100);
#else
  for (;;) {
    printf("init: starting sh\n");
    pid = fork();
    if (pid < 0) {
      printf("init: fork failed\n");
      exit(1);
    }
    if (pid == 0) {
      exec("sh", argv);
      printf("init: exec sh failed\n");
      exit(1);
    }

    for (;;) {
      // this call to wait() returns if the shell exits,
      // or if a parentless process exits.
      wpid = wait((int *)0);
      if (wpid == pid) {
        // the shell exited; restart it.
        break;
      } else if (wpid < 0) {
        printf("init: wait returned an error\n");
        exit(1);
      } else {
        // it was a parentless process; do nothing.
      }
    }
  }
#endif
}

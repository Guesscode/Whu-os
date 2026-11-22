// Shared by the libcbench/iozone launchers in a private, serial workload VM.
// Caller provides call(), copy(), number(), and kernel/param.h.
#ifndef WHU_LINUX_RUNNER_LIFECYCLE_H
#define WHU_LINUX_RUNNER_LIFECYCLE_H
// A newly opened /proc contains one bounded PID snapshot. Unlike the selected
// five-case pipe, this does not assume arbitrary tests keep inherited fds open.
#define PID_SNAPSHOT_CAPACITY 128
static unsigned char proc_entries[4096];
static int
process_snapshot(int *pids,int *count)
{
  *count=0;
  long fd=call(56,-100,(word)"/proc",0x90000,0,0);
  if(fd<0) return -1;
  int failed=0;
  for(;;) {
    long n=call(61,fd,(word)proc_entries,sizeof(proc_entries),0,0);
    if(n==-4) continue;
    if(n<0 || n>(long)sizeof(proc_entries)) {failed=1;break;}
    if(!n) break;
    word offset=0;
    while(offset<(word)n) {
      if((word)n-offset<24) {failed=1;break;}
      unsigned char *entry=proc_entries+offset;
      unsigned size=entry[16]|((unsigned)entry[17]<<8);
      if(size<24 || size%8 || size>(word)n-offset) {failed=1;break;}
      char *name=(char *)entry+19;unsigned limit=size-19,used=0;
      while(used<limit && name[used]) used++;
      if(used==limit) {failed=1;break;}
      if(name[0]>='0' && name[0]<='9') {
        unsigned pid=0;
        for(unsigned i=0;i<used;i++) {
          if(name[i]<'0' || name[i]>'9' || pid>(2147483647U-(name[i]-'0'))/10) {
            failed=1;break;
          }
          pid=pid*10+name[i]-'0';
        }
        if(failed || !pid || *count>=PID_SNAPSHOT_CAPACITY) {failed=1;break;}
        for(int i=0;i<*count;i++) if(pids[i]==(int)pid) failed=1;
        if(failed) break;
        pids[(*count)++]=pid;
      }
      offset+=size;
    }
    if(failed) break;
  }
  // proc root bounds its enumeration to NPROC candidates. A full candidate
  // list can be truncated under continuous fork/exit; do not accept it as a
  // complete lifecycle observation.
  if(*count>=NPROC) failed=1;
  if(call(57,fd,0,0,0,0)<0) failed=1;
  return failed?-1:0;
}

static int
new_processes_closed(const int *before,int count)
{
  int proven[PID_SNAPSHOT_CAPACITY],proven_count=0;
  // A task can fork after one directory snapshot and exit before its stat is
  // read. Reopen /proc after proving each newly observed task closed; only a
  // subsequent scan containing no unproved task establishes the boundary.
  // This relies on current monotonic PIDs, fork publishing children before
  // returning, and the private VM's stable parent/watchdog not spawning work.
  for(int round=0;round<PID_SNAPSHOT_CAPACITY;round++) {
    int after[PID_SNAPSHOT_CAPACITY],n,added=0;
    if(process_snapshot(after,&n)<0) return -1;
    for(int i=0;i<n;i++) {
      int known=0;
      for(int j=0;j<count;j++) if(after[i]==before[j]) known=1;
      for(int j=0;j<proven_count;j++) if(after[i]==proven[j]) known=1;
      if(known) continue;
      if(proven_count>=PID_SNAPSHOT_CAPACITY) return -1;
      char path[64];copy(number(copy(path,"/proc/"),after[i]),"/stat");
      long fd=call(56,-100,(word)path,0x80000,0,0);
      // ENOENT proves this previously observed PID has already been reaped.
      if(fd!=-2) {
        if(fd<0) return -1;
        char text[1024];long used=0,got;
        do {
          got=call(63,fd,(word)(text+used),sizeof(text)-1-used,0,0);
          if(got>0) used+=got;
        } while(got==-4 || (got>0 && used<(long)sizeof(text)-1));
        long closed=call(57,fd,0,0,0,0);
        if(got<0 || closed<0 || !used || used==(long)sizeof(text)-1) return -1;
        text[used]=0;
        char *end=0;
        for(char *p=text;*p;p++) if(*p==')') end=p;
        // Zombies have already closed resources; init can reap them later.
        if(!end || end[1]!=' ' || end[2]!='Z' || end[3]!=' ') return -1;
      }
      proven[proven_count++]=after[i];added=1;
    }
    if(!added) return 0;
  }
  return -1;
}

#endif

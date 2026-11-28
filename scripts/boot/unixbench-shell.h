// Shell inputs come from the original disk scripts plus the versioned sort.src.
// Observe the original pipelines' four files while the scripts remove them.
#define SHELL_MOUNT "/ub-shell"
#define SHELL_CWD SHELL_MOUNT "/work"
static const char *shell_names[]={"looper","busybox","multi.sh","tst.sh","sort.src"};
static const char *shell_outputs[]={"sort.","grep.","od.","wc."};
static char shell_path[96];
static unsigned char shell_dirbuf[4096],shell_iobuf[4096];
static struct shell_worker { int pid; long fd[4]; } workers[32];
static int complete_workers,partial_workers,incorrect_workers;

static char *
shell_name(const char *name)
{
  copy(copy(shell_path,SHELL_CWD "/"),name);
  return shell_path;
}

static int
shell_link(const char *target,const char *path)
{
  return call(LINUX_SYS_symlinkat,(word)target,-100,(word)path,0,0)!=0;
}

static int
shell_remove(const char *path,int directory)
{
  return call(LINUX_SYS_unlinkat,-100,(word)path,directory?0x200:0,0,0)!=0;
}

static int
shell_bin(const char *root,const char *name)
{
  char target[32];
  copy(copy(target,root),"/busybox");
  return call(LINUX_SYS_mkdirat,-100,(word)"/bin",0755,0,0)!=0 || shell_link(target,name);
}

static int true_prepare(const char *root) { return shell_bin(root,"/bin/true"); }
static int true_cleanup(void) { return shell_remove("/bin/true",0) || shell_remove("/bin",1); }

static int
shell_prepare(const char *root)
{
  char target[40];
  if (shell_bin(root,"/bin/sh") || call(LINUX_SYS_mkdirat,-100,(word)SHELL_MOUNT,0755,0,0) ||
      call(LINUX_SYS_mount,(word)"/dev/vda3",(word)SHELL_MOUNT,(word)"ext4",0,0) ||
      call(LINUX_SYS_mkdirat,-100,(word)SHELL_CWD,0755,0,0)) return -1;
  for (unsigned i=0;i<5;i++) {
    char *p=copy(target,i<2?root:"");
    copy(copy(p,"/"),shell_names[i]);
    if (shell_link(target,shell_name(shell_names[i]))) return -1;
  }
  return 0;
}

static int
shell_cleanup(void)
{
  for (unsigned i=0;i<5;i++)
    if (shell_remove(shell_name(shell_names[i]),0)) return -1;
  return shell_remove(SHELL_CWD,1) || call(LINUX_SYS_sync,0,0,0,0,0) ||
         call(LINUX_SYS_umount2,(word)SHELL_MOUNT,0,0,0,0) || shell_remove(SHELL_MOUNT,1) ||
         shell_remove("/bin/sh",0) || shell_remove("/bin",1);
}

static int
shell_pid(const char *path,const char *prefix)
{
  while (*prefix && *path==*prefix) {path++;prefix++;}
  if (*prefix || !*path) return -1;
  int pid=0;
  while (*path) {
    if (*path<'0' || *path>'9' || pid>(2147483647-(*path-'0'))/10) return -1;
    pid=pid*10+*path++-'0';
  }
  return pid>0?pid:-1;
}

static int
shell_file_matches(long fd,int which)
{
  // Expected FNV-1a and length are derived from the pinned sort.src. For
  // od/wc only, compare the whitespace-delimited output tokens.
  word hash=14695981039346656037UL,bytes=0;
  int space=0;
  for (;;) {
    long n=call(LINUX_SYS_read,fd,(word)shell_iobuf,sizeof(shell_iobuf),0,0);
    if (n==-4) continue;
    if (n<0) return 0;
    if (!n) break;
    for (long j=0;j<n;j++) {
      unsigned char ch=shell_iobuf[j];
      if (which>=2 && (ch==' ' || ch=='\t' || ch=='\n' || ch=='\r')) {
        space=bytes!=0;
        continue;
      }
      if (space) {hash=(hash^' ')*1099511628211UL;bytes++;space=0;}
      hash=(hash^ch)*1099511628211UL;bytes++;
    }
  }
  return bytes==shell_expected_length[which] && hash==shell_expected_hash[which];
}

static int
shell_capture(const char *name,int pid,int kind)
{
  struct shell_worker *slot=0;
  for (unsigned i=0;i<sizeof(workers)/sizeof(*workers);i++) {
    if (workers[i].pid==pid) {slot=&workers[i];break;}
    if (!workers[i].pid && !slot) slot=&workers[i];
  }
  if (!slot) return -1;
  if (!slot->pid) {
    slot->pid=pid;
    for (unsigned i=0;i<4;i++) slot->fd[i]=-1;
  }
  if (slot->fd[kind]<0) {
    long fd=call(LINUX_SYS_openat,-100,(word)shell_name(name),0xa0000,0,0);
    if (fd<0 && fd!=-2) return -1;
    slot->fd[kind]=fd;
  }
  return 0;
}

static int
shell_scan(int cleanup,int *residue)
{
  long dir=call(LINUX_SYS_openat,-100,(word)SHELL_CWD,0x90000,0,0);
  if (dir<0) return -1;
  int rc=0;
  long n;
  while (!rc && (n=call(LINUX_SYS_getdents64,dir,(word)shell_dirbuf,sizeof(shell_dirbuf),0,0))!=0) {
    if (n==-4) continue;
    if (n<0 || n>(long)sizeof(shell_dirbuf)) {rc=-1;break;}
    for (long pos=0;pos<n;) {
      unsigned char *e=shell_dirbuf+pos;
      if (n-pos<24) {rc=-1;break;}
      unsigned len=e[16]|(unsigned)e[17]<<8;
      unsigned term=19;
      if (len<24 || len%8 || len>n-pos) {rc=-1;break;}
      while (term<len && e[term]) term++;
      if (term==len) {rc=-1;break;}
      const char *name=(const char *)e+19;
      for (int k=0;k<4;k++) {
        int pid=shell_pid(name,shell_outputs[k]);
        if (pid<0) continue;
        if (!cleanup) rc=shell_capture(name,pid,k);
        else {
          struct fstime_stat st;
          (*residue)++;
          if (fstime_stat_path(shell_name(name),&st) || (st.mode&0170000)!=0100000 ||
              shell_remove(shell_name(name),0)) rc=-1;
        }
        break;
      }
      if (rc) break;
      pos+=len;
    }
  }
  if (call(LINUX_SYS_close,dir,0,0,0,0)) rc=-1;
  return rc;
}

static int
shell_collect(int final)
{
  for (unsigned i=0;i<sizeof(workers)/sizeof(*workers);i++) {
    struct shell_worker *slot=&workers[i];
    if (!slot->pid) continue;
    int unseen=0,linked=0;
    for (unsigned k=0;k<4;k++) {
      if (slot->fd[k]<0) {unseen++;continue;}
      struct fstime_stat st;
      if (call(LINUX_SYS_fstat,slot->fd[k],(word)&st,0,0,0)) return -1;
      if (st.nlink) linked++;
    }
    if (linked && !final) continue;
    int correct=1;
    for (unsigned k=0;k<4;k++) {
      if (slot->fd[k]<0) continue;
      if (!shell_file_matches(slot->fd[k],k)) correct=0;
      if (call(LINUX_SYS_close,slot->fd[k],0,0,0,0)) return -1;
    }
    if (!correct || linked) incorrect_workers++;
    if (unseen) partial_workers++;
    else if (correct && !linked) complete_workers++;
    slot->pid=0;
  }
  return 0;
}

static int
shell_observe(void)
{
  return shell_scan(0,0) || shell_collect(0);
}

static int
shell_end_item(int cleanup_only)
{
  int residue=0;
  if (cleanup_only) {
    int rc=shell_scan(1,&residue);
    put("UB-SHELL-CLEANUP");field(" residue=",residue);put("\n");
    return rc || residue!=0;
  }
  int rc=shell_observe() || shell_collect(1) || shell_scan(1,&residue);
  put("UB-SHELL");field(" verified=",complete_workers);field(" partial=",partial_workers);
  field(" incorrect=",incorrect_workers);field(" residue=",residue);put("\n");
  rc|=incorrect_workers!=0 || residue!=0;
  complete_workers=partial_workers=incorrect_workers=0;
  return rc;
}

// Private UnixBench supervisor support. Each original fstime runs in its own
// libc's original cwd, covered by the leased p3 for the nine file workloads.
// The parent is single-threaded, remains outside that cwd, and calls cleanup
// only after wait4 and its descendant check. The official disk stays read-only.
#ifndef WHU_UNIXBENCH_FSTIME_H
#define WHU_UNIXBENCH_FSTIME_H

static const char *fstime_root;
#define FSTIME_CWD fstime_root
#if defined(__loongarch__)
#define FSTIME_LOADER "/lib/ld-linux-loongarch-lp64d.so.1"
#else
#define FSTIME_LOADER "/lib/ld-linux-riscv64-lp64d.so.1"
#endif

struct fstime_stat {
  word dev,ino;
  unsigned mode,nlink,uid,gid;
  word rdev,pad,size;
  int blksize,pad2;
  word blocks,atime,atime_ns,mtime,mtime_ns,ctime,ctime_ns;
  unsigned unused[2];
};
struct fstime_space {
  long type,block_size;
  word blocks,free_blocks,available,inodes,free_inodes;
  int fsid[2];
  long namelen,frsize,flags,spare[4];
};
_Static_assert(sizeof(struct fstime_space)==120 && sizeof(struct fstime_stat)==128,"Linux LP64 filesystem ABI");

static struct fstime_owned {
  char path[64];
  struct fstime_stat id;
  int made;
} fstime_lib, fstime_inputs[3];
static struct fstime_space fstime_initial, fstime_ready;
static long fstime_data_fd[2]={-1,-1};
static char fstime_data_path[2][64], fstime_kind;
static long fstime_buffer_size, fstime_max_bytes;
static int fstime_mounted, fstime_have_baseline;
static unsigned char fstime_bytes[4096], fstime_comparison[4096];

static int
fstime_failure(const char *operation,long rc)
{
  put("FSTIME-ERROR ");put(operation);field(" rc=",rc);put("\n");
  return rc<0 ? (int)rc : -5;
}

static long
fstime_stat_path(const char *path,struct fstime_stat *st)
{
  return call(LINUX_SYS_newfstatat,-100,(word)path,(word)st,0x100,0);
}

static long
fstime_get_space(struct fstime_space *s)
{
  long rc=call(LINUX_SYS_statfs,(word)fstime_root,(word)s,0,0,0);
  if(rc || s->type!=0xef53 || s->block_size!=4096 || s->blocks!=32768)
    return fstime_failure("p3-statfs",rc);
  return 0;
}

static int
fstime_space_matches(const struct fstime_space *baseline)
{
  struct fstime_space now;
  if(fstime_get_space(&now)<0)return -1;
  if(now.free_blocks!=baseline->free_blocks || now.free_inodes!=baseline->free_inodes)
    return fstime_failure("p3-reclaim",-5);
  return 0;
}

static int
fstime_empty_volume(void)
{
  long fd=call(LINUX_SYS_openat,-100,(word)fstime_root,0x90000,0,0);
  if(fd<0)return fstime_failure("volume-open",fd);
  int rc=0;
  long n;
  while(!rc && (n=call(LINUX_SYS_getdents64,fd,(word)fstime_bytes,sizeof(fstime_bytes),0,0))!=0){
    if(n==-4)continue;
    if(n<0){rc=n;break;}
    for(long pos=0;pos<n;){
      unsigned char *e=fstime_bytes+pos;
      if(n-pos<24){rc=-5;break;}
      unsigned len=e[16]|(unsigned)e[17]<<8;
      if(len<24 || len%8 || len>n-pos){rc=-5;break;}
      const char *allowed[]={".","..","lost+found"};
      int match=0;
      for(unsigned j=0;j<3;j++){
        unsigned k=19;
        const char *s=allowed[j];
        while(k<len && *s && e[k]==*s){k++;s++;}
        if(k<len && !*s && !e[k])match=1;
      }
      if(!match){rc=-17;break;}
      pos+=len;
    }
  }
  long close_rc=call(LINUX_SYS_close,fd,0,0,0,0);
  if(rc || close_rc)return fstime_failure("volume-not-empty",rc?rc:close_rc);
  return 0;
}

static int
fstime_remove_owned(struct fstime_owned *item,int directory)
{
  if(!item->made)return 0;
  struct fstime_stat st;
  long rc=fstime_stat_path(item->path,&st);
  if(rc || st.dev!=item->id.dev || st.ino!=item->id.ino || st.mode!=item->id.mode)
    return fstime_failure("remove-identity",rc);
  rc=call(LINUX_SYS_unlinkat,-100,(word)item->path,directory?0x200:0,0,0);
  if(rc)return fstime_failure(item->path,rc);
  item->made=0;
  return 0;
}

// Input descriptors are opened before the mount. Linux read-only ext4
// descriptors retain their original inode while the pathname is covered.
static int
fstime_copy_input(struct fstime_owned *item,long input)
{
  struct fstime_stat original;
  long rc=call(LINUX_SYS_fstat,input,(word)&original,0,0,0);
  if(rc || original.dev!=2 || (original.mode&0170000)!=0100000)
    return fstime_failure("official-input",rc);
  long fd=call(LINUX_SYS_openat,-100,(word)item->path,0x800c2,original.mode&0777,0);
  if(fd<0)return fstime_failure(item->path,fd);
  item->made=1;
  rc=call(LINUX_SYS_fstat,fd,(word)&item->id,0,0,0);
  if(!rc && (item->id.dev!=5 || item->id.mode!=original.mode))rc=-5;
  word at=0;
  while(!rc && at<original.size) {
    long n=call(LINUX_SYS_pread64,input,(word)fstime_bytes,sizeof(fstime_bytes),at,0);
    if(n<=0){rc=n?n:-5;break;}
    long written=call(LINUX_SYS_write,fd,(word)fstime_bytes,n,0,0);
    if(written!=n){rc=written<0?written:-5;break;}
    at+=n;
  }
  if(!rc)rc=call(LINUX_SYS_fsync,fd,0,0,0,0);
  for(at=0;!rc && at<original.size;) {
    long n=call(LINUX_SYS_pread64,input,(word)fstime_bytes,sizeof(fstime_bytes),at,0);
    if(n<=0){rc=n?n:-5;break;}
    long read=call(LINUX_SYS_pread64,fd,(word)fstime_comparison,n,at,0);
    if(read!=n){rc=read<0?read:-5;break;}
    for(long j=0;j<n;j++)if(fstime_bytes[j]!=fstime_comparison[j]){rc=-5;break;}
    at+=n;
  }
  if(!rc && call(LINUX_SYS_pread64,fd,(word)fstime_comparison,1,original.size,0)!=0)rc=-5;
  long closed=call(LINUX_SYS_close,fd,0,0,0,0);
  if(rc || closed)return fstime_failure(item->path,rc?rc:closed);
  return 0;
}

static int fstime_cleanup(void);

static int
fstime_prepare(const char *root)
{
  int musl=root[1]=='m';
  const char *names[]={"/fstime",musl?"/lib/libc.so":"/lib/libc.so.6",FSTIME_LOADER};
  int count=musl?2:3;
  long in[3]={-1,-1,-1};
  long rc=0;
  if(fstime_mounted)return fstime_failure("mount-active",-16);
  fstime_root=root;
  long cover=call(LINUX_SYS_openat,-100,(word)root,0x90000,0,0);
  if(cover<0)return fstime_failure("cover",cover);
  rc=call(LINUX_SYS_close,cover,0,0,0,0);
  for(int i=0;!rc && i<count;i++) {
    copy(copy(fstime_inputs[i].path,root),names[i]);
    in[i]=call(LINUX_SYS_openat,-100,(word)fstime_inputs[i].path,0x80000,0,0);
    if(in[i]<0)rc=in[i];
  }
  if(!rc)rc=call(LINUX_SYS_mount,(word)"/dev/vda3",(word)root,(word)"ext4",0,0);
  if(!rc){
    fstime_mounted=1;
    rc=fstime_get_space(&fstime_initial);
    fstime_have_baseline=!rc;
  }
  if(!rc)rc=fstime_empty_volume();
  if(!rc){
    copy(copy(fstime_lib.path,root),"/lib");
    rc=call(LINUX_SYS_mkdirat,-100,(word)fstime_lib.path,0755,0,0);
    if(!rc){fstime_lib.made=1;rc=fstime_stat_path(fstime_lib.path,&fstime_lib.id);}
  }
  for(int i=0;!rc && i<count;i++)rc=fstime_copy_input(&fstime_inputs[i],in[i]);
  for(int i=0;i<count;i++)if(in[i]>=0){
    long closed=call(LINUX_SYS_close,in[i],0,0,0,0);
    if(!rc)rc=closed;
  }
  if(!rc)rc=fstime_get_space(&fstime_ready);
  if(rc){
    fstime_failure("prepare",rc);
    fstime_cleanup();
    return -1;
  }
  put("FSTIME-P3 ready cwd=");put(root);field(" free_blocks=",fstime_ready.free_blocks);
  field(" free_inodes=",fstime_ready.free_inodes);put("\n");
  return 0;
}

static long
fstime_decimal(const char *s)
{
  long n=0;
  while(*s>='0' && *s<='9')n=n*10+*s++-'0';
  return *s?-1:n;
}

// Poll during the child's initial sync/sleep. Hold only read-only descriptors.
// After the child unlinks, its exact final data remains available until close.
static int
fstime_observe(long pid,char **argv)
{
  if(!fstime_kind){
    fstime_kind=argv[1][1];
    fstime_buffer_size=fstime_decimal(argv[5]);
    fstime_max_bytes=fstime_decimal(argv[7])*1024;
    for(int i=0;i<2;i++)
      number(copy(copy(fstime_data_path[i],fstime_root),i?"/dummy1-":"/dummy0-"),pid);
  }
  for(int i=0;i<2;i++)if(fstime_data_fd[i]<0){
    long fd=call(LINUX_SYS_openat,-100,(word)fstime_data_path[i],0xa0000,0,0);
    if(fd==-2)continue;
    if(fd<0)return fstime_failure("observe-open",fd);
    fstime_data_fd[i]=fd;
  }
  return 0;
}

static int
fstime_verify_data(int i,long *size)
{
  long fd=fstime_data_fd[i];
  struct fstime_stat st;
  long rc=fd<0?-2:call(LINUX_SYS_fstat,fd,(word)&st,0,0,0);
  if(rc)return fstime_failure("data-fstat",rc);
  *size=(long)st.size;
  if(st.dev!=5 || (st.mode&0170000)!=0100000 || st.nlink!=0)
    return fstime_failure("data-identity-or-unlink",-5);
  if(fstime_stat_path(fstime_data_path[i],&st)!=-2)
    return fstime_failure("data-path-still-present",-17);
  if(!i && *size!=fstime_max_bytes)return fstime_failure("write-length",*size);
  if(i && fstime_kind=='c'){
    if(*size<=0 || *size>fstime_max_bytes || *size%fstime_buffer_size)
      return fstime_failure("copy-length",*size);
  }else if(i && *size)return fstime_failure("second-file-size",*size);
  for(long at=0;at<*size;){
    long n=call(LINUX_SYS_read,fd,(word)fstime_bytes,sizeof(fstime_bytes),0,0);
    if(n<=0 || n>*size-at)return fstime_failure("readback",n);
    for(long j=0;j<n;j++)if(fstime_bytes[j]!=(unsigned char)(at+j))
      return fstime_failure("readback-bytes",-5);
    at+=n;
  }
  return call(LINUX_SYS_read,fd,(word)fstime_bytes,1,0,0)==0?0:fstime_failure("readback-eof",-5);
}

static int
fstime_after_item(void)
{
  long sizes[2]={-1,-1};
  int rc=0;
  for(int i=0;i<2;i++){
    if(fstime_verify_data(i,&sizes[i])<0)rc=-1;
    if(fstime_data_fd[i]>=0){
      // A failed original may leave its own pathname. Only remove that name
      // when the open inode still matches, and retain its failed result.
      struct fstime_owned left;
      left.made=1;
      copy(left.path,fstime_data_path[i]);
      long stat=call(LINUX_SYS_fstat,fstime_data_fd[i],(word)&left.id,0,0,0);
      if(stat || (left.id.nlink && fstime_remove_owned(&left,0)))rc=-1;
      if(call(LINUX_SYS_close,fstime_data_fd[i],0,0,0,0)<0)rc=-1;
    }
    fstime_data_fd[i]=-1;
  }
  if(call(LINUX_SYS_sync,0,0,0,0,0) || fstime_space_matches(&fstime_ready))rc=-1;
  put("FSTIME-IO cwd=");put(fstime_root);field(" data0=",sizes[0]);field(" data1=",sizes[1]);
  field(" status=",rc);put("\n");
  fstime_kind=0;
  return rc;
}

static int
fstime_cleanup(void)
{
  if(!fstime_mounted)return 0;
  for(int i=2;i>=0;i--)if(fstime_remove_owned(&fstime_inputs[i],0))return -1;
  if(fstime_remove_owned(&fstime_lib,1))return -1;
  long rc=call(LINUX_SYS_sync,0,0,0,0,0);
  if(!rc && fstime_have_baseline)rc=fstime_space_matches(&fstime_initial);
  // Drop the mount even if reclamation failed. Never remove unowned names.
  long unmount=call(LINUX_SYS_umount2,(word)fstime_root,0,0,0,0);
  if(!unmount){fstime_mounted=0;fstime_have_baseline=0;}
  if(rc || unmount)return fstime_failure("cleanup",rc?rc:unmount);
  put("FSTIME-P3 released cwd=");put(fstime_root);put("\n");
  return 0;
}

#endif

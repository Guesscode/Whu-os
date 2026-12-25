// glibc reads its locale archive from an architecture-specific system directory.
// Keep the source on native storage and all temporary regular-file data on p3.
#include "kernel/syscall.h"

#if defined(__loongarch__)
#define LOCALE_LIB "/usr/lib64"
#else
#define LOCALE_LIB "/usr/lib"
#endif
#define LOCALE_DIRECTORY LOCALE_LIB "/locale"
#define LOCALE_ARCHIVE LOCALE_DIRECTORY "/locale-archive"

struct locale_resources {
  struct object usr, libdir, mountpoint, volume, archive;
  int mounted, extracting;
};

static int
locale_error(const char *stage, long rc)
{
  error(stage,rc);
  return -1;
}

static int
locale_extract(struct locale_resources *state, char **env)
{
  long out=call(LINUX_SYS_openat,-100,(word)LOCALE_ARCHIVE,0xc1,0644,0);
  if(out<0) return locale_error("locale-create",out);
  state->archive.owned=1;
  struct stat64 original;
  long rc=call(LINUX_SYS_fstat,out,(word)&original,0,0,0);
  int failed=rc<0 || remember(&state->archive,LOCALE_ARCHIVE,0100000)<0 ||
             original.dev!=state->archive.dev || original.ino!=state->archive.ino;
  if(failed) error("locale-file-identity",rc<0?rc:-17);
  long pid=-1;
  if(!failed) {
    pid=call(LINUX_SYS_clone,17,0,0,0,0);
    if(pid==0) {
      char *args[]={"busybox","gunzip","-c","/locale.gz",0};
      if(out!=1 && (call(LINUX_SYS_dup3,out,1,0,0,0)<0 ||
                    call(LINUX_SYS_close,out,0,0,0,0)<0)) finish(126);
      call(LINUX_SYS_execve,(word)"/glibc/busybox",(word)args,(word)env,0,0);
      finish(127);
    }
    if(pid<0) failed=locale_error("locale-clone",pid);
    else {
      int raw=-1;
      state->extracting=1;
      do {rc=call(LINUX_SYS_wait4,pid,(word)&raw,0,0,0);} while(rc==-4);
      if(rc==pid) state->extracting=0;
      if(rc!=pid || raw) failed=locale_error("locale-gunzip",rc!=pid?rc:raw);
    }
  }
  if(!failed) {
    struct stat64 data;
    rc=call(LINUX_SYS_fstat,out,(word)&data,0,0,0);
    if(rc<0 || data.size<=0) failed=locale_error("locale-size",rc<0?rc:-5);
    else if((rc=call(LINUX_SYS_fsync,out,0,0,0,0))<0) failed=locale_error("locale-sync",rc);
  }
  rc=call(LINUX_SYS_close,out,0,0,0,0);
  if(rc<0) failed=locale_error("locale-close",rc);
  return failed?-1:0;
}

static int
locale_prepare(struct locale_resources *state, char **env)
{
  if(directory_prepare(&state->usr,"/usr",0755)<0 ||
     directory_prepare(&state->libdir,LOCALE_LIB,0755)<0) return -1;
  // Never cover a pre-existing system locale directory, even if it appears empty.
  long rc=call(LINUX_SYS_mkdirat,-100,(word)LOCALE_DIRECTORY,0755,0,0);
  if(rc<0) return locale_error("locale-mountpoint",rc);
  state->mountpoint.owned=1;
  if(remember(&state->mountpoint,LOCALE_DIRECTORY,0040000)<0) return -1;
  rc=call(LINUX_SYS_mount,(word)"/dev/vda3",(word)LOCALE_DIRECTORY,(word)"ext4",0,0);
  if(rc<0) return locale_error("locale-mount",rc);
  state->mounted=1;
  if(remember(&state->volume,LOCALE_DIRECTORY,0040000)<0) return -1;
  return locale_extract(state,env);
}

static int
locale_cleanup(struct locale_resources *state)
{
  if(state->extracting) return locale_error("locale-child-unreaped",-16);
  if(state->mounted) {
    struct stat64 st;
    if(!state->volume.verified || identity(LOCALE_DIRECTORY,&st)<0 ||
       st.dev!=state->volume.dev || st.ino!=state->volume.ino ||
       (st.mode&0170000)!=0040000) return locale_error("locale-volume-identity",-17);
    if(remove_owned(&state->archive,LOCALE_ARCHIVE,0,0)<0) return -1;
    long rc=call(LINUX_SYS_umount2,(word)LOCALE_DIRECTORY,0,0,0,0);
    if(rc<0) return locale_error("locale-unmount",rc);
    state->mounted=0;
  }
  if(remove_owned(&state->mountpoint,LOCALE_DIRECTORY,1,0)<0 ||
     remove_owned(&state->libdir,LOCALE_LIB,1,0)<0) return -1;
  return remove_owned(&state->usr,"/usr",1,0);
}

// Public adapter for B's pinned backend. No user pointer enters lwext4.
#include "types.h"
#include "arch.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "proc.h"
#include "defs.h"
#include "fs.h"
#include "file.h"
#include "stat.h"
#include "disk.h"
#include "linux_mount.h"
#include "ext4_rw.h"
#include "lwext4/backend/alloc.h"
#include "lwext4/backend/volume.h"
#include "lwext4/backend/fileops.h"
#include "lwext4/backend/object.h"
#include "lwext4/backend/namespace.h"

struct ext4_rw_handle {
  struct whu_lwext4_open *file;
  struct whu_lwext4_dir *dir;
  struct ext4_rw_stat stat;
  uint refs;
  int exec_pin;
};
struct ext4_rw_mapping {
  struct whu_lwext4_object *object;
  uint64 offset,length,size;
  struct ext4_rw_mapping *next;
  uint refs;
};
static struct {
  struct sleeplock lock;
  uint depth,refs;
  int active,leased;
  struct inode *covered;
  char path[MAXPATH],source[MAXPATH];
  struct whu_lwext4_volume volume;
  struct ext4_rw_mapping *mappings;
} rw;

// lwext4 reenters the mount callbacks from backend operations. Ownership uses
// a non-reused task cookie through the existing sleeplock, never a TID alone.
static void lock(void *unused)
{ (void)unused;if(holdingsleep(&rw.lock)){rw.depth++;return;}acquiresleep(&rw.lock);rw.depth=1; }
static void unlock(void *unused)
{ (void)unused;if(!holdingsleep(&rw.lock)||!rw.depth)panic("ext4 lock owner");if(!--rw.depth)releasesleep(&rw.lock); }
static const struct whu_lwext4_sleep_lock_ops locks={lock,unlock};
void ext4_rw_init(void)
{ initsleeplock(&rw.lock,"ext4 mount");if(whu_lwext4_allocator_init())panic("ext4 allocator init"); }
static int prefix(const char *p,const char *root)
{ uint n=strlen(root);return !strncmp(p,root,n)&&(!p[n]||p[n]=='/'); }
// The library's internal mount prefix is independent of the user mountpoint.
static int path_locked(const char *path,char *out)
{
  if(!rw.leased || !prefix(path,rw.path))return 1;
  if(!rw.active)return -5;
  const char *tail=path+strlen(rw.path);while(*tail=='/')tail++;
  safestrcpy(out,"/rw/",MAXPATH+5);safestrcpy(out+4,tail,MAXPATH+1);return 0;
}
int ext4_rw_covered(const char *p)
{ lock(0);int yes=rw.leased&&prefix(p,rw.path);unlock(0);return yes; }
int ext4_rw_protected(const char *p)
{ lock(0);int yes=rw.leased&&prefix(rw.path,p);unlock(0);return yes?-16:0; }
static void convert(struct ext4_rw_stat *out,const struct whu_lwext4_stat *s)
{
  *out=(struct ext4_rw_stat){s->inode,s->size,s->blocks,s->atime,s->mtime,s->ctime,
    s->mode,s->nlink,s->uid,s->gid,s->atime_nsec,s->mtime_nsec,s->ctime_nsec};
}
// B lookup addresses a named directory entry; the mounted root has no final
// component. Its actual inode metadata comes from the directory stat API.
static int lookup_locked(const char *path,uint32_t *inode,uint32_t *mode)
{
  if(!strncmp(path,"/rw/",5)) {
    struct whu_lwext4_stat s;int rc=whu_lwext4_stat_path(&rw.volume,path,&s);
    if(!rc){*inode=s.inode;*mode=s.mode;}return rc;
  }
  char name[MAXPATH+5];safestrcpy(name,path,sizeof(name));uint n=strlen(name);
  while(n>4 && name[n-1]=='/')name[--n]=0;
  return whu_lwext4_lookup(&rw.volume,name,inode,mode);
}
int ext4_rw_metadata(const char *path,struct file *f)
{
  char internal[MAXPATH+5];struct whu_lwext4_stat s;
  lock(0);int rc=path_locked(path,internal);
  if(!rc)rc=whu_lwext4_stat_path(&rw.volume,internal,&s);
  if(!rc){f->type=FD_EXT4_RW;f->rw_handle=0;convert(&f->rw_stat,&s);rw.refs++;safestrcpy(f->linux_path,path,MAXPATH);}
  unlock(0);return rc;
}
int ext4_rw_lookup(const char *path,int *type,char *target)
{
  char internal[MAXPATH+5];uint32_t inode,mode;
  lock(0);int rc=path_locked(path,internal);
  if(!rc)rc=lookup_locked(internal,&inode,&mode);
  if(!rc) {
    mode&=0170000;
    *type=mode==0040000?T_DIR:mode==0120000?T_SYMLINK:mode==0100000?T_FILE:T_DEVICE;
    if(target && *type==T_SYMLINK) {
      size_t n=0;rc=whu_lwext4_readlink(&rw.volume,internal,target,MAXPATH,&n);
      if(!rc){if(n>=MAXPATH)rc=-36;else if(!n)rc=-2;else {target[n]=0;if(strlen(target)!=n)rc=-5;}}
    }
  }
  unlock(0);return rc;
}
int ext4_rw_open_path(const char *path,int flags,uint permissions,struct file *f)
{
  char internal[MAXPATH+5];struct whu_lwext4_stat s;
  lock(0);int rc=path_locked(path,internal),missing=0;
  if(rc){unlock(0);return rc;}
  uint32_t inode,mode;rc=lookup_locked(internal,&inode,&mode);
  if(!rc && (mode&0170000)==0120000){rc=(flags&0xc0)==0xc0?-17:-40;goto done;}
  if(!rc)rc=whu_lwext4_stat_path(&rw.volume,internal,&s);
  if(rc==-2){missing=1;if(!(flags&0x40))goto done;}
  else if(rc)goto done;
  else if((flags&0xc0)==0xc0){rc=-17;goto done;}
  if(!missing && (s.mode&0170000)==0120000){rc=-40;goto done;}
  if((flags&0x10000) && (missing || (s.mode&0170000)!=0040000)){rc=-20;goto done;}
  int directory=!missing && (s.mode&0170000)==0040000;
  if(directory && ((flags&3)||(flags&0x40))){rc=-21;goto done;}
  if(!missing && !directory && (s.mode&0170000)!=0100000){rc=-95;goto done;}
  struct ext4_rw_handle *h=(void *)kalloc();
  if(!h){rc=-12;goto done;}
  memset(h,0,sizeof(*h));h->refs=1;
  if(directory)rc=whu_lwext4_dir_open(&rw.volume,internal,&h->dir);
  // B refreshes size via an internal read even for WriteAt/truncate/append.
  // Keep that capability on the private handle; the public OFD still rejects
  // reads on O_WRONLY before reaching the backend.
  else rc=whu_lwext4_open(&rw.volume,internal,((flags&3)==1?(flags&~3)|2:flags)&0x6c3,&h->file);
  if(rc){kfree(h);goto done;}
  if(missing) {
    rc=whu_lwext4_chmod(&rw.volume,internal,(permissions&0777)&~022U);
    if(!rc)rc=whu_lwext4_stat_open(h->file,&s);
    if(rc){int e=whu_lwext4_open_put(h->file);kfree(h);if(e)rc=e;goto done;}
  }
  convert(&h->stat,&s);f->rw_stat=h->stat;f->rw_handle=h;f->type=FD_EXT4_RW;
  f->readable=(flags&3)!=1;f->writable=(flags&3)!=0;rw.refs++;
  safestrcpy(f->linux_path,path,MAXPATH);
done:
  unlock(0);return rc;
}
void ext4_rw_get(struct file *f)
{ lock(0);if(f->rw_handle)f->rw_handle->refs++;rw.refs++;unlock(0); }
int ext4_rw_put(struct file *f)
{
  lock(0);int rc=0;struct ext4_rw_handle *h=f->rw_handle;
  if(!rw.refs)panic("ext4 reference");
  if(h && !--h->refs){
    if(h->exec_pin)rc=whu_lwext4_object_exec_unpin(whu_lwext4_open_object(h->file));
    int e=h->file?whu_lwext4_open_put(h->file):whu_lwext4_dir_close(h->dir);
    if(!rc)rc=e;
    kfree(h);
  }
  rw.refs--;unlock(0);return rc;
}
int ext4_rw_stat(struct file *f,struct ext4_rw_stat *out)
{
  lock(0);int rc=0;struct whu_lwext4_stat s;
  if(f->rw_handle && f->rw_handle->file) {
    rc=whu_lwext4_stat_open(f->rw_handle->file,&s);if(!rc)convert(out,&s);
  } else if(f->rw_handle) {
    char internal[MAXPATH+5];rc=path_locked(f->linux_path,internal);
    if(!rc)rc=whu_lwext4_stat_path(&rw.volume,internal,&s);
    if(!rc && s.inode!=f->rw_handle->stat.ino)rc=-116;
    if(!rc)convert(out,&s);
  } else *out=f->rw_stat;
  unlock(0);return rc;
}
int ext4_rw_exec_pin(struct file *f)
{
  lock(0);struct ext4_rw_handle *h=f->rw_handle;
  struct whu_lwext4_stat st;
  int rc=!h || !h->file?-13:whu_lwext4_stat_open(h->file,&st);
  if(!rc && ((st.mode&0170000)!=0100000 || !(st.mode&0111)))rc=-13;
  if(!rc && !h->exec_pin) {
    rc=whu_lwext4_object_exec_pin(whu_lwext4_open_object(h->file));
    if(!rc)h->exec_pin=1;
  }
  unlock(0);return rc;
}
int ext4_rw_mapping_pin(struct file *f,uint64 offset,uint64 length,struct ext4_rw_mapping **out)
{
  *out=0;
  struct ext4_rw_mapping *m=(void *)kalloc();if(!m)return -12;
  lock(0);struct ext4_rw_handle *h=f->rw_handle;struct whu_lwext4_stat st;
  int rc=!h || !h->file?-19:whu_lwext4_stat_open(h->file,&st);
  if(!rc && (!length || offset>~0UL-length))rc=-22;
  if(!rc)rc=whu_lwext4_mapping_pin(h->file,offset,length,0);
  if(!rc){
    *m=(struct ext4_rw_mapping){.object=whu_lwext4_open_object(h->file),.offset=offset,
      .length=length,.size=st.size,.next=rw.mappings,.refs=1};
    rw.mappings=m;*out=m;
  }
  unlock(0);if(rc)kfree(m);return rc;
}
void ext4_rw_mapping_get(struct ext4_rw_mapping *m)
{if(!__atomic_fetch_add(&m->refs,1,__ATOMIC_RELAXED))panic("dead ext4 mapping");}
void ext4_rw_mapping_put(struct ext4_rw_mapping *m)
{
  uint old=__atomic_fetch_sub(&m->refs,1,__ATOMIC_ACQ_REL);
  if(!old)panic("ext4 mapping underflow");
  if(old==1){
    lock(0);struct ext4_rw_mapping **link=&rw.mappings;
    while(*link && *link!=m)link=&(*link)->next;
    if(!*link)panic("ext4 mapping list");
    *link=m->next;
    int rc=whu_lwext4_object_mapping_unpin(m->object,m->offset,m->length,0);
    if(rc)panic("ext4 mapping unpin");
    unlock(0);kfree(m);
  }
}
int ext4_rw_mapping_read(struct ext4_rw_mapping *m,uint64 offset,void *page)
{size_t valid;return whu_lwext4_mapping_page_read(m->object,offset,page,PGSIZE,&valid);}
uint64 ext4_rw_mapping_size(struct ext4_rw_mapping *m){return m->size;}
// Pins already prevent truncation through backed ranges. EOF holes additionally
// freeze the size: this eager slice has no sleeping file-fault/page-cache path
// that could turn a later append into newly backed user pages. Check all open
// aliases under the same volume lock used to publish/remove mapping pins.
static int size_frozen(struct whu_lwext4_open *f,uint64 *size)
{
  struct whu_lwext4_object *object=whu_lwext4_open_object(f);
  for(struct ext4_rw_mapping *m=rw.mappings;m;m=m->next)
    if(m->object==object && m->offset+m->length>PGROUNDUP(m->size)){
      *size=m->size;return 1;
    }
  return 0;
}
long ext4_rw_read_at(struct file *f,uint64 pos,void *buffer,uint n)
{ if(!f->rw_handle||!f->rw_handle->file)return -21;return whu_lwext4_read_at(f->rw_handle->file,pos,buffer,n); }
long ext4_rw_write_at(struct file *f,uint64 pos,const void *buffer,uint n,int append,uint64 *start)
{
  if(!f->rw_handle||!f->rw_handle->file)return -21;
  lock(0);
  uint64 size;
  if(n && size_frozen(f->rw_handle->file,&size) &&
     (append || pos>size || n>size-pos)){unlock(0);return -16;}
  long rc=append?whu_lwext4_append(f->rw_handle->file,buffer,n,start):
    whu_lwext4_write_at(f->rw_handle->file,pos,buffer,n);
  // lwext4 may report zero progress as ENOSPC after a cache write failed.
  // Preserve positive prefixes and their deferred fsync error; a failed call
  // must report the real device error, even if its idempotent retry succeeded.
  if(rc<0 && whu_lwext4_blockdev_check_write_error(&rw.volume.blockdev))rc=-5;
  unlock(0);return rc;
}
int ext4_rw_truncate(struct file *f,uint64 size)
{
  lock(0);
  if(f->rw_handle){
    uint64 frozen;struct whu_lwext4_open *open=f->rw_handle->file;
    int rc=!open?-21:size_frozen(open,&frozen)&&size!=frozen?-16:whu_lwext4_truncate(open,size);
    unlock(0);return rc;
  }
  char internal[MAXPATH+5];struct whu_lwext4_open *open;
  int rc=path_locked(f->linux_path,internal);
  if(!rc)rc=whu_lwext4_open(&rw.volume,internal,2,&open);
  if(!rc){uint64 frozen;rc=size_frozen(open,&frozen)&&size!=frozen?-16:whu_lwext4_truncate(open,size);int e=whu_lwext4_open_put(open);if(!rc)rc=e;}
  unlock(0);return rc;
}
int ext4_rw_sync(struct file *f)
{return f->rw_handle&&f->rw_handle->file?whu_lwext4_sync_open(f->rw_handle->file,0):whu_lwext4_volume_sync(&rw.volume);}
int ext4_rw_sync_all(void)
{
  lock(0);
  int rc=rw.active?whu_lwext4_volume_sync(&rw.volume):rw.leased?-5:0;
  unlock(0);return rc;
}
int ext4_rw_space(struct ext4_rw_space *out)
{
  struct whu_lwext4_statfs s;lock(0);
  int rc=whu_lwext4_statfs(&rw.volume,&s);
  if(!rc)*out=(struct ext4_rw_space){s.blocks,s.blocks_free,s.files,s.files_free,s.block_size};
  unlock(0);return rc;
}
int ext4_rw_readdir(struct file *f,uint64 cookie,struct ext4_rw_dirent *out)
{
  if(!f->rw_handle || !f->rw_handle->dir)return -20;
  struct whu_lwext4_dirent d;
  int rc=whu_lwext4_dir_read(f->rw_handle->dir,&cookie,&d);
  if(rc==1){out->ino=d.inode;const uchar types[]={0,8,4,2,6,1,12,10};out->type=d.type<NELEM(types)?types[d.type]:0;out->next=cookie;safestrcpy(out->name,d.name,sizeof(out->name));}
  return rc;
}
int ext4_rw_mkdir(const char *path,uint mode)
{
  char internal[MAXPATH+5];lock(0);int rc=path_locked(path,internal);
  if(!rc)rc=whu_lwext4_mkdir(&rw.volume,internal);
  if(!rc)rc=whu_lwext4_chmod(&rw.volume,internal,(mode&0777)&~022U);
  unlock(0);return rc;
}
int ext4_rw_unlink(const char *path,int directory)
{
  char internal[MAXPATH+5];lock(0);int rc=path_locked(path,internal);
  if(!rc && !strncmp(path,rw.path,MAXPATH))rc=-16;
  if(!rc && directory && linux_cwd_under(path))rc=-16;
  uint32_t inode,mode;
  if(!rc)rc=lookup_locked(internal,&inode,&mode);
  if(!rc && directory && (mode&0170000)!=0040000)rc=-20;
  if(!rc)rc=directory?whu_lwext4_rmdir(&rw.volume,internal):whu_lwext4_unlink(&rw.volume,internal);
  unlock(0);return rc;
}
int ext4_rw_rename(const char *old,const char *new,uint flags)
{
  char a[MAXPATH+5],b[MAXPATH+5];lock(0);
  int x=path_locked(old,a),y=path_locked(new,b),rc=1;
  if(x!=1 || y!=1) {
    rc=(x==1 || y==1)?-18:x<0?x:y<0?y:0;
    if(!rc && (!strncmp(old,rw.path,MAXPATH)||!strncmp(new,rw.path,MAXPATH)))rc=-16;
    if(!rc)rc=linux_cwd_rebase(old,new,0);
    if(!rc)rc=filerebasepaths(old,new,0);
    if(!rc)rc=whu_lwext4_rename2(&rw.volume,a,b,flags);
    if(!rc){linux_cwd_rebase(old,new,1);filerebasepaths(old,new,1);}
  }
  unlock(0);return rc;
}
int ext4_rw_symlink(const char *target, const char *path)
{
  char internal[MAXPATH+5];
  lock(0);
  int rc = path_locked(path, internal);
  if (!rc && path[strlen(path)-1] == '/') rc = -2;
  if (!rc) rc = whu_lwext4_symlink(&rw.volume, target, internal);
  unlock(0);
  return rc;
}

int ext4_rw_readlink(const char *path,char *buffer,uint n)
{
  char internal[MAXPATH+5];size_t actual=0;lock(0);int rc=path_locked(path,internal);
  if(!rc)rc=whu_lwext4_readlink(&rw.volume,internal,buffer,n,&actual);
  unlock(0);return rc?rc:(int)actual;
}
int ext4_rw_mount(const char *source,const char *path,uint64 flags)
{
  if(flags)return -95; // This first writable profile has no readonly/remount contract.
  if(!strncmp(path,"/",2)||(!strncmp(path,"/proc",5)&&(!path[5]||path[5]=='/')))return -16;
  if(linux_mount_protected(path)||linux_mount_cover_busy(path)||linux_cwd_under(path))return -16;
  char device[MAXPATH];int rc=linux_abspath(source,device);if(rc)return rc;
  lock(0);if(rw.leased){unlock(0);return -16;}
  begin_op();struct inode *ip=namei(device),*covered=namei((char *)path);int minor=-1;
  if(!ip)rc=-2;
  else {ilock(ip);if(ip->type!=T_BLOCK||ip->major!=LINUX_BLOCK_MAJOR)rc=-15;else minor=ip->minor;iunlockput(ip);}
  if(!rc && minor!=DISK_EXT4)rc=-22;
  if(!covered){if(!rc)rc=-2;}
  else {ilock(covered);if(!rc && covered->type!=T_DIR)rc=-20;iunlock(covered);}
  end_op();
  if(!rc)rc=disk_claim(minor);
  if(!rc) {
    rw.leased=1;rw.covered=covered;
    safestrcpy(rw.path,path,MAXPATH);safestrcpy(rw.source,device,MAXPATH);
    rc=whu_lwext4_volume_mount_disk(&rw.volume,minor,"aux-ext4","/rw/",&locks,0);
    if(!rc)rw.active=1;
    else if(rw.volume.state==WHU_LWEXT4_VOLUME_EMPTY){disk_release(minor);rw.leased=0;rw.covered=0;}
  }
  if(rc && !rw.leased && covered){begin_op();iput(covered);end_op();}
  unlock(0);return rc;
}
int ext4_rw_umount(const char *path)
{
  lock(0);int rc=1;
  if(rw.leased && !strncmp(path,rw.path,MAXPATH)) {
    rc=rw.refs || linux_cwd_under(path)?-16:whu_lwext4_volume_unmount(&rw.volume);
    rw.active=rw.volume.state==WHU_LWEXT4_VOLUME_MOUNTED;
    if(!rc){rw.active=0;rw.leased=0;disk_release(DISK_EXT4);begin_op();iput(rw.covered);rw.covered=0;end_op();}
  }
  unlock(0);return rc;
}
int ext4_rw_mount_text(char *out,uint capacity)
{
  lock(0);uint n=0;
  if(rw.active) {
    const char *parts[]={rw.source," ",rw.path," ext4 rw 0 0\n"};
    for(uint i=0;i<NELEM(parts);i++)for(const uchar *p=(void *)parts[i];*p;p++) {
      int escape=(i==0||i==2)&&(*p==' '||*p=='\t'||*p=='\n'||*p=='\\');
      if(capacity-n<=(uint)(escape?4:1)){unlock(0);return -75;}
      if(escape){out[n++]='\\';out[n++]='0'+(*p>>6);out[n++]='0'+((*p>>3)&7);out[n++]='0'+(*p&7);}else out[n++]=*p;
    }
  }
  if(!capacity){unlock(0);return -75;}out[n]=0;unlock(0);return n;
}

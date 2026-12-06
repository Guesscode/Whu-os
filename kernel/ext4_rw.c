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
#include "fcntl.h"
#include "linux_mount.h"
#include "ext4_rw.h"
#include "lwext4/backend/alloc.h"
#include "lwext4/backend/volume.h"
#include "lwext4/backend/fileops.h"
#include "lwext4/backend/object.h"
#include "lwext4/backend/namespace.h"
#include <ext4_fs.h>
#include <ext4_inode.h>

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
  int shared_writable;
};
#define EXT4_RW_SHARED_PAGES 1024
struct ext4_rw_shared_page {
  struct whu_lwext4_object *object;
  uint64 offset;
  char *data;
  uint refs;
  // Retain the original range pin even after the last leaf is detached.
  // A post-commit exec or failed exit can leave writeback for the next sync.
  struct ext4_rw_mapping *writer;
  int synced_orphan;
};
static struct {
  struct sleeplock lock;
  uint depth,refs;
  int active,leased;
  uint mkdir_mode; // Nonzero only while the locked mkdir call creates its inode.
  struct inode *covered;
  char path[MAXPATH],source[MAXPATH];
  struct whu_lwext4_volume volume;
  struct ext4_rw_mapping *mappings;
  struct spinlock shared_lock;
  struct ext4_rw_shared_page shared[EXT4_RW_SHARED_PAGES];
  uint shared_pages;
} rw;

// lwext4 reenters the mount callbacks from backend operations. Ownership uses
// a non-reused task cookie through the existing sleeplock, never a TID alone.
static void lock(void *unused)
{ (void)unused;if(holdingsleep(&rw.lock)){rw.depth++;return;}acquiresleep(&rw.lock);rw.depth=1; }
static void unlock(void *unused)
{ (void)unused;if(!holdingsleep(&rw.lock)||!rw.depth)panic("ext4 lock owner");if(!--rw.depth)releasesleep(&rw.lock); }
static const struct whu_lwext4_sleep_lock_ops locks={lock,unlock};

static void
init_created_inode(const struct ext4_inode_ref *parent, struct ext4_inode_ref *child)
{
  struct ext4_sblock *sb = &child->fs->sb;
  uint parent_mode = ext4_inode_get_mode(sb, parent->inode);
  uint gid = (parent_mode & 02000) ? ext4_inode_get_gid(parent->inode) : myproc()->gids.filesystem;
  ext4_inode_set_gid(child->inode, gid);
  uint mode = ext4_inode_get_mode(sb, child->inode);
  if ((mode & 0170000) == 0040000) {
    if (rw.mkdir_mode) mode = rw.mkdir_mode;
    if (parent_mode & 02000) mode |= 02000;
    ext4_inode_set_mode(sb, child->inode, mode);
  }
  child->dirty = true;
}

void ext4_rw_init(void)
{
  initsleeplock(&rw.lock,"ext4 mount");
  initlock(&rw.shared_lock,"ext4 shared pages");
  if(whu_lwext4_allocator_init())panic("ext4 allocator init");
}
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
    *type=mode==0040000?T_DIR:mode==0120000?T_SYMLINK:mode==0100000?T_FILE:
          mode==0010000?T_FIFO:T_DEVICE;
    if(target && *type==T_SYMLINK) {
      size_t n=0;rc=whu_lwext4_readlink(&rw.volume,internal,target,MAXPATH,&n);
      if(!rc){if(n>=MAXPATH)rc=-36;else if(!n)rc=-2;else {target[n]=0;if(strlen(target)!=n)rc=-5;}}
    }
  }
  unlock(0);return rc;
}
int
ext4_rw_setattr(struct file *metadata, int mode, uint uid, uint gid, uint64 now_ns)
{
  if (!metadata || (metadata->type != FD_EXT4_RW &&
                    !(metadata->type == FD_PIPE && metadata->rw_handle))) return -9;
  lock(0);
  // Namespace callers keep the lookup locked; an OFD pins its own inode.
  uint64 ino = metadata->rw_handle ? metadata->rw_handle->stat.ino : metadata->rw_stat.ino;
  int rc = -116;
  if (rw.active && rw.leased && ino && ino <= UINT32_MAX) {
    if (mode >= 0)
      rc = whu_lwext4_chmod_inode(&rw.volume, ino, mode, now_ns);
    else
      rc = whu_lwext4_chown_inode(&rw.volume, ino, uid, gid, now_ns);
  }
  unlock(0);
  return rc;
}

int
ext4_rw_set_times(struct file *metadata, const struct ext4_rw_stat *times, uint fields)
{
  struct whu_lwext4_stat change = {
    .atime = times->atime, .atime_nsec = times->atime_ns,
    .mtime = times->mtime, .mtime_nsec = times->mtime_ns,
    .ctime = times->ctime, .ctime_nsec = times->ctime_ns,
    .valid = (fields & INODE_TIME_ATIME ? WHU_LWEXT4_STAT_ATIME : 0) |
             (fields & INODE_TIME_MTIME ? WHU_LWEXT4_STAT_MTIME : 0),
  };
  lock(0);
  // An open handle retains the inode across rename or last unlink.
  uint64 ino = metadata->rw_handle ? metadata->rw_handle->stat.ino : metadata->rw_stat.ino;
  int rc = -116;
  if (rw.active && rw.leased && ino && ino <= UINT32_MAX)
    rc = whu_lwext4_set_times_inode(&rw.volume, ino, &change);
  unlock(0);
  return rc;
}

int ext4_rw_open_path(const char *path,int flags,uint permissions,struct file *f)
{
  char internal[MAXPATH+5];struct whu_lwext4_stat s;
  lock(0);int rc=path_locked(path,internal),missing=0;
  if(rc){unlock(0);return rc;}
  if (flags & LINUX_O_PATH) {
    rc = whu_lwext4_stat_path(&rw.volume, internal, &s);
    if (!rc && (flags & 0x10000) && (s.mode & 0170000) != 0040000) rc = -20;
    if (rc) goto done;
    struct ext4_rw_handle *handle = (void *)kalloc();
    if (!handle) { rc = -12; goto done; }
    memset(handle, 0, sizeof(*handle));
    rc = whu_lwext4_open_path(&rw.volume, internal, &handle->file);
    if (rc) { kfree(handle); goto done; }
    handle->refs = 1;
    convert(&handle->stat, &s);
    f->rw_stat = handle->stat;
    f->rw_handle = handle;
    f->type = FD_EXT4_RW;
    safestrcpy(f->linux_path, path, MAXPATH);
    rw.refs++;
    goto done;
  }
  uint32_t inode,mode;rc=lookup_locked(internal,&inode,&mode);
  if(!rc && (mode&0170000)==0120000){rc=(flags&0xc0)==0xc0?-17:-40;goto done;}
  if(!rc)rc=whu_lwext4_stat_path(&rw.volume,internal,&s);
  if(rc==-2){missing=1;if(!(flags&0x40))goto done;}
  else if(rc)goto done;
  else if((flags&0xc0)==0xc0){rc=-17;goto done;}
  if(!missing && (s.mode&0170000)==0120000){rc=-40;goto done;}
  if((flags&0x10000) && (missing || (s.mode&0170000)!=0040000)){rc=-20;goto done;}
  int directory=!missing && (s.mode&0170000)==0040000;
  int fifo=!missing && (s.mode&0170000)==0010000;
  if(directory && ((flags&3)||(flags&0x40))){rc=-21;goto done;}
  if(!missing && !directory && !fifo && (s.mode&0170000)!=0100000){rc=-95;goto done;}
  struct ext4_rw_handle *h=(void *)kalloc();
  if(!h){rc=-12;goto done;}
  memset(h,0,sizeof(*h));h->refs=1;
  if(directory)rc=whu_lwext4_dir_open(&rw.volume,internal,&h->dir);
  else if(fifo)rc=whu_lwext4_open_path(&rw.volume,internal,&h->file);
  // B refreshes size via an internal read even for WriteAt/truncate/append.
  // Keep that capability on the private handle; the public OFD still rejects
  // reads on O_WRONLY before reaching the backend.
  else rc=whu_lwext4_open(&rw.volume,internal,((flags&3)==1?(flags&~3)|2:flags)&0x6c3,&h->file);
  if(rc){kfree(h);goto done;}
  if(missing) {
    rc=whu_lwext4_chmod(&rw.volume,internal,permissions);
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
    rc = whu_lwext4_dir_stat_removed(f->rw_handle->dir, &s);
    if (rc == 1) {
      char internal[MAXPATH + 5];
      rc = path_locked(f->linux_path, internal);
      if (!rc) rc = whu_lwext4_stat_path(&rw.volume, internal, &s);
      if (!rc && s.inode != f->rw_handle->stat.ino) rc = -116;
    }
    if (!rc) convert(out, &s);
  } else *out=f->rw_stat;
  unlock(0);return rc;
}
int
ext4_rw_get_user_xattr(struct file *f, const char *name, void *buffer, uint size)
{
  lock(0);
  uint64 inode = f->rw_handle ? f->rw_handle->stat.ino : f->rw_stat.ino;
  int rc = !rw.active || !rw.leased || !inode || inode > UINT32_MAX ? -116 :
    whu_lwext4_get_user_xattr(&rw.volume, inode, name, buffer, size);
  unlock(0);
  return rc;
}
int
ext4_rw_list_xattr(struct file *f, char *buffer, uint size)
{
  lock(0);
  uint64 inode = f->rw_handle ? f->rw_handle->stat.ino : f->rw_stat.ino;
  int rc = !rw.active || !rw.leased || !inode || inode > UINT32_MAX ? -116 :
    whu_lwext4_list_xattr(&rw.volume, inode, buffer, size);
  unlock(0);
  return rc;
}
int
ext4_rw_change_user_xattr(struct file *f, const char *name, const void *value,
                        uint size, int flags, int remove, uint64 now_ns)
{
  lock(0);
  uint64 inode = f->rw_handle ? f->rw_handle->stat.ino : f->rw_stat.ino;
  int rc = !rw.active || !rw.leased || !inode || inode > UINT32_MAX ? -116 :
    whu_lwext4_change_user_xattr(&rw.volume, inode, name, value, size, flags, remove, now_ns);
  unlock(0);
  return rc;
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
// Give this exec attempt its own pin and lifetime while retaining the
// descriptor's inode identity. Neither its pathname nor its offset is reopened.
int
ext4_rw_exec_from_fd(struct file *source, struct file *f)
{
  struct ext4_rw_handle *held = source->rw_handle;
  if (!held || !held->file) return -13;
  if ((source->rw_stat.mode & 0170000) == 0120000) return -40;
  struct ext4_rw_handle *h = kalloc();
  if (!h) return -12;
  memset(h, 0, sizeof(*h));
  filegetpath(source, f->linux_path);
  lock(0);
  int rc = whu_lwext4_open_get(held->file);
  if (rc) {
    unlock(0);
    kfree(h);
    return rc;
  }
  h->file = held->file;
  h->stat = held->stat;
  h->refs = 1;
  f->rw_handle = h;
  f->rw_stat = h->stat;
  f->type = FD_EXT4_RW;
  f->readable = 1;
  rw.refs++;
  unlock(0);
  return ext4_rw_exec_pin(f);
}

int ext4_rw_mapping_pin(struct file *f,uint64 offset,uint64 length,int writable,
                        struct ext4_rw_mapping **out)
{
  *out=0;
  struct ext4_rw_mapping *m=(void *)kalloc();if(!m)return -12;
  lock(0);struct ext4_rw_handle *h=f->rw_handle;struct whu_lwext4_stat st;
  int rc=!h || !h->file?-19:whu_lwext4_stat_open(h->file,&st);
  if(!rc && (!length || offset>~0UL-length))rc=-22;
  if(!rc)rc=whu_lwext4_mapping_pin(h->file,offset,length,writable);
  if(!rc){
    *m=(struct ext4_rw_mapping){.object=whu_lwext4_open_object(h->file),.offset=offset,
      .length=length,.size=st.size,.next=rw.mappings,.refs=1,.shared_writable=writable};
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
    int rc=whu_lwext4_object_mapping_unpin(m->object,m->offset,m->length,m->shared_writable);
    if(rc)panic("ext4 mapping unpin");
    unlock(0);kfree(m);
  }
}
static void shared_bytes(struct whu_lwext4_object *,uint64,const char *,char *,uint);
static int sync_shared(struct whu_lwext4_object *,uint64,uint64,int);
int ext4_rw_mapping_read(struct ext4_rw_mapping *m,uint64 offset,void *page)
{
  lock(0);
  size_t valid;
  int rc=whu_lwext4_mapping_page_read(m->object,offset,page,PGSIZE,&valid);
  if(!rc)shared_bytes(m->object,offset,0,page,valid);
  unlock(0);
  return rc;
}
uint64 ext4_rw_mapping_size(struct ext4_rw_mapping *m){return m->size;}

static void
retain_writer(struct ext4_rw_shared_page *page, struct ext4_rw_mapping *m)
{
  if(!m->shared_writable)panic("ext4 missing writable mapping pin");
  if(!page->writer) {
    ext4_rw_mapping_get(m);
    page->writer=m;
  }
}

void
ext4_rw_shared_mark_writable(struct ext4_rw_mapping *m,uint64 offset)
{
  acquire(&rw.shared_lock);
  for(uint i=0;i<EXT4_RW_SHARED_PAGES;i++) {
    struct ext4_rw_shared_page *page=&rw.shared[i];
    if(page->object==m->object && page->offset==offset) {
      retain_writer(page,m);
      break;
    }
  }
  release(&rw.shared_lock);
}

// The range pin keeps the object key live. Each prepared or installed PTE
// takes one page reference. The recursive volume lock orders source reads,
// ordinary file writes, and publication of the shared frame.
char *
ext4_rw_shared_get(struct ext4_rw_mapping *m, uint64 offset, int *error)
{
  struct ext4_rw_shared_page *empty = 0;
  char *data = 0;
  int reclaimed = 0;
  lock(0);
find:
  acquire(&rw.shared_lock);
  for (uint i = 0; i < EXT4_RW_SHARED_PAGES; i++) {
    struct ext4_rw_shared_page *page = &rw.shared[i];
    if (page->object == m->object && page->offset == offset) {
      if ((!page->refs && !page->writer) || !page->data) panic("ext4 shared reference");
      page->refs++;
      data = page->data;
      release(&rw.shared_lock);
      goto done;
    }
    if (!page->object && !empty) empty = page;
  }
  release(&rw.shared_lock);
  if(!empty && !reclaimed) {
    reclaimed=1;
    *error=sync_shared(0,0,~0UL,1);
    if(*error)goto done;
    goto find;
  }
  if (!empty || !(data = kalloc())) {
    *error = -12;
    goto done;
  }
  *error = ext4_rw_mapping_read(m, offset, data);
  if (*error) {
    kfree(data);
    data = 0;
    goto done;
  }
  // The volume lock excludes a competing fill. Concurrent puts may empty
  // another slot but cannot claim the slot chosen above.
  acquire(&rw.shared_lock);
  *empty = (struct ext4_rw_shared_page){.object=m->object,.offset=offset,.data=data,.refs=1};
  __atomic_add_fetch(&rw.shared_pages, 1, __ATOMIC_RELEASE);
  release(&rw.shared_lock);
done:
  unlock(0);
  return data;
}

void
ext4_rw_shared_put(struct ext4_rw_mapping *m, uint64 offset)
{
  char *data = 0;
  acquire(&rw.shared_lock);
  for (uint i = 0; i < EXT4_RW_SHARED_PAGES; i++) {
    struct ext4_rw_shared_page *page = &rw.shared[i];
    if (page->object != m->object || page->offset != offset) continue;
    if (!page->refs || !page->data) panic("ext4 shared reference");
    if (!--page->refs && !page->writer) {
      data = page->data;
      memset(page, 0, sizeof(*page));
      __atomic_sub_fetch(&rw.shared_pages, 1, __ATOMIC_RELEASE);
    }
    release(&rw.shared_lock);
    if (data) kfree(data);
    return;
  }
  panic("ext4 shared put");
}

uint
ext4_rw_shared_pages(void)
{
  return __atomic_load_n(&rw.shared_pages, __ATOMIC_ACQUIRE);
}

static void
shared_bytes(struct whu_lwext4_object *object, uint64 offset,
             const char *input, char *output, uint count)
{
  if (!count || !ext4_rw_shared_pages()) return;
  uint64 end = offset + count;
  acquire(&rw.shared_lock);
  for (uint i = 0; i < EXT4_RW_SHARED_PAGES; i++) {
    struct ext4_rw_shared_page *page = &rw.shared[i];
    if (page->object != object || page->offset >= end ||
        offset >= page->offset + PGSIZE) continue;
    uint64 lo = offset > page->offset ? offset : page->offset;
    uint64 hi = end < page->offset + PGSIZE ? end : page->offset + PGSIZE;
    char *cached=page->data+lo-page->offset;
    if(input)memmove(cached,input+lo-offset,hi-lo);
    else if(page->writer)memmove(output+lo-offset,cached,hi-lo);
  }
  release(&rw.shared_lock);
}

// A writer pin prevents puts from removing a frame while the volume lock is
// held across I/O. Only untouched orphans can be reclaimed after durability.
static int
write_shared(struct whu_lwext4_object *object,uint64 start,uint64 end,int orphans,int reap)
{
  for(uint i=0;i<EXT4_RW_SHARED_PAGES;i++) {
    struct ext4_rw_shared_page *page=&rw.shared[i];
    acquire(&rw.shared_lock);
    struct ext4_rw_mapping *writer=page->writer;
    if(!writer || (object && page->object!=object) || page->offset<start ||
       page->offset>=end || (orphans && page->refs)) {
      release(&rw.shared_lock);
      continue;
    }
    uint64 offset=page->offset;
    char *data=page->data;
    if(reap && !page->refs)page->synced_orphan=1;
    release(&rw.shared_lock);
    uint64 n=writer->size-offset;
    if(n>PGSIZE)n=PGSIZE;
    long rc=whu_lwext4_mapping_page_writeback(writer->object,offset,data,PGSIZE);
    if(rc!=(long)n)return rc<0?rc:-5;
  }
  return 0;
}

int
ext4_rw_shared_flush(struct ext4_rw_mapping *m,uint64 start,uint64 end)
{
  lock(0);
  int rc=write_shared(m->object,start,end,0,0);
  unlock(0);
  return rc;
}

static int
sync_shared(struct whu_lwext4_object *object,uint64 start,uint64 end,int orphans)
{
  int rc=write_shared(object,start,end,orphans,1);
  if(!rc)rc=whu_lwext4_volume_sync(&rw.volume);
  for(uint i=0;i<EXT4_RW_SHARED_PAGES;i++) {
    struct ext4_rw_shared_page *page=&rw.shared[i];
    struct ext4_rw_mapping *writer=0;
    char *data=0;
    acquire(&rw.shared_lock);
    if(page->synced_orphan) {
      page->synced_orphan=0;
      if(!rc && !page->refs) {
        writer=page->writer;
        data=page->data;
        memset(page,0,sizeof(*page));
        __atomic_sub_fetch(&rw.shared_pages,1,__ATOMIC_RELEASE);
      }
    }
    release(&rw.shared_lock);
    if(writer) {
      kfree(data);
      ext4_rw_mapping_put(writer);
    }
  }
  return rc;
}
int
ext4_rw_shared_sync(struct ext4_rw_mapping *m,uint64 start,uint64 end)
{
  lock(0);
  int rc=sync_shared(m->object,start,end,0);
  unlock(0);
  return rc;
}

// Pins prevent truncation through backed ranges. Freeze the size if a mapping
// reserves whole pages beyond EOF or has a writable partial tail. Growing
// the latter could expose bytes stored beyond EOF. Check all open
// aliases under the same volume lock used to publish/remove mapping pins.
static int size_frozen(struct whu_lwext4_open *f,uint64 *size)
{
  struct whu_lwext4_object *object=whu_lwext4_open_object(f);
  for(struct ext4_rw_mapping *m=rw.mappings;m;m=m->next)
    if(m->object==object && m->offset+m->length>
       (m->shared_writable?m->size:PGROUNDUP(m->size))){
      *size=m->size;return 1;
    }
  return 0;
}
long ext4_rw_read_at(struct file *f,uint64 pos,void *buffer,uint n)
{
  if(!f->rw_handle||!f->rw_handle->file)return -21;
  struct whu_lwext4_open *open=f->rw_handle->file;
  lock(0);
  long rc=whu_lwext4_read_at(open,pos,buffer,n);
  if(rc>0)shared_bytes(whu_lwext4_open_object(open),pos,0,buffer,(uint)rc);
  unlock(0);
  return rc;
}
long ext4_rw_write_at(struct file *f,uint64 pos,const void *buffer,uint n,int append,uint64 *start)
{
  if(!f->rw_handle||!f->rw_handle->file)return -21;
  lock(0);
  uint64 size;
  int frozen_size = n && size_frozen(f->rw_handle->file, &size);
  if (frozen_size && (append || pos > size || n > size - pos)) {
    unlock(0);
    return -16;
  }
  if (!append && !frozen_size)
    rw.volume.disk_bridge.buffered_write = disk_buffered_write;
  long rc=append?whu_lwext4_append(f->rw_handle->file,buffer,n,start):
    whu_lwext4_write_at(f->rw_handle->file,pos,buffer,n);
  rw.volume.disk_bridge.buffered_write = 0;
  if(rc>0)shared_bytes(whu_lwext4_open_object(f->rw_handle->file),
                       append?*start:pos,buffer,0,(uint)rc);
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
int ext4_rw_data_offset(struct file *f, uint64 offset, int data, uint64 *result)
{
  if (!f->rw_handle || !f->rw_handle->file) return -22;
  lock(0);
  int error = whu_lwext4_data_offset(f->rw_handle->file, offset, data, result);
  unlock(0);
  return error;
}
int ext4_rw_fallocate(struct file *f,uint64 offset,uint64 length,int keep_size)
{
  if(!f->rw_handle || !f->rw_handle->file)return -21;
  struct whu_lwext4_open *open=f->rw_handle->file;
  lock(0);
  uint64 frozen;
  int rc=!keep_size && size_frozen(open,&frozen) && offset+length>frozen ? -16 :
    whu_lwext4_fallocate(open,offset,length,keep_size);
  if(rc<0 && whu_lwext4_blockdev_check_write_error(&rw.volume.blockdev))rc=-5;
  unlock(0);
  return rc;
}
int ext4_rw_sync(struct file *f)
{
  lock(0);
  struct whu_lwext4_object *object=f->rw_handle&&f->rw_handle->file?
    whu_lwext4_open_object(f->rw_handle->file):0;
  int rc=sync_shared(object,0,~0UL,0);
  unlock(0);
  return rc;
}

int
ext4_rw_sync_range(struct file *f, uint64 start, uint64 end, int write,
                  int wait_before)
{
  lock(0);
  struct whu_lwext4_object *object = f->rw_handle && f->rw_handle->file ?
    whu_lwext4_open_object(f->rw_handle->file) : 0;
  // The buffered block queue has volume identity only. Waiting drains it
  // and reports deferred I/O errors without submitting dirty mmap pages.
  int rc = (wait_before || !write || !object) ? whu_lwext4_volume_sync(&rw.volume) : 0;
  if (!rc && write && object)
    rc = sync_shared(object, start, end, 0);
  unlock(0);
  return rc;
}

int ext4_rw_sync_all(void)
{
  lock(0);
  int rc=rw.active?sync_shared(0,0,~0UL,0):rw.leased?-5:0;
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
  char internal[MAXPATH+5];
  struct whu_lwext4_stat stat;
  lock(0);
  int rc = path_locked(path, internal);
  if (!rc) {
    rc = whu_lwext4_stat_path(&rw.volume, internal, &stat);
    if (rc == -2) {
      rw.mkdir_mode = 0040000 | mode;
      rc = whu_lwext4_mkdir(&rw.volume, internal);
      rw.mkdir_mode = 0;
    } else if (!rc) {
      rc = -17;
    }
  }
  unlock(0);
  return rc;
}
int
ext4_rw_create_node(const char *path, uint mode, int fifo)
{
  char internal[MAXPATH+5];
  lock(0);
  int rc = path_locked(path, internal);
  if (!rc)
    rc = fifo ? whu_lwext4_create_fifo(&rw.volume, internal, mode)
              : whu_lwext4_create_file(&rw.volume, internal, mode);
  unlock(0);
  return rc;
}
int ext4_rw_unlink(const char *path,int directory)
{
  char internal[MAXPATH+5];lock(0);int rc=path_locked(path,internal);
  if(!rc && !strncmp(path,rw.path,MAXPATH))rc=-16;
  uint32_t inode,mode;
  if(!rc)rc=lookup_locked(internal,&inode,&mode);
  if(!rc && directory && (mode&0170000)!=0040000)rc=-20;
  if(!rc)rc=directory?whu_lwext4_rmdir(&rw.volume,internal):whu_lwext4_unlink(&rw.volume,internal);
  if(!rc && directory)linux_cwd_ext4_removed(inode,rw.path);
  unlock(0);return rc;
}
int
ext4_rw_link(const char *old, const char *new)
{
  char source[MAXPATH+5], target[MAXPATH+5];
  lock(0);
  int from = path_locked(old, source), to = path_locked(new, target);
  int rc = from < 0 ? from : to < 0 ? to : from == to ? from : -18;
  if (!rc) {
    uint32_t inode, mode;
    rc = lookup_locked(source, &inode, &mode);
    if (!rc && (mode & 0170000) == 0040000)
      rc = -1;
    if (!rc)
      rc = whu_lwext4_link(&rw.volume, source, target);
  }
  unlock(0);
  return rc;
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
    struct whu_lwext4_rename_result result={0};
    if(!rc)rc=whu_lwext4_rename2(&rw.volume,a,b,flags,&result);
    if(result.removed_dir)linux_cwd_ext4_removed(result.removed_dir,rw.path);
    if(result.moved){linux_cwd_rebase(old,new,1);filerebasepaths(old,new,1);}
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
int ext4_rw_readlink_file(struct file *f, char *buffer, uint n)
{
  if (!f->rw_handle || (f->rw_stat.mode & 0170000) != 0120000) return -22;
  return whu_lwext4_read_at(f->rw_handle->file, 0, buffer, n);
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
    if (!rc) {
      rw.volume.blockdev.device.fs->init_created_inode = init_created_inode;
      if (rw.volume.block_size == PGSIZE)
        disk_enable_writeback(minor);
      rw.active = 1;
    }
    else if(rw.volume.state==WHU_LWEXT4_VOLUME_EMPTY){disk_release(minor);rw.leased=0;rw.covered=0;}
  }
  if(rc && !rw.leased && covered){begin_op();iput(covered);end_op();}
  unlock(0);return rc;
}
int ext4_rw_umount(const char *path)
{
  lock(0);int rc=1;
  if(rw.leased && !strncmp(path,rw.path,MAXPATH)) {
    rc=rw.refs || linux_cwd_under(path)?-16:0;
    if(!rc && rw.active && ext4_rw_shared_pages())rc=sync_shared(0,0,~0UL,1);
    if(!rc)rc=whu_lwext4_volume_unmount(&rw.volume);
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

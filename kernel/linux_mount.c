#include "types.h"
#include "arch.h"
#include "param.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "fs.h"
#include "file.h"
#include "stat.h"
#include "proc.h"
#include "defs.h"
#include "disk.h"
#include "fcntl.h"
#include "linux_mmap.h"
#include "linux_mount.h"
#include "linux_poll.h"
#include "linux_system.h"
#include "boot/boot.h"

// There is one actual FAT partition. No unattached filesystem or synthetic
// device is registered; the native root and optional lower disk keep owners.
struct linux_mount {
  struct sleeplock io_lock;
  struct spinlock ref_lock;
  uint refs;
  uint gid;
  int active;
  char path[MAXPATH], source[MAXPATH];
  struct inode *covered;
  struct fat16_volume volume;
};
static struct linux_mount fat_mount;

void linux_mount_init(void) {
  initsleeplock(&fat_mount.io_lock,"FAT mount");
  initlock(&fat_mount.ref_lock,"mount refs");
}
void linux_mount_lock(struct linux_mount *m) { acquiresleep(&m->io_lock); }
void linux_mount_unlock(struct linux_mount *m) { releasesleep(&m->io_lock); }
struct fat16_volume *linux_mount_volume(struct linux_mount *m) { return &m->volume; }
uint linux_mount_gid(struct linux_mount *m) { return m->gid; }
void linux_mount_get(struct linux_mount *m) { acquire(&m->ref_lock);m->refs++;release(&m->ref_lock); }
void linux_mount_put(struct linux_mount *m) {
  if(!m)return;
  acquire(&m->ref_lock);if(!m->refs)panic("mount ref underflow");m->refs--;release(&m->ref_lock);
}
static int prefix(const char *path,const char *root) {
  uint n=strlen(root);return !strncmp(path,root,n)&&(!path[n]||path[n]=='/');
}
int linux_fat_covered(const char *path) {
  struct linux_mount *m = &fat_mount;
  acquire(&m->ref_lock);
  int covered = m->active && prefix(path, m->path);
  release(&m->ref_lock);
  return covered;
}
static struct linux_mount *pin_path(const char *path) {
  struct linux_mount *m=&fat_mount;
  acquire(&m->ref_lock);
  if(!m->active || !prefix(path,m->path)){release(&m->ref_lock);return 0;}
  m->refs++;release(&m->ref_lock);return m;
}
static int walk_fat(struct linux_mount *m,const char *path,struct fat16_node *node) {
  if(!prefix(path,m->path))return -2;
  path+=strlen(m->path);
  fat16_root(&m->volume,node);
  while(*path) {
    while(*path=='/')path++;
    if(!*path)break;
    char name[DIRSIZ+1];uint n=0;
    while(*path && *path!='/') { if(n>=DIRSIZ)return -36;name[n++]=*path++; }
    name[n]=0;
    struct fat16_node next;
    int rc=fat16_lookup(&m->volume,node,name,&next);
    if(rc)return rc;
    *node=next;
  }
  return 0;
}
int linux_fat_lookup(const char *path,struct linux_mount **result,struct fat16_node *node) {
  struct linux_mount *m=pin_path(path);
  if(!m)return 1;
  linux_mount_lock(m);int rc=walk_fat(m,path,node);linux_mount_unlock(m);
  if(rc){linux_mount_put(m);return rc;}
  *result=m;return 0;
}
int linux_mount_protected(const char *path) {
  int rc=ext4_rw_protected(path);if(rc)return rc;
  struct linux_mount *m=&fat_mount;
  acquire(&m->ref_lock);int busy=m->active && prefix(m->path,path);release(&m->ref_lock);
  return busy?-16:0;
}
int linux_fat_create(const char *path,int directory,int exclusive,
                     struct linux_mount **result,struct fat16_node *node) {
  struct linux_mount *m=pin_path(path);
  if(!m)return 1;
  if(!strncmp(path,m->path,MAXPATH)){linux_mount_put(m);return directory||exclusive?-17:-21;}
  char parent[MAXPATH],name[DIRSIZ+1];
  safestrcpy(parent,path,sizeof(parent));uint n=strlen(parent);
  while(n>1&&parent[n-1]=='/')parent[--n]=0;
  uint end=n;while(n&&parent[n-1]!='/')n--;
  if(end-n>DIRSIZ){linux_mount_put(m);return -36;}
  safestrcpy(name,parent+n,sizeof(name));if(n>1)parent[n-1]=0;else parent[1]=0;
  linux_mount_lock(m);
  struct fat16_node dir;
  int rc=walk_fat(m,parent,&dir);
  if(!rc) {
    rc=fat16_lookup(&m->volume,&dir,name,node);
    if(!rc){if(exclusive||directory)rc=-17;}
    else if(rc==-2)rc=fat16_create(&m->volume,&dir,name,directory,node);
  }
  linux_mount_unlock(m);
  if(rc){linux_mount_put(m);return rc;}
  *result=m;return 0;
}
int linux_fat_unlink(const char *path,int directory) {
  struct linux_mount *m=pin_path(path);if(!m)return 1;
  if(!strncmp(path,m->path,MAXPATH)){linux_mount_put(m);return -16;}
  char parent[MAXPATH],name[DIRSIZ+1];safestrcpy(parent,path,sizeof(parent));
  uint n=strlen(parent);while(n>1&&parent[n-1]=='/')parent[--n]=0;
  uint end=n;while(n&&parent[n-1]!='/')n--;
  if(end-n>DIRSIZ){linux_mount_put(m);return -36;}
  safestrcpy(name,parent+n,sizeof(name));if(n>1)parent[n-1]=0;else parent[1]=0;
  linux_mount_lock(m);struct fat16_node dir,node;
  int rc=walk_fat(m,parent,&dir);
  if(!rc)rc=fat16_lookup(&m->volume,&dir,name,&node);
  if(!rc && (linux_mount_node_busy(m,&node)||linux_mount_cwd_busy(m,&node)))rc=-16;
  if(!rc)rc=fat16_unlink(&m->volume,&dir,name,directory);
  linux_mount_unlock(m);linux_mount_put(m);return rc;
}
static int fat_read(void *unused,uint64 off,void *dst,uint n) { (void)unused;return disk_read(DISK_FAT,off,dst,n); }
static int fat_write(void *unused,uint64 off,const void *src,uint n) { (void)unused;return disk_write(DISK_FAT,off,src,n); }
static int fat_time(void *unused,uint64 *now) { (void)unused;return boot_realtime_ns(now); }

static int
mount_source_path(const char *source, char *device)
{
  int rc = linux_abspath(source, device);
  if (rc) return rc;
  struct file metadata;
  rc = ext4_rw_metadata(device, &metadata);
  if (rc == 1) return 0; // Native block device registration is checked by the backend.
  if (rc) return rc;
  uint type = metadata.rw_stat.mode & 0170000;
  ext4_rw_put(&metadata);
  return type == 0060000 ? -19 : -15;
}

static int
remount_writable_unsupported(const char *path)
{
  struct file metadata;
  int rc = ext4_rw_metadata(path, &metadata);
  if (!rc) {
    int mountpoint = ext4_rw_is_root_inode(metadata.rw_stat.ino);
    ext4_rw_put(&metadata);
    return mountpoint ? -95 : -22;
  }
  if (rc != 1) return rc;
  struct linux_mount *m = &fat_mount;
  acquire(&m->ref_lock);
  int fat_root = m->active && !strncmp(path, m->path, MAXPATH);
  release(&m->ref_lock);
  if (fat_root || !strncmp(path, "/", 2) || !strncmp(path, "/proc", 6)) return -95;
  rc = linux_lookup_existing_path(path);
  return rc ? rc : -22;
}

static long mount_impl(void) {
  char source[MAXPATH],input[MAXPATH],path[MAXPATH],type[16];
  uint64 flags, data, source_address, type_address;
  const uint64 remount = 32UL, readonly = LINUX_MS_RDONLY;
  argaddr(3,&flags);argaddr(4,&data);
  if (flags & remount) {
    if ((flags != remount && flags != (remount | readonly)) || data) return -95;
    int error = linux_argpath(1, input);
    if (!error) error = linux_resolve_at_flags(LINUX_AT_FDCWD, input, path, 1);
    if (error) return error;
    return (flags & readonly) ? ext4_rw_remount_readonly(path) : remount_writable_unsupported(path);
  }
  argaddr(0, &source_address);
  argaddr(2, &type_address);
  int rc = source_address ? linux_argpath(0, source) : 0;
  if (!rc) rc = linux_argpath(1, input);
  if (rc) return rc;
  if (!type_address) return -22;
  if (argstr(2, type, sizeof(type)) < 0) return -14;
  if(flags & ~(readonly | LINUX_MS_NODEV))return -22;
  if(data)return -95;
  int ext2 = !strncmp(type,"ext2",5);
  if(strncmp(type,"vfat",5) && strncmp(type,"ext4",5) && !ext2)return -19;
  if (!source_address) return -22;
  rc=linux_abspath(input,path);if(rc)return rc;
  if (linux_sysfs_path(path)) return -16;
  if (ext2 || !strncmp(type, "ext4", 5)) {
    char device[MAXPATH];
    rc = mount_source_path(source, device);
    return rc ? rc : ext4_rw_mount(device, path, ext2, flags);
  }
  if(flags & LINUX_MS_NODEV)return -22;
  if(ext4_rw_covered(path)||ext4_rw_protected(path))return -16;
  if(!strncmp(path,"/",2)||(!strncmp(path,"/proc",5)&&(!path[5]||path[5]=='/')))return -16;
  if(linux_mount_cover_busy(path)||linux_native_cwd_busy(path))return -16;
  struct linux_mount *m=&fat_mount;
  acquire(&m->ref_lock);int active=m->active;release(&m->ref_lock);if(active)return -16;
  char device[MAXPATH];rc=linux_abspath(source,device);if(rc)return rc;
  // The covered directory can be supplied by the real read-only lower layer.
  // Materialise its native reference carrier only after validating its type.
  begin_op();struct inode *native_target=namei(path);
  if(native_target)iput(native_target);
  end_op();
  if(!native_target) {
    struct ext4_ro_volume volume;struct ext4_ro_inode inode;
    int e=linux_ext4_open(path,&volume,&inode);
    if(e)return e==EXT4_RO_NOT_FOUND?-2:e==EXT4_RO_NOT_DIR?-20:-5;
    if((inode.mode&0170000)!=0040000)return -20;
    if(linux_overlay_dirs(path)<0)return -28;
  }
  begin_op();struct inode *ip=namei(device),*covered=namei(path);
  int minor=-1;
  if(!ip)rc=-2;
  else {ilock(ip);if(ip->type!=T_BLOCK || ip->major!=LINUX_BLOCK_MAJOR)rc=-15;else minor=ip->minor;iunlockput(ip);}
  if(!rc && minor!=DISK_FAT)rc=-22; // this backend accepts the actual FAT slice
  if(!covered){if(!rc)rc=-2;}
  else {ilock(covered);if(!rc && covered->type!=T_DIR)rc=-20;iunlock(covered);}
  if(rc){if(covered)iput(covered);end_op();return rc;}
  end_op();
  uint64 capacity;rc=disk_capacity(minor,&capacity);
  linux_mount_lock(m);
  if(!rc) {
    rc=disk_claim(minor, !(flags & readonly));
    if (!rc) {
      struct fat16_io io = {
        .read = fat_read, .write = (flags & readonly) ? 0 : fat_write,
        .now_ns = fat_time, .capacity = capacity,
      };
      rc=fat16_mount(&m->volume,&io);
      if (rc) disk_release(minor);
    }
  }
  if(rc){linux_mount_unlock(m);begin_op();iput(covered);end_op();return rc;}
  acquire(&m->ref_lock);
  safestrcpy(m->path,path,MAXPATH);safestrcpy(m->source,device,MAXPATH);
  m->gid = myproc()->gids.real;
  m->covered=covered;m->active=1;
  release(&m->ref_lock);linux_mount_unlock(m);
  return 0;
}
uint64
sys_linux_mount(void)
{
  if (!(myproc()->caps.effective & LINUX_CAP_SYS_ADMIN)) return -1;
  linux_namespace_lock();
  long rc = mount_impl();
  linux_namespace_unlock();
  return rc;
}
static long umount_impl(void) {
  enum { MNT_EXPIRE = 4, UMOUNT_NOFOLLOW = 8 };
  char input[MAXPATH],path[MAXPATH];int flags;argint(1,&flags);
  if (flags & ~(MNT_EXPIRE | UMOUNT_NOFOLLOW)) return -22;
  int rc = linux_argpath(0, input);
  if (rc) return rc;
  rc = linux_resolve_at_open(LINUX_AT_FDCWD, input, path, !(flags & UMOUNT_NOFOLLOW),
                             LINUX_RESOLVE_MOUNTPOINT);
  if (rc) return rc;
  int rw=ext4_rw_umount(path, flags & MNT_EXPIRE);if(rw!=1)return rw;
  struct linux_mount *m=&fat_mount;
  acquire(&m->ref_lock);
  if(!m->active||strncmp(path,m->path,MAXPATH))rc=-22;
  else if (flags & MNT_EXPIRE) rc=-95;
  else if(m->refs)rc=-16;
  release(&m->ref_lock);
  if(rc)return rc;
  linux_mount_lock(m);
  if(m->volume.faulted)rc=-5;
  // Every backend write is completed synchronously; no dirty FAT cache exists.
  if(!rc) {
    acquire(&m->ref_lock);
    if(m->refs)rc=-16;
    else m->active=0;
    release(&m->ref_lock);
    if(!rc) {
      struct inode *covered=m->covered;m->covered=0;
      disk_release(DISK_FAT);
      begin_op();iput(covered);end_op();
    }
  }
  linux_mount_unlock(m);return rc;
}
uint64
sys_linux_umount2(void)
{
  if (!(myproc()->caps.effective & LINUX_CAP_SYS_ADMIN)) return -1;
  linux_namespace_lock();
  long rc = umount_impl();
  linux_namespace_unlock();
  return rc;
}

int linux_mounts_text(char *buf,uint capacity) {
  const char *root="/dev/vda1 / xv6 rw 0 0\nproc /proc proc ro 0 0\nsysfs /sys sysfs ro 0 0\n";
  uint n=strlen(root);if(capacity<=n)return -75;memmove(buf,root,n);
  struct linux_mount *m=&fat_mount;acquire(&m->ref_lock);
  if(m->active) {
    const char *parts[]={m->source," ",m->path,m->volume.io.write?" vfat rw 0 0\n":" vfat ro 0 0\n"};
    for(uint i=0;i<NELEM(parts);i++){uint len=strlen(parts[i]);for(uint j=0;j<len;j++) {
      uchar c=parts[i][j];int escape=(i==0||i==2)&&(c==' '||c=='\t'||c=='\n'||c=='\\');
      uint add=escape?4:1;if(add>=capacity-n){release(&m->ref_lock);return -75;}
      if(escape){buf[n++]='\\';buf[n++]='0'+(c>>6);buf[n++]='0'+((c>>3)&7);buf[n++]='0'+(c&7);}else buf[n++]=c;
    }}
  }
  release(&m->ref_lock);int rw=ext4_rw_mount_text(buf+n,capacity-n);
  if(rw<0)return rw;
  return n+rw;
}

int linux_block_check(uint minor,int access) {
  uint64 size;int rc=disk_capacity(minor,&size);if(rc)return rc;
  int ro=disk_readonly(minor);if(ro<0)return ro;if(access && ro)return -30;
  return 0;
}

int
linux_block_ioctl(uint minor, uint request, uint64 address)
{
  enum {
    LINUX_BLKROSET = 0x125d,
    LINUX_BLKROGET = 0x125e,
    LINUX_BLKGETSIZE = 0x1260,
    LINUX_BLKRASET = 0x1262,
    LINUX_BLKRAGET = 0x1263,
    LINUX_BLKFRASET = 0x1264,
    LINUX_BLKFRAGET = 0x1265,
    LINUX_BLKSSZGET = 0x1268,
    LINUX_BLKGETSIZE64 = 0x80081272U,
  };
  uint64 capacity;
  int scalar;
  void *data;
  uint length;
  switch (request) {
  case LINUX_BLKROSET:
    if (!(myproc()->caps.effective & LINUX_CAP_SYS_ADMIN)) return -13;
    linux_mmap_prepare_user(myproc(), address, sizeof(scalar), 1);
    if (either_copyin(&scalar, 1, address, sizeof(scalar)) < 0) return -14;
    return disk_set_readonly(minor, scalar);
  case LINUX_BLKRASET:
  case LINUX_BLKFRASET:
    if (!(myproc()->caps.effective & LINUX_CAP_SYS_ADMIN)) return -13;
    return disk_set_readahead(minor, address);
  case LINUX_BLKRAGET:
  case LINUX_BLKFRAGET: {
    if (!address) return -22;
    int error = disk_get_readahead(minor, &capacity);
    if (error) return error;
    data = &capacity;
    length = sizeof(capacity);
    break;
  }
  case LINUX_BLKGETSIZE:
  case LINUX_BLKGETSIZE64: {
    int error = disk_capacity(minor, &capacity);
    if (error) return error;
    if (request == LINUX_BLKGETSIZE) capacity /= DISK_SECTOR_SIZE;
    data = &capacity;
    length = sizeof(capacity);
    break;
  }
  case LINUX_BLKROGET:
    scalar = disk_readonly(minor);
    if (scalar < 0) return scalar;
    data = &scalar;
    length = sizeof(scalar);
    break;
  case LINUX_BLKSSZGET:
    scalar = DISK_SECTOR_SIZE;
    data = &scalar;
    length = sizeof(scalar);
    break;
  default:
    return -25;
  }
  linux_mmap_prepare_user(myproc(), address, length, 2);
  return either_copyout(1, address, data, length) < 0 ? -14 : 0;
}

int linux_block_poll(uint minor) { return linux_block_check(minor,0)?LINUX_POLLERR:LINUX_POLLIN|LINUX_POLLOUT; }
int linux_block_sync(uint minor) {
  if (minor == DISK_EXT4 || minor == DISK_TEST) return disk_flush(minor);
  if(minor!=DISK_FAT)return -95;
  linux_mount_lock(&fat_mount);
  int rc=disk_flush(minor);
  linux_mount_unlock(&fat_mount);
  return rc;
}
int linux_block_io(struct file *f,uint64 address,int length,int writing) {
  uint minor=f->ip->minor;uint64 size;int rc=disk_capacity(minor,&size);if(rc)return rc;
  if(writing) {
    linux_mount_lock(&fat_mount);
    acquire(&fat_mount.ref_lock);int active=fat_mount.active;release(&fat_mount.ref_lock);
    if ((minor != DISK_FAT && minor != DISK_EXT4 && minor != DISK_TEST) ||
        (minor == DISK_FAT && active)) {
      linux_mount_unlock(&fat_mount);
      return -16; // Root disk/cache and active FAT are live.
    }
  }
  if(f->off>=size){if(writing)linux_mount_unlock(&fat_mount);return writing?-28:0;}
  if((uint64)length>size-f->off)length=size-f->off;
  char *data=kalloc();if(!data){if(writing)linux_mount_unlock(&fat_mount);return -12;}int done=0;
  while(done<length) {
    uint n=length-done;
    uint page=PGSIZE-(address+done)%PGSIZE;
    if(n>page)n=page;
    if(writing && copyin(myproc()->mm->root,myproc()->mm->sz,data,address+done,n)<0){rc=-14;break;}
    rc=writing?disk_raw_write(minor,f->off,data,n):disk_read(minor,f->off,data,n);
    if(rc)break;
    if(!writing && copyout(myproc()->mm->root,myproc()->mm->sz,address+done,data,n)<0){rc=-14;break;}
    f->off+=n;done+=n;
  }
  kfree(data);if(writing)linux_mount_unlock(&fat_mount);return done?done:rc;
}

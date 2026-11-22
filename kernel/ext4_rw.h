#ifndef WHU_EXT4_RW_H
#define WHU_EXT4_RW_H
#include "types.h"
struct file;
struct ext4_rw_handle;
struct ext4_rw_mapping;
struct mm_context;
struct ext4_rw_stat {
  uint64 ino,size,blocks,atime,mtime,ctime;
  uint mode,nlink,uid,gid,atime_ns,mtime_ns,ctime_ns;
};
struct ext4_rw_space { uint64 blocks,free,files,ffree;uint block_size; };
struct ext4_rw_dirent { uint64 ino,next;uint type;char name[256]; };
void ext4_rw_init(void);
// Namespace methods return 1 only if no writable mount covers the path.
int ext4_rw_metadata(const char *,struct file *);
int ext4_rw_lookup(const char *,int *,char *);
int ext4_rw_open_path(const char *,int,uint,struct file *);
int ext4_rw_mkdir(const char *,uint);
int ext4_rw_unlink(const char *,int);
int ext4_rw_rename(const char *,const char *,uint);
int ext4_rw_symlink(const char *,const char *);
int ext4_rw_readlink(const char *,char *,uint);
int ext4_rw_covered(const char *);
int ext4_rw_protected(const char *);
int ext4_rw_mount(const char *,const char *,uint64);
int ext4_rw_umount(const char *);
int ext4_rw_mount_text(char *,uint);
void ext4_rw_get(struct file *);
int ext4_rw_put(struct file *);
int ext4_rw_stat(struct file *,struct ext4_rw_stat *);
long ext4_rw_read_at(struct file *,uint64,void *,uint);
long ext4_rw_write_at(struct file *,uint64,const void *,uint,int,uint64 *);
int ext4_rw_truncate(struct file *,uint64);
int ext4_rw_sync(struct file *);
int ext4_rw_sync_all(void);
// Exec pins live with this open identity until its final file/handle put.
int ext4_rw_exec_pin(struct file *);
int ext4_rw_mapping_pin(struct file *,uint64,uint64,struct mm_context *,uint64,
                        int,struct ext4_rw_mapping **);
void ext4_rw_mapping_get(struct ext4_rw_mapping *);
void ext4_rw_mapping_put(struct ext4_rw_mapping *);
int ext4_rw_mapping_read(struct ext4_rw_mapping *,uint64,void *);
uint64 ext4_rw_mapping_size(struct ext4_rw_mapping *);
const void *ext4_rw_mapping_identity(struct ext4_rw_mapping *);
void ext4_rw_shared_lock(void);
void ext4_rw_shared_unlock(void);
int ext4_rw_shared_page(struct ext4_rw_mapping *,uint64,char **);
void ext4_rw_shared_dirty(struct ext4_rw_mapping *,struct file *,uint64);
int ext4_rw_shared_flush(struct ext4_rw_mapping *,uint64,uint64,int);
void ext4_rw_shared_collect(struct ext4_rw_mapping *);
int ext4_rw_space(struct ext4_rw_space *);
int ext4_rw_readdir(struct file *,uint64,struct ext4_rw_dirent *);
int linux_cwd_under(const char *);
#endif

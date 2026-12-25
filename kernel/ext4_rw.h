#ifndef WHU_EXT4_RW_H
#define WHU_EXT4_RW_H
#include "types.h"
struct file;
struct linux_inotify;
struct linux_dac_cred;
struct ext4_rw_handle;
struct ext4_rw_mapping;
struct ext4_rw_mount;
struct ext4_rw_stat {
  uint64 ino,size,blocks;
  long atime,mtime,ctime;
  uint mode,nlink,uid,gid,atime_ns,mtime_ns,ctime_ns,rdev,flags;
};
struct ext4_rw_space { uint64 blocks,free,files,ffree;uint block_size; };
struct ext4_rw_dirent { uint64 ino,next;uint type;char name[256]; };
void ext4_rw_init(void);
// Namespace methods return 1 only if no writable mount covers the path.
int ext4_rw_metadata(const char *,struct file *);
int ext4_rw_inotify_watch(const struct file *, struct linux_inotify *, uint);
// A nonnegative mode changes permissions. -1 selects an ownership update.
int ext4_rw_setattr(struct file *, int mode, uint uid, uint gid, uint64 now_ns);
int ext4_rw_set_times(struct file *, const struct ext4_rw_stat *, uint fields);
int ext4_rw_lookup(const char *,int *,char *,int,int *);
int ext4_rw_open_path(const char *,int,uint,struct file *);
// Requires namespace lock from final component lookup through open.
int ext4_rw_open_resolved(const char *, int, uint, struct file *, const struct linux_dac_cred *, int);
int ext4_rw_open_access(const char *, int, uint, struct file *, const struct linux_dac_cred *);
int ext4_rw_mkdir(const char *,uint);
int ext4_rw_create_node(const char *,uint,uint);
int ext4_rw_unlink(const char *,int);
int ext4_rw_link(const char *,const char *);
int ext4_rw_rename(const char *,const char *,uint);
int ext4_rw_symlink(const char *,const char *);
int ext4_rw_readlink(const char *,char *,uint);
int ext4_rw_readlink_file(struct file *,char *,uint);
int ext4_rw_covered(const char *);
uint ext4_rw_mount_id(const char *);
uint ext4_rw_file_dev(const struct file *);
uint ext4_rw_file_block_size(const struct file *);
int ext4_rw_file_readonly(const struct file *);
int ext4_rw_file_nodev(const struct file *);
int ext4_rw_file_inode_flags(const struct file *);
int ext4_rw_is_root_inode(uint64);
int ext4_rw_protected(const char *);
int ext4_rw_mount(const char *,const char *,int,uint64);
int ext4_rw_create_context(const char *, int, int, struct ext4_rw_mount **);
int ext4_rw_stage_mount(struct ext4_rw_mount *, int, int);
int ext4_rw_mount_member(struct ext4_rw_mount *, const char *);
int ext4_rw_attach_mount(struct ext4_rw_mount *, const char *);
int ext4_rw_mount_stat(struct ext4_rw_mount *, struct ext4_rw_stat *, uint *, uint *);
int ext4_rw_pick_root(const struct file *, struct ext4_rw_mount **);
void ext4_rw_mount_get(struct ext4_rw_mount *);
int ext4_rw_mount_put(struct ext4_rw_mount *);
int ext4_rw_context_put(struct ext4_rw_mount *);
int ext4_rw_reconfigure(struct ext4_rw_mount *, int readonly);
int ext4_rw_remount_readonly(const char *);
int ext4_rw_umount(const char *,int);
int ext4_rw_mount_text(char *,uint);
void ext4_rw_get(struct file *);
int ext4_rw_put(struct file *);
int ext4_rw_stat(struct file *,struct ext4_rw_stat *);
// Requires UP with interrupts disabled and a pinned p3 or p4 descriptor.
int ext4_rw_stat_ready(struct file *, struct ext4_rw_stat *);
int ext4_rw_file_limit(struct file *, uint64 *);
int ext4_rw_get_user_xattr(struct file *, const char *, void *, uint);
int ext4_rw_list_xattr(struct file *, char *, uint, int show_trusted);
int ext4_rw_read_cached_user(struct file *, uint64, uint64, uint);
long ext4_rw_read_at(struct file *,uint64,void *,uint);
long ext4_rw_write_at(struct file *, uint64, const void *, uint, int, uint64 *, uint64);
int ext4_rw_write_error(struct file *, uint64, int, uint64, int);
int ext4_rw_truncate(struct file *, uint64, uint64);
int ext4_rw_data_offset(struct file *, uint64, int, uint64 *);
int ext4_rw_fallocate(struct file *, uint64, uint64, int, uint64);
int ext4_rw_sync(struct file *);
int ext4_rw_sync_volume(struct file *);
int ext4_rw_sync_range(struct file *, uint64, uint64, int, int);
int ext4_rw_sync_all(void);
// Exec pins live with this open identity until its final file/handle put.
int ext4_rw_change_user_xattr(struct file *, const char *, const void *, uint, int, int, uint64);
int ext4_rw_exec_pin(struct file *, const struct linux_dac_cred *);
int ext4_rw_exec_from_fd(struct file *, struct file *, const struct linux_dac_cred *);
int ext4_rw_mapping_pin(struct file *,uint64,uint64,int,struct ext4_rw_mapping **);
void ext4_rw_mapping_get(struct ext4_rw_mapping *);
void ext4_rw_mapping_put(struct ext4_rw_mapping *);
int ext4_rw_mapping_read(struct ext4_rw_mapping *,uint64,void *);
void ext4_rw_mapping_prefetch(struct ext4_rw_mapping *, uint64, uint64);
uint64 ext4_rw_mapping_size(struct ext4_rw_mapping *);
char *ext4_rw_shared_get(struct ext4_rw_mapping *,uint64,int *);
int ext4_rw_mapping_is_p3(const struct ext4_rw_mapping *);
#define EXT4_RW_FAULT_PAGES 32U
// Bit i selects offset + i pages. The demand page at bit 0 is excluded.
uint ext4_rw_shared_get_cached(struct ext4_rw_mapping *, uint64, uint, char **);
void ext4_rw_shared_put(struct ext4_rw_mapping *,uint64);
void ext4_rw_shared_put_mask(struct ext4_rw_mapping *, uint64, uint64);
void ext4_rw_shared_mark_writable(struct ext4_rw_mapping *,uint64);
int ext4_rw_shared_flush(struct ext4_rw_mapping *,uint64,uint64);
int ext4_rw_shared_sync(struct ext4_rw_mapping *,uint64,uint64);
uint ext4_rw_shared_pages(void);
int ext4_rw_space(const struct file *,struct ext4_rw_space *);
int ext4_rw_readdir(struct file *,uint64,struct ext4_rw_dirent *);
int linux_cwd_under(const char *);
#endif

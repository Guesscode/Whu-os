#ifndef WHU_LINUX_MOUNT_H
#define WHU_LINUX_MOUNT_H
#include "types.h"
#include "fat16.h"
struct file;
struct inode;
struct linux_fscontext;
int linux_fscontext_close(struct linux_fscontext *);
struct linux_mount;
#define LINUX_BLOCK_MAJOR 4
#define LINUX_MS_RDONLY 1UL
#define LINUX_MS_NODEV 4UL
// Private resolver mode for the final lookup of an unmount target.
#define LINUX_RESOLVE_MOUNTPOINT 0x40

void linux_mount_init(void);
// Path lookup returns 1 only when no mount covers the path; a covered miss is
// negative and must never fall back to the native/read-only lower namespace.
int linux_fat_lookup(const char*, struct linux_mount**, struct fat16_node*);
void linux_mount_get(struct linux_mount*);
void linux_mount_put(struct linux_mount*);
void linux_mount_lock(struct linux_mount*);
void linux_mount_unlock(struct linux_mount*);
struct fat16_volume *linux_mount_volume(struct linux_mount*);
uint linux_mount_gid(struct linux_mount*);
int linux_fat_covered(const char*);
int linux_mount_protected(const char*);
int linux_fat_create(const char*, int, int, struct linux_mount**, struct fat16_node*);
int linux_fat_unlink(const char*, int);
int linux_mount_node_busy(struct linux_mount*, const struct fat16_node*);
int linux_mount_cwd_busy(struct linux_mount*, const struct fat16_node*);
int linux_native_cwd_busy(const char*);
int linux_mount_cover_busy(const char*);
int linux_block_check(uint, int);
int linux_block_ioctl(uint, uint, uint64);
int linux_block_io(struct file*, uint64, int, int);
int linux_block_sync(uint);
int linux_block_poll(uint);
int linux_mounts_text(char*, uint);
uint64 sys_linux_mount(void);
uint64 sys_linux_umount2(void);
#endif

#ifndef WHU_LINUX_SHM_H
#define WHU_LINUX_SHM_H
#include "linux_mmap.h"

#define LINUX_SHM_SLOTS 64
#define LINUX_SHM_MAX_BYTES LINUX_MAP_LIMIT
#define LINUX_SHM_MAX_PAGES (LINUX_SHM_SLOTS * (LINUX_SHM_MAX_BYTES / PGSIZE))

struct linux_shm_attachment;
struct linux_vma_table;
struct proc;
struct linux_shm_proc_info {
  int key, id;
  uint mode, cpid, lpid, uid, gid, cuid, cgid;
  uint64 size, nattch, atime, dtime, ctime, rss;
};
void linux_shm_init(void);
uint64 linux_shm_max_bytes(void);
int linux_shm_set_max_bytes(uint64);
int linux_shm_next_id(void);
void linux_shm_set_next_id(int);
int linux_shm_proc_info(uint slot, struct linux_shm_proc_info *);
struct linux_shm_attachment *linux_shm_anon(uint64);
void linux_shm_get(struct linux_shm_attachment *);
void linux_shm_put(struct linux_shm_attachment *);
void *linux_shm_page(struct linux_shm_attachment *, uint64);
uint linux_shm_prot(struct linux_shm_attachment *);
uint64 linux_shm_start(struct linux_shm_attachment *);
void linux_shm_set_start(struct linux_shm_attachment *, uint64);
int linux_shm_vmas(const struct linux_vma_table *, const struct linux_vma_table *, uint64, uint64, int, int);
uint64 linux_shm_map(struct proc *, struct linux_shm_attachment *, uint64, uint64, uint, int);
int linux_shm_detach(struct proc *, uint64);
uint64 sys_linux_shmget(void);
uint64 sys_linux_shmat(void);
uint64 sys_linux_shmctl(void);
uint64 sys_linux_shmdt(void);
#endif

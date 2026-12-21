// clang-format off
struct buf;
struct context;
struct file;
struct files_context;
struct inode;
struct pipe;
struct proc;
struct linux_cpu_usage;
struct linux_wait_info;
struct spinlock;
struct sleeplock;
struct stat;
struct superblock;
struct file_iovec;
struct ext4_ro_volume;
struct ext4_ro_inode;
struct ext4_rw_mount;

// linux_mmap.c: readi/writei callers hold the inode sleeplock.
void            linux_mmap_init(void);
void            linux_msg_init(void);
void            linux_sem_init(void);
int             linux_sem_clone(struct proc*, struct proc*);
void            linux_sem_exit(struct proc*);
int             linux_mmap_cached_read(struct inode*, int, uint64, uint, uint);
void            linux_mmap_cached_write(struct inode*, const char*, uint, uint, uint64);

// linux_record_lock.c: descriptor removal hooks run under the descriptor table lock.
void            record_lock_init(void);
int             record_fcntl(struct proc*, int, struct file*, int, uint64);
int             record_close(struct files_context*, struct file*);
int             record_release(struct files_context*);
void            record_exec(struct files_context*, struct files_context*);
int             record_ofd_close(struct file*);
void            record_wake(void);

// bio.c
void            binit(void);
struct buf*     bread(uint, uint);
void            brelse(struct buf*);
void            bwrite(struct buf*);
void            bpin(struct buf*);
void            bunpin(struct buf*);

// console.c
void            consoleinit(void);
void            consoleintr(int);
void            consputc(int);

// exec.c
int             kexec(char*, char**, char**, char*);
int             kexecat(int, char*, char**, char**, int);

// exec_random.c: boot seed; independent AT_RANDOM and public-byte domains.
void            exec_random_init(const uchar*);
int             exec_random(uchar[16]);
int             user_random(uchar*, uint);
int             user_random_entropy_bits(void);

// sysfile.c: takes over the file reference only on successful installation.
int             fdalloc_from(struct file*, int, int);
int             linux_argpath(int, char*);

// file.c
struct file*    filealloc(void);
int             fileclose(struct file*);
struct file*    filedup(struct file*);
void            filedup_locked(struct file*);
void            fileinit(void);
uint            filegetflags(struct file*);
int             filesetflags(struct file*, uint64, int);
long            fileseek(struct file*, long, int);
long            fileoffset(struct file*, long, int, int);
int             fileseekable(struct file*);
long            filevector(struct file*, struct file_iovec**, int, int, int, long);
int             fileread(struct file*, uint64, int n);
int             linux_read_cached_ready(struct proc *, int);
int             linux_file_user_ready(struct proc *, int);
int             linux_brk_user_ready(struct proc *);
#if defined(__riscv)
int             linux_clock_user_ready(struct proc *);
#endif
int             fileseek_ready(struct file *, long, int);
int             filepread(struct file*, uint64, int, uint64);
int             filepwrite(struct file*, uint64, int, uint64);
long            filesendfile(struct file*, struct file*, long*, uint64);
long            filecopyrange(struct file*, long*, struct file*, long*, uint64);
long            filesplice(struct pipe*, struct file*, long*, int, int, int);
int             filefadvise(struct file*, long, long, int);
int             filereadahead(struct file*, long, uint64);
int             filetruncate(struct file*, uint64);
int             filesync(struct file*);
int             filesyncrange(struct file*, uint64, uint64, int);
int             filestat(struct file*, uint64 addr);
int             filewrite(struct file*, uint64, int n);

// fs.c
void            fsinit(int);
int             dirlink(struct inode*, char*, uint);
struct inode*   dirlookup(struct inode*, char*, uint*);
struct inode*   ialloc(uint, short);
uint            iblocks(struct inode*);
struct inode*   idup(struct inode*);
void            iinit();
void            ilock(struct inode*);
void            iput(struct inode*);
void            iunlock(struct inode*);
void            iunlockput(struct inode*);
void            iupdate(struct inode*);
int             namecmp(const char*, const char*);
struct inode*   namei(char*);
struct inode*   nameiparent(char*, char*);
int             readi(struct inode*, int, uint64, uint, uint);
void            stati(struct inode*, struct stat*);
int             writei(struct inode*, int, uint64, uint, uint);
int             writei_mmap(struct inode*, const char*, uint, uint);
int             inode_overwrite_prepare(struct inode*, uint, uint);
void            inode_overwrite_commit(struct inode*, const void*, uint, uint);
void            itrunc(struct inode*);
int             itrunc_size(struct inode*, uint);
void            ireclaim(int);

// kalloc.c
void*           kalloc(void);
void            kfree(void *);
void            kinit(void);

// linux_fs.c
int             linux_abspath(const char*, char*);
int             linux_lookup_existing_path(const char*);
int             linux_abspath_from(const char*, const char*, char*);
int             linux_resolve_at_flags(int, const char*, char*, int);
int             linux_resolve_at_open(int, const char*, char*, int, uint);
int             linux_resolve_from_fd(struct file*, const char*, char*, int);
void            linux_fs_init(void);
void            linux_native_dir_changed(void);
int             linux_overlay_dirs(char*);
void            linux_namespace_lock(void);
void            linux_namespace_unlock(void);
int             filegetpath(struct file*, char*);
int             filerebasepaths(const char*, const char*, int);
void            file_ext4_unlinked(struct ext4_rw_mount *, uint64, const char *, uint);
void            file_ext4_forget_parent(struct ext4_rw_mount *, uint);
int             linux_cwd_rebase(const char*, const char*, int);
struct ext4_rw_mount;
void            linux_cwd_ext4_removed(struct ext4_rw_mount *, uint, const char*);
int             linux_overlay_compatible(const char*);
int             linux_ext4_open(const char*, struct ext4_ro_volume*, struct ext4_ro_inode*);

// log.c
void            initlog(int, struct superblock*);
void            log_write(struct buf*);
void            begin_op(void);
void            end_op(void);
void            log_sync(void);

// pipe.c
int             pipealloc(struct file**, struct file**, uint, int);
void            pipeclose(struct pipe*, int);
int             piperead(struct pipe*, uint64, int);
int             pipewrite(struct pipe*, uint64, int);
int             pipe_write_ready(struct proc *, struct pipe *, uint64, uint);
int             pipe_read_ready(struct proc *, struct pipe *, uint64, uint);
int             pipepoll(struct file*);
void            pipe_fifo_init(void);
int             pipe_fifo_open(struct file*);
void            pipe_fifo_close(struct file*);
int             pipevector(struct pipe*, struct file_iovec**, int, int, int, int);
int             pipe_splice_supported(struct pipe*);
int             pipe_splice_wait(struct pipe*, int, int);
int             pipe_splice_write(struct pipe*, const char*, uint);
int             pipe_splice_peek(struct pipe*, char*, uint);
void            pipe_splice_finish(struct pipe*, uint);
int             pipe_splice_pair(struct pipe*, struct pipe*, uint, int, int);
int             pipe_get_capacity(struct pipe*);
int             pipe_set_capacity(struct pipe*, uint);
uint            pipe_get_max_size(void);
int             pipe_set_max_size(uint);
int             pipe_unread_bytes(struct pipe*);
int             consolepoll(void);
int             uartwrite_ready(void);

// printk.c
int             printk(char*, ...) __attribute__ ((format (printf, 1, 2)));
void            panic(char*) __attribute__((noreturn));
void            printkinit(void);

// proc.c
int             cpuid(void);
void            kexit(int);
void            linux_clear_child_tid(struct proc *);
void            linux_wait_reset(struct proc *);
int             kfork(void);
int             kclone(uint64, uint64, uint64, uint64, uint64);
int             linux_wait4(int, uint64, int, struct linux_cpu_usage *);
int             linux_waitid(int, int, int, struct linux_wait_info *, struct linux_cpu_usage *);
void            linux_rusage_ticks(int, struct linux_cpu_usage *);
int             growproc(int);
void            proc_mapstacks(pagetable_t);
pagetable_t     proc_pagetable(struct proc *);
int             kkill(int);
int             killed(struct proc*);
void            setkilled(struct proc*);
struct cpu*     mycpu(void);
struct proc*    myproc();
void            procinit(void);
int             proc_sched_rt_active(void);
void            scheduler(void) __attribute__((noreturn));
void            sched(void);
void            sleep_prepare(void*);
void            sleep(void);
void            userinit(void);
int             kwait(uint64);
void            wakeup(void*);
void            yield(void);
int             either_copyout(int user_dst, uint64 dst, void *src, uint64 len);
int             either_copyin(void *dst, int user_src, uint64 src, uint64 len);
void            procdump(void);

// swtch.S
void            swtch(struct context*, struct context*);

// spinlock.c
void            acquire(struct spinlock*);
void            handoff_lock_up(struct spinlock*, struct spinlock*);
int             holding(struct spinlock*);
void            initlock(struct spinlock*, char*);
void            release(struct spinlock*);
void            push_off(void);
void            pop_off(void);

// sleeplock.c
void            acquiresleep(struct sleeplock*);
int             acquiresleep_interruptible(struct sleeplock*);
void            releasesleep(struct sleeplock*);
int             holdingsleep(struct sleeplock*);
void            initsleeplock(struct sleeplock*, char*);

// string.c
int             memcmp(const void*, const void*, uint);
// Allow the compiler to inline constant-size transfers. Freestanding
// fallbacks in string.c use the same size_t ABI as compiler-generated calls.
#ifndef memmove
#define memmove __builtin_memmove
#endif
#ifndef memset
#define memset __builtin_memset
#endif
char*           safestrcpy(char*, const char*, int);
int             strlen(const char*);
int             strncmp(const char*, const char*, uint);
char*           strncpy(char*, const char*, int);

// syscall.c
void            argint(int, int*);
int             argstr(int, char*, int);
void            argaddr(int, uint64 *);
int             fetchstr(uint64, char*, int);
int             fetchaddr(uint64, uint64*);
void            syscall();

// trap.c
extern uint     ticks;
void            trapinit(void);
void            trapinithart(void);
extern struct spinlock tickslock;
void            prepare_return(void);

// uart.c
void            uartinit(void);
void            uartintr(void);
int             uartwrite(char [], int);
void            uartputc_sync(int);

// vm.c
void            kvminit(void);
void            kvminithart(void);
void            kvmmap(pagetable_t, uint64, uint64, uint64, int);
int             mappages(pagetable_t, uint64, uint64, uint64, int);
pagetable_t     uvmcreate(void);
uint64          uvmalloc(pagetable_t, uint64, uint64, int);
uint64          uvmdealloc(pagetable_t, uint64, uint64);
int             uvm_stack_reserve(pagetable_t, uint64, uint64);
int             uvm_stack_copyout(pagetable_t, uint64, uint64, char *, uint64);
struct mm_context;
int             uvmcopy(struct mm_context *, pagetable_t, uint64, int);
void            uvm_cow_restore(struct mm_context *);
uint64          vm_write_page_locked(struct mm_context *, uint64, pte_t *);
void            uvmfree(pagetable_t);
void            uvmfree_final(pagetable_t, uint64);
void            uvmprune(pagetable_t);
uint64          uvmunmap(pagetable_t, uint64, uint64, int);
uint64          uvmunmap_shared(pagetable_t, uint64, uint64, uint64 *);
void            uvmclear(pagetable_t, uint64);
pte_t *         walk(pagetable_t, uint64, int);
uint64          walkaddr(pagetable_t, uint64);
char*           vm_resident_span_irqoff(pagetable_t, uint64, uint64, int);
int             vm_resident_pages_irqoff(pagetable_t, uint64, uint, int, char **);
int             copyout(pagetable_t, uint64, uint64, char *, uint64);
int             copyin(pagetable_t, uint64, char *, uint64, uint64);
int             copyinstr(pagetable_t, uint64, char *, uint64, uint64);
int             ismapped(pagetable_t, uint64);
uint64          vmfault(pagetable_t, uint64, uint64, int);
// Access is one Linux protection bit: read=1, write=2, instruction=4.
uint64          vmfault_access(pagetable_t, uint64, uint64, uint);
int             vmfault_user(struct proc *, uint64, uint);

// virtio_disk.c
void            virtio_disk_init(void);
void            virtio_disk_rw(struct buf *, int);
void            virtio_disk_intr(void);

struct native_space;
int             native_statfs(struct native_space*);

// number of elements in fixed-size array
void            proc_publish_vm(struct proc*);
#define NELEM(x) (sizeof(x) / sizeof((x)[0]))

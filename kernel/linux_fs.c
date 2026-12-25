#include "types.h"
#include "param.h"
#include "arch.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "fs.h"
#include "stat.h"
#include "sleeplock.h"
#include "file.h"
#include "fcntl.h"
#include "ext4_ro.h"
#include "virtio_ro.h"
#include "linux_system.h"
#include "linux_mount.h"
#include "linux_dac.h"

static struct sleeplock namespace_lock;

// One positive native directory type, never an inode or an access decision.
// Mount routing runs before this hint. Native directory writers invalidate it
// under their inode lock, including writers outside the Linux namespace lock.
static struct {
  struct spinlock lock;
  uint64 epoch;
  char path[MAXPATH];
} native_dir;

void linux_fs_init(void)
{
  initsleeplock(&namespace_lock, "Linux namespace");
  initlock(&native_dir.lock, "native directory hint");
}

void
linux_native_dir_changed(void)
{
  acquire(&native_dir.lock);
  native_dir.path[0] = 0;
  native_dir.epoch++;
  release(&native_dir.lock);
}
void linux_namespace_lock(void) { acquiresleep(&namespace_lock); }
void linux_namespace_unlock(void) { releasesleep(&namespace_lock); }

struct linux_dac_cred
linux_fs_dac_cred(const struct proc *p)
{
  return (struct linux_dac_cred){
    .uid = p->uids.filesystem, .gid = p->gids.filesystem,
    .groups = p->supplementary_groups, .caps = p->caps.effective,
  };
}

static int
ext4_errno(int rc)
{
  if (rc == EXT4_RO_NOT_FOUND) return -2;
  if (rc == EXT4_RO_NOT_DIR) return -20;
  if (rc == EXT4_RO_UNSUPPORTED) return -95;
  return -5;
}

// No caller transaction is held: each native lookup owns its short operation.
// Components already followed by the caller contain no unresolved symlinks.
static int
lookup_raw(const char *path, int *type, char *target, struct linux_proc_fd_ref *fdref,
           int keep_expiry)
{
  int rw = ext4_rw_lookup(path, type, target, keep_expiry, &fdref->ext4_missing);
  if (rw != 1) return rw;
  struct linux_mount *mount;struct fat16_node node;
  int fat=linux_fat_lookup(path,&mount,&node);
  if(fat!=1) {
    if(fat)return fat;
    *type=(node.attr&FAT16_ATTR_DIRECTORY)?T_DIR:T_FILE;
    linux_mount_put(mount);return 0;
  }
  if (linux_virtual_path(path)) {
    int kind,pid,rc=linux_proc_lookup_fdref(path,&kind,&pid,fdref);
    if(rc)return rc;
    *type=linux_proc_is_dir(kind)?T_DIR:
          (kind==PROC_SELF || kind==PROC_EXE || kind==PROC_FD ||
           linux_proc_namespace(kind))?T_SYMLINK:T_FILE;
    if (target && kind == PROC_SELF) {
      rc = linux_proc_readlink(kind, pid, target, MAXPATH - 1);
      if (rc < 0) return rc;
      target[rc] = 0;
    }
    // A final executable magic link must reach the backend as an object,
    // never be expanded to a pathname that unlink/rename can redirect.
    if (target && (kind == PROC_EXE || linux_proc_namespace(kind))) return 1;
    return 0;
  }
  uint64 epoch = 0;
  if (path[0] == '/') {
    acquire(&native_dir.lock);
    epoch = native_dir.epoch;
    int hit = !strncmp(native_dir.path, path, MAXPATH);
    release(&native_dir.lock);
    if (hit) {
      *type = T_DIR;
      return 0;
    }
  }
  begin_op();
  struct inode *ip = linux_overlay_compatible(path) ? namei((char *)path) : 0;
  if (ip) {
    ilock(ip);
    *type = ip->type;
    if (*type == T_DIR && ip->nlink && path[0] == '/' && strlen(path) < MAXPATH) {
      acquire(&native_dir.lock);
      if (native_dir.epoch == epoch)
        safestrcpy(native_dir.path, path, sizeof(native_dir.path));
      release(&native_dir.lock);
    }
    int error = 0;
    if (target && ip->type == T_SYMLINK) {
      if (!ip->size || ip->size >= MAXPATH) error = ip->size ? -36 : -2;
      else if (readi(ip, 0, (uint64)target, 0, ip->size) != ip->size) error = -5;
      else { target[ip->size] = 0; if (strlen(target) != ip->size) error = -5; }
    }
    iunlockput(ip);
    end_op();
    return error;
  }
  end_op();
  struct ext4_ro_volume volume;
  struct ext4_ro_inode inode;
  int rc = linux_ext4_open(path, &volume, &inode);
  if (rc) return ext4_errno(rc);
  uint mode = inode.mode & 0170000;
  *type = mode == 0040000 ? T_DIR : mode == 0120000 ? T_SYMLINK :
          mode == 0100000 ? T_FILE : T_DEVICE;
  if (target && *type == T_SYMLINK) {
    if (!inode.size || inode.size >= MAXPATH) return inode.size ? -36 : -2;
    void *scratch = kalloc();
    if (!scratch) return -12;
    uint actual = 0;
    rc = ext4_ro_readlink(&volume, &inode, target, inode.size, scratch, &actual);
    kfree(scratch);
    if (rc) return ext4_errno(rc);
    if (actual != inode.size) return -5;
    target[actual] = 0;
    if (strlen(target) != actual) return -5;
  }
  return 0;
}

// The caller holds the namespace lock and has resolved the path already.
int
linux_lookup_existing_path(const char *path)
{
  int type;
  struct linux_proc_fd_ref fdref = {0};
  int rc = lookup_raw(path, &type, 0, &fdref, 0);
  if (fdref.file) fileclose(fdref.file);
  return rc;
}

static int
path_mount(const char *path)
{
  enum { ROOT_MOUNT, FAT_MOUNT, PROC_MOUNT };
  uint mount = ext4_rw_mount_id(path);
  if (mount) return mount;
  if (linux_fat_covered(path)) return FAT_MOUNT;
  if (linux_virtual_path(path)) return PROC_MOUNT;
  return ROOT_MOUNT;
}

// The namespace lock keeps the cached path and its real directory stable.
static int
check_native_directory(const char *path, struct inode *anchor)
{
  if (path_mount(path)) return -2;
  begin_op();
  struct inode *ip = namei((char *)path);
  int match = ip == anchor;
  if (ip) iput(ip);
  end_op();
  return match ? 0 : -2;
}

static int
check_ext4_directory(const char *path, struct ext4_rw_mount *mount, uint64 ino)
{
  struct file metadata = {0};
  int rc = ext4_rw_metadata(path, &metadata);
  if (rc) return rc == 1 ? -2 : rc;
  int match = metadata.rw_mount == mount && metadata.rw_stat.ino == ino &&
              (metadata.rw_stat.mode & 0170000) == 0040000;
  ext4_rw_put(&metadata);
  return match ? 0 : -2;
}

static int
check_fat_directory(const char *path, struct linux_mount *mount, uint64 entry)
{
  struct linux_mount *actual;
  struct fat16_node node;
  int rc = linux_fat_lookup(path, &actual, &node);
  if (rc) return rc == 1 ? -2 : rc;
  // FAT already prohibits removing/reusing an open or cwd directory entry.
  int match = actual == mount && node.entry_offset == entry &&
              (node.attr & FAT16_ATTR_DIRECTORY);
  linux_mount_put(actual);
  return match ? 0 : -2;
}

static int
resolve_path(const char *cwd, const char *input, char *out, int follow_final,
             uint resolve, const struct linux_dac_cred *search, char **pathname_page,
             struct linux_proc_fd_ref *fdref_out)
{
  if (!input || !*input) return -2;
  uint length = strlen(input);
  if (length >= PGSIZE || strlen(cwd) >= MAXPATH) return -36;
  // Filesystem lookups can sleep. There is no cache-only path walker.
  if (resolve & LINUX_RESOLVE_CACHED) return -11;
  int beneath = resolve & LINUX_RESOLVE_BENEATH;
  int in_root = resolve & LINUX_RESOLVE_IN_ROOT;
  int no_xdev = resolve & LINUX_RESOLVE_NO_XDEV;
  int no_symlinks = resolve & LINUX_RESOLVE_NO_SYMLINKS;
  int mountpoint = resolve & LINUX_RESOLVE_MOUNTPOINT;
  char pending[MAXPATH], target[MAXPATH];
  char *path = pending;
  if (length >= sizeof(pending)) {
    *pathname_page = kalloc();
    if (!*pathname_page) return -12;
    path = *pathname_page;
  }
  memmove(path, input, length + 1);
  safestrcpy(out, *input == '/' && !in_root ? "/" : cwd, MAXPATH);
  int n = strlen(out), links = 0, force_directory = 0;
  int scope_end = beneath || in_root ? n : 1;
  int start_mount = no_xdev ? path_mount(out) : 0;
  while (*path) {
    while (*path == '/') path++;
    if (!*path) break;
    // Search the directory reached by the previous step, even for "." or
    // "..". A relative lookup starts with its cwd or directory descriptor.
    if (search) {
      int error = linux_search_directory(out, search);
      if (error) return error;
    }
    const char *part = path;
    int len = 0;
    while (*path && *path != '/') { path++; len++; }
    int slash = *path == '/';
    char *rest = path;
    while (*rest == '/') rest++;
    int more = *rest != 0;
    if (len == 1 && part[0] == '.') continue;
    if (len == 2 && part[0] == '.' && part[1] == '.') {
      if (n == scope_end) {
        if (beneath) return -18;
        continue;
      }
      if (n > 1) {
        while (n > 1 && out[n-1] != '/') n--;
        if (n > 1) n--;
      }
      out[n] = 0;
      if (no_xdev && path_mount(out) != start_mount) return -18;
      continue;
    }
    int parent = n;
    if (n + (n > 1) + len >= MAXPATH) return -36;
    if (n > 1) out[n++] = '/';
    memmove(out + n, part, len);
    n += len;
    out[n] = 0;
    if (no_xdev && path_mount(out) != start_mount) return -18;
    int type = 0;
    // -1 is used by namespace mutations: a final link with a trailing slash
    // is ENOTDIR, rather than an instruction to mutate its target directory.
    int follow = more || follow_final > 0 ||
                 (follow_final == 0 && (slash || force_directory));
    struct linux_proc_fd_ref fdref = {0};
    int error = lookup_raw(out, &type, follow && !no_symlinks ? target : 0,
                           &fdref, mountpoint);
    if (error == 1 || fdref.file) {
      int rc = 0;
      if (follow) {
        if (no_symlinks || (resolve & LINUX_RESOLVE_NO_MAGICLINKS)) rc = -40;
        // The supported proc targets are outside the proc mount.
        else if (no_xdev || beneath || in_root) rc = -18;
        else if (fdref.file && (!fdref_out || fdref.file->type != FD_MEMFD)) rc = -95;
      }
      if (!rc && (more || slash || force_directory)) rc = -20;
      if (fdref.file) {
        if (!rc && fdref_out) *fdref_out = fdref;
        else fileclose(fdref.file);
      }
      // The final magic link is followed by the object consumer.
      return rc;
    }
    if (error == -2 && !more && !mountpoint) {
      if (fdref_out && !slash && !force_directory)
        fdref_out->ext4_missing = fdref.ext4_missing;
      // Creation callers may materialise the final component. Keep a trailing
      // slash so file creation cannot erase a directory-only request.
      if (slash || force_directory) {
        if (n + 1 >= MAXPATH) return -36;
        out[n++] = '/'; out[n] = 0;
      }
      return 0;
    }
    if (error) return error;
    if (!more && follow_final < 0 && slash && type == T_SYMLINK) return -20;
    if (type == T_SYMLINK && follow) {
      if (no_symlinks) return -40;
      if (++links > 40) return -40;
      uint target_length = strlen(target), tail = strlen(rest);
      uint prefix = target_length + !!tail;
      if (prefix + tail >= PGSIZE) return -36;
      char *expanded = pending;
      if (prefix + tail >= sizeof(pending)) {
        if (!*pathname_page) *pathname_page = kalloc();
        if (!*pathname_page) return -12;
        expanded = *pathname_page;
      }
      // The remainder can already point into this buffer. Move it before
      // writing the target; otherwise expansion could overwrite its source.
      memmove(expanded + prefix, rest, tail + 1);
      memmove(expanded, target, target_length);
      if (tail) expanded[target_length] = '/';
      if (target[0] == '/') {
        if (beneath) return -18;
        n = scope_end;
        out[n] = 0;
        if (no_xdev && path_mount(out) != start_mount) return -18;
      } else {
        n = parent;
        out[n] = 0;
      }
      if (!more && slash) force_directory = 1;
      path = expanded;
      continue;
    }
    if ((more || slash || force_directory) && type != T_DIR) return -20;
  }
  out[n] = 0;
  return 0;
}

static int
resolve_from(const char *cwd, const char *input, char *out, int follow_final,
             uint resolve, const struct linux_dac_cred *search,
             struct linux_proc_fd_ref *fdref)
{
  // Keep the backend's fixed-size canonical path. The raw operand and
  // unconsumed symlink suffixes can use a full page independently of it.
  char *pathname_page = 0;
  int rc = resolve_path(cwd, input, out, follow_final, resolve, search, &pathname_page, fdref);
  if (pathname_page) kfree(pathname_page);
  return rc;
}

int
linux_abspath_from(const char *cwd, const char *path, char *out)
{
  return resolve_from(cwd, path, out, 1, 0, 0, 0);
}

int
linux_abspath(const char *path, char *out)
{
  return linux_resolve_at_flags(LINUX_AT_FDCWD, path, out, 1);
}

int
linux_resolve_at_flags(int dirfd, const char *input, char *out, int follow_final)
{
  return linux_resolve_at_open(dirfd, input, out, follow_final, 0);
}

static int
resolve_from_fd(struct file *f, const char *input, char *out, int follow_final,
                uint resolve, const struct linux_dac_cred *search,
                struct linux_proc_fd_ref *fdref);

static int
resolve_at(int dirfd, const char *input, char *out, int follow_final,
           uint resolve, const struct linux_dac_cred *search,
           struct linux_proc_fd_ref *fdref)
{
  char cwd[MAXPATH];
  struct proc *p = myproc();
  if (input[0] == '/' && (resolve & LINUX_RESOLVE_BENEATH)) return -18;
  if (input[0] == '/' && !(resolve & LINUX_RESOLVE_IN_ROOT))
    safestrcpy(cwd, "/", sizeof(cwd));
  else if (dirfd == LINUX_AT_FDCWD) {
    struct inode *cwd_ip;
    int backend, valid;
    acquire(&p->fs->lock);
    cwd_ip=idup(p->fs->cwd);
    backend=p->fs->linux_cwd_backend;
    valid=p->fs->linux_cwd_valid;
    struct ext4_rw_mount *rw_mount = p->fs->cwd_rw_mount;
    uint rw_ino = p->fs->cwd_ext4_ino;
    struct linux_mount *fat_mount = p->fs->cwd_mount;
    uint64 fat_entry = p->fs->cwd_fat_entry;
    int removed=backend==CWD_EXT4_RW && !rw_ino;
    safestrcpy(cwd, p->fs->linux_cwd, sizeof(cwd));
    release(&p->fs->lock);
    if(backend == CWD_NATIVE){ilock(cwd_ip);removed=!cwd_ip->nlink;iunlock(cwd_ip);}
    int rc = 0;
    if (search && valid && !removed) {
      if (backend == CWD_NATIVE) rc = check_native_directory(cwd, cwd_ip);
      else if (backend == CWD_EXT4_RW) rc = check_ext4_directory(cwd, rw_mount, rw_ino);
      else if (backend == CWD_FAT) rc = check_fat_directory(cwd, fat_mount, fat_entry);
      else if (backend == CWD_EXT4_RO && path_mount(cwd)) rc = -2;
    }
    begin_op(); iput(cwd_ip); end_op();
    if (removed) return -2;
    if (!valid) return -36;
    if (rc) return rc;
  } else {
    struct file *f = proc_fdget_any(p, dirfd);
    if (!f) return -9;
    int rc = resolve_from_fd(f, input, out, follow_final, resolve, search, fdref);
    fileclose(f);
    return rc;
  }
  return resolve_from(cwd, input, out, follow_final, resolve, search, fdref);
}

int
linux_resolve_at_open(int dirfd, const char *input, char *out, int follow_final,
                      uint resolve)
{
  return resolve_at(dirfd, input, out, follow_final, resolve, 0, 0);
}

int
linux_resolve_at_dac(int dirfd, const char *input, char *out, int follow_final,
                     uint resolve, const struct linux_dac_cred *cred)
{
  return resolve_at(dirfd, input, out, follow_final, resolve, linux_dac_search_cred(cred), 0);
}

// A successful proc fd result gives the caller the slot's held file reference.
int
linux_resolve_at_fdref(int dirfd, const char *input, char *out, int follow_final,
                       uint resolve, const struct linux_dac_cred *cred,
                       struct linux_proc_fd_ref *fdref)
{
  *fdref = (struct linux_proc_fd_ref){0};
  return resolve_at(dirfd, input, out, follow_final, resolve,
                    cred ? linux_dac_search_cred(cred) : 0, fdref);
}

// The caller holds the directory reference while resolving its operand.
int
linux_resolve_from_fd(struct file *f, const char *input, char *out, int follow_final)
{
  return resolve_from_fd(f, input, out, follow_final, 0, 0, 0);
}

int
linux_resolve_from_fd_dac(struct file *f, const char *input, char *out, int follow_final,
                          const struct linux_dac_cred *cred)
{
  return resolve_from_fd(f, input, out, follow_final, 0, linux_dac_search_cred(cred), 0);
}

static int
resolve_from_fd(struct file *f, const char *input, char *out, int follow_final,
                uint resolve, const struct linux_dac_cred *search,
                struct linux_proc_fd_ref *fdref)
{
  char cwd[MAXPATH];
  if (filegetpath(f, cwd) < 0) return -20;
  int directory = 0;
  int removed = 0;
  uint64 rw_ino = 0;
  if (f->type == FD_INODE) {
    ilock(f->ip);
    directory = f->ip->type == T_DIR;
    removed = !f->ip->nlink;
    iunlock(f->ip);
  } else if (f->type == FD_FAT) {
    directory = !!(f->fat_node.attr & FAT16_ATTR_DIRECTORY);
  } else if (f->type == FD_EXT4_RW) {
    directory = (f->rw_stat.mode & 0170000) == 0040000;
    if (directory && !(resolve & LINUX_RESOLVE_CACHED)) {
      struct ext4_rw_stat s;
      int error = ext4_rw_stat(f, &s);
      if (error) return error == -116 ? -2 : error;
      removed = !s.nlink;
      rw_ino = s.ino;
    }
  } else if (f->type == FD_PROC) {
    directory = linux_proc_is_dir(f->special_kind);
  } else if (f->type == FD_EXT4) {
    directory = (f->ext4_inode.mode & 0170000) == 0040000;
  }
  if (removed) return -2;
  if (!directory) return -20;
  if (search) {
    int rc = 0;
    if (f->type == FD_INODE) rc = check_native_directory(cwd, f->ip);
    else if (f->type == FD_EXT4_RW) rc = check_ext4_directory(cwd, f->rw_mount, rw_ino);
    else if (f->type == FD_FAT) rc = check_fat_directory(cwd, f->mount, f->fat_node.entry_offset);
    else if (f->type == FD_EXT4 && path_mount(cwd)) rc = -2;
    if (rc) return rc;
  }
  return resolve_from(cwd, input, out, follow_final, resolve, search, fdref);
}

// Native lookup also rejects long components. Keep this explicit check so
// Linux callers can distinguish ENAMETOOLONG from a missing overlay entry.
int
linux_overlay_compatible(const char *path)
{
  int len = 0;
  for (; *path; path++) {
    if (*path == '/') len = 0;
    else if (++len > DIRSIZ) return 0;
  }
  return 1;
}

int
linux_ext4_open(const char *path, struct ext4_ro_volume *volume,
                struct ext4_ro_inode *inode)
{
  // The read-only lower layer is optional. Absence is a namespace miss;
  // an online transport/read/parser failure remains an actual error.
  if (!virtio_ro_available())
    return virtio_ro_present() ? EXT4_RO_IO : EXT4_RO_NOT_FOUND;
  void *scratch = kalloc();
  if (!scratch) return EXT4_RO_IO;
  memset(volume, 0, sizeof(*volume));
  volume->read = virtio_ro_read;
  volume->capacity = virtio_ro_capacity();
  int rc = ext4_ro_geometry_read_scratch(volume->read, 0, volume->capacity,
                                          &volume->geometry, scratch);
  if (!rc) rc = ext4_ro_open(volume, path, scratch, inode);
  kfree(scratch);
  return rc;
}

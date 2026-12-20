#include "namespace.h"
#include "alloc.h"
#include "errno.h"
#include "object.h"
#include "timestamp.h"
#include <ext4_errno.h>
#include <ext4_fs.h>
#include <ext4_inode.h>
#include <ext4_misc.h>
#include <ext4_oflags.h>
#include <ext4_super.h>
#include <ext4_xattr.h>
#include <string.h>

#define PATH_LIMIT 1024U

static uint32_t orphan_serial;

static int path_entry(const char *path, uint32_t *inode, uint8_t *type);
static int rename_one(const char *old_path, const char *new_path, int is_dir);

struct whu_lwext4_dir {
  struct whu_lwext4_volume *volume;
  struct whu_lwext4_object *object;
  ext4_dir directory;
  int closed;
};

static int enter(struct whu_lwext4_volume *volume)
{
  if (!volume || volume->state != WHU_LWEXT4_VOLUME_MOUNTED ||
      !volume->sleep_locks || !volume->sleep_locks->lock ||
      !volume->sleep_locks->unlock)
    return -22;
  volume->sleep_locks->lock(volume->lock_context);
  if (volume->state != WHU_LWEXT4_VOLUME_MOUNTED) {
    volume->sleep_locks->unlock(volume->lock_context);
    return -22;
  }
  return 0;
}

static void leave(struct whu_lwext4_volume *volume)
{
  volume->sleep_locks->unlock(volume->lock_context);
}

static int enter_writable(struct whu_lwext4_volume *volume)
{
  int error = enter(volume);
  if (!error && volume->blockdev.device.fs->read_only) {
    leave(volume);
    return -30;
  }
  return error;
}

int
whu_lwext4_path_validate(const struct whu_lwext4_volume *volume,
                         const char *path)
{
  size_t root_length, i;
  if (!volume || !path || !path[0] || whu_lwext4_path_is_internal(path))
    return -22;
  if (strlen(path) >= PATH_LIMIT) return -36;
  root_length = strlen(volume->mount_path);
  while (root_length > 1 && volume->mount_path[root_length - 1] == '/')
    root_length--;
  if (strncmp(path, volume->mount_path, root_length) ||
      (root_length > 1 && path[root_length] != '\0' &&
       path[root_length] != '/'))
    return -22;
  for (i = root_length; path[i];) {
    size_t start, component_length;
    while (path[i] == '/') i++;
    start = i;
    while (path[i] && path[i] != '/') i++;
    component_length = i - start;
    /* The pinned ext4_path_check scans at most 255 bytes including the
     * component terminator, so its path APIs accept at most 254 bytes. */
    if (component_length > 254) return -36;
    if (component_length == 2 && path[start] == '.' && path[start + 1] == '.')
      return -22;
  }
  return 0;
}

static void hex_digit(char *out, uint64_t value, unsigned digits)
{
  static const char chars[] = "0123456789abcdef";
  while (digits) {
    digits--;
    out[digits] = chars[value & 15U];
    value >>= 4;
  }
}

static int reserve_orphan_name(struct whu_lwext4_volume *volume,
                               struct whu_lwext4_object *object,
                               char *path, size_t capacity)
{
  static const char suffix[] = WHU_LWEXT4_ORPHAN_PREFIX;
  size_t root_length = strlen(volume->mount_path);
  const unsigned gen_digits = 16, ino_digits = 8, serial_digits = 8;
  size_t needed = root_length + sizeof(suffix) - 1 + gen_digits + 1 +
                  ino_digits + 1 + serial_digits + 1;
  if (needed > capacity) return -36;
  memcpy(path, volume->mount_path, root_length);
  memcpy(path + root_length, suffix, sizeof(suffix) - 1);
  for (unsigned attempt = 0; attempt < 256; attempt++) {
    ext4_file probe;
    size_t pos = root_length + sizeof(suffix) - 1;
    int error;
    uint32_t serial = ++orphan_serial;
    hex_digit(path + pos, whu_lwext4_object_generation(object), gen_digits);
    pos += gen_digits;
    path[pos++] = '-';
    hex_digit(path + pos, whu_lwext4_object_inode(object), ino_digits);
    pos += ino_digits;
    path[pos++] = '-';
    hex_digit(path + pos, serial, serial_digits);
    pos += serial_digits;
    path[pos] = '\0';
    error = ext4_fopen2(&probe, path, O_RDONLY);
    if (error == ENOENT) return 0;
    if (error != EOK) return whu_lwext4_to_linux_errno(error);
    (void)ext4_fclose(&probe);
  }
  return -28;
}

// The mount gate protects the name and object table until unlink completes.
// With no live identities, no open handle or mapping can need an orphan.
int
whu_lwext4_unlink_regular(struct whu_lwext4_volume *volume, const char *path,
                          uint32_t inode, int *open_handles)
{
  int error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  error = enter_writable(volume);
  if (error) return error;
  if (!inode || volume->live_objects) {
    leave(volume);
    return whu_lwext4_unlink_open(volume, path, open_handles);
  }
  uint16_t links = 0;
  if (open_handles) *open_handles = 0;
  error = whu_lwext4_to_linux_errno(ext4_fremove_checked(path, inode, &links));
  if (!error && volume->inode_event) {
    volume->inode_event(volume->generation, inode, WHU_LWEXT4_INODE_LINK_COUNT);
    if (links == 1)
      volume->inode_event(volume->generation, inode, WHU_LWEXT4_INODE_REMOVED);
  }
  leave(volume);
  return error;
}

int
whu_lwext4_unlink_open(struct whu_lwext4_volume *volume, const char *path,
                      int *open_handles)
{
  struct ext4_inode raw_inode;
  struct ext4_sblock *superblock;
  uint32_t inode;
  struct whu_lwext4_object *object = 0;
  char orphan_path[WHU_LWEXT4_ORPHAN_PATH_MAX];
  int error, result;
  error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  error = enter_writable(volume);
  if (error) return error;
  error = ext4_get_sblock(volume->mount_path, &superblock);
  if (!error) error = ext4_raw_inode_fill(path, &inode, &raw_inode);
  if (error != EOK) {
    leave(volume);
    return whu_lwext4_to_linux_errno(error);
  }
  if (ext4_inode_is_type(superblock, &raw_inode, EXT4_INODE_MODE_DIRECTORY)) {
    leave(volume);
    return -21;
  }
  error = whu_lwext4_object_get(volume, inode, &object);
  if (error) {
    leave(volume);
    return error;
  }

  int deferred = whu_lwext4_object_has_other_refs(object);
  if (open_handles)
    *open_handles = deferred ? whu_lwext4_object_open_count(object) : 0;
  if (deferred) {
    error = whu_lwext4_object_get_orphan(object, orphan_path,
                                          sizeof(orphan_path));
    if (error == -2) {
      error = reserve_orphan_name(volume, object, orphan_path,
                                  sizeof(orphan_path));
      if (!error) error = whu_lwext4_object_set_orphan(object, orphan_path);
      if (!error) {
        error = ext4_frename(path, orphan_path);
        if (error != EOK) {
          (void)whu_lwext4_object_clear_orphan(object);
          error = whu_lwext4_to_linux_errno(error);
        }
      }
    } else if (!error) {
      error = ext4_fremove(path);
      error = whu_lwext4_to_linux_errno(error);
    }
  } else {
    error = whu_lwext4_to_linux_errno(ext4_fremove(path));
  }
  if (!error && volume->inode_event) {
    volume->inode_event(volume->generation, inode, WHU_LWEXT4_INODE_LINK_COUNT);
    if (!deferred && ext4_inode_get_links_cnt(&raw_inode) == 1)
      volume->inode_event(volume->generation, inode, WHU_LWEXT4_INODE_REMOVED);
  }
  result = whu_lwext4_object_put(object);
  leave(volume);
  return error ? error : result;
}

int
whu_lwext4_unlink(struct whu_lwext4_volume *volume, const char *path)
{
  return whu_lwext4_unlink_open(volume, path, NULL);
}

static int
create_node(struct whu_lwext4_volume *volume, const char *path, uint32_t mode,
            int type, uint32_t dev)
{
  ext4_file file;
  struct ext4_inode raw_inode;
  uint32_t inode;
  int error;
  if (mode & ~07777U) return -22;
  error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  error = enter_writable(volume);
  if (error) return error;
  error = ext4_raw_inode_fill(path, &inode, &raw_inode);
  if (error == EOK) {
    leave(volume);
    return -17;
  }
  if (error != ENOENT) {
    leave(volume);
    return whu_lwext4_to_linux_errno(error);
  }
  if (type == EXT4_DE_FIFO) {
    error = ext4_fmkfifo(path);
  } else if (type == EXT4_DE_REG_FILE) {
    error = ext4_fopen2(&file, path, O_CREAT | O_EXCL | O_RDWR);
    if (error == EOK) {
      error = ext4_fclose(&file);
      if (error != EOK) (void)ext4_fremove(path);
    }
  } else {
    error = ext4_mknod(path, type, dev);
  }
  if (error == EOK) {
    error = ext4_mode_set(path, mode);
    if (error != EOK) (void)ext4_fremove(path);
  }
  leave(volume);
  return whu_lwext4_to_linux_errno(error);
}

int
whu_lwext4_create_file(struct whu_lwext4_volume *volume, const char *path,
                       uint32_t mode)
{
  return create_node(volume, path, mode, EXT4_DE_REG_FILE, 0);
}

int
whu_lwext4_create_fifo(struct whu_lwext4_volume *volume, const char *path,
                       uint32_t mode)
{
  return create_node(volume, path, mode, EXT4_DE_FIFO, 0);
}

int
whu_lwext4_create_special(struct whu_lwext4_volume *volume, const char *path,
                          uint32_t mode, uint32_t dev)
{
  int type;
  switch (mode & EXT4_INODE_MODE_TYPE_MASK) {
  case EXT4_INODE_MODE_CHARDEV: type = EXT4_DE_CHRDEV; break;
  case EXT4_INODE_MODE_BLOCKDEV: type = EXT4_DE_BLKDEV; break;
  case EXT4_INODE_MODE_SOCKET: type = EXT4_DE_SOCK; break;
  default: return -22;
  }
  return create_node(volume, path, mode & 07777, type, dev);
}

int
whu_lwext4_lookup(struct whu_lwext4_volume *volume, const char *path,
                  uint32_t *inode, uint32_t *mode)
{
  struct ext4_inode raw_inode;
  struct ext4_sblock *superblock;
  if (!inode || !mode) return -22;
  int error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  // This interface looks up a named entry; mount-root metadata is queried
  // separately. path_validate already rejects all ".." components.
  size_t length = strlen(path);
  if (path[length - 1] == '/' ||
      (length >= 2 && path[length - 1] == '.' && path[length - 2] == '/'))
    return -22;
  error = enter(volume);
  if (error) return error;
  // The raw lookup returns the final inode itself, including a symlink.
  error = ext4_get_sblock(volume->mount_path, &superblock);
  if (!error) error = ext4_raw_inode_fill(path, inode, &raw_inode);
  if (!error) *mode = ext4_inode_get_mode(superblock, &raw_inode);
  leave(volume);
  return whu_lwext4_to_linux_errno(error);
}

int
whu_lwext4_mkdir(struct whu_lwext4_volume *volume, const char *path)
{
  int error;
  error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  error = enter_writable(volume);
  if (error) return error;
  error = whu_lwext4_to_linux_errno(ext4_dir_mk(path));
  leave(volume);
  return error;
}

int
whu_lwext4_rmdir(struct whu_lwext4_volume *volume, const char *path)
{
  ext4_dir directory;
  struct whu_lwext4_object *object = 0;
  const ext4_direntry *entry;
  char orphan_path[WHU_LWEXT4_ORPHAN_PATH_MAX];
  int nonempty = 0, error, close_error;
  error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  error = enter_writable(volume);
  if (error) return error;
  error = ext4_dir_open(&directory, path);
  if (error != EOK) {
    leave(volume);
    return whu_lwext4_to_linux_errno(error);
  }
  error = whu_lwext4_object_get(volume, directory.f.inode, &object);
  if (error) {
    (void)ext4_dir_close(&directory);
    leave(volume);
    return error;
  }
  while ((entry = ext4_dir_entry_next(&directory)) != 0) {
    if ((entry->name_length == 1 && entry->name[0] == '.') ||
        (entry->name_length == 2 && entry->name[0] == '.' &&
         entry->name[1] == '.'))
      continue;
    nonempty = 1;
    break;
  }
  if (!nonempty && directory.next_off != UINT64_MAX)
    error = -5;
  else
    error = 0;
  close_error = ext4_dir_close(&directory);
  if (nonempty) error = -39;
  else if (!error && close_error != EOK)
    error = whu_lwext4_to_linux_errno(close_error);
  if (!error && whu_lwext4_object_open_count(object)) {
    error = reserve_orphan_name(volume, object, orphan_path, sizeof(orphan_path));
    if (!error)
      error = whu_lwext4_object_set_removed_directory(object, orphan_path);
    if (!error) {
      error = rename_one(path, orphan_path, 1);
      if (error) (void)whu_lwext4_object_clear_orphan(object);
    }
  } else if (!error) {
    error = whu_lwext4_to_linux_errno(ext4_dir_rm(path));
    if (!error && volume->inode_event)
      volume->inode_event(volume->generation, whu_lwext4_object_inode(object),
                          WHU_LWEXT4_INODE_REMOVED);
  }
  {
    int put_error = whu_lwext4_object_put(object);
    if (!error) error = put_error;
  }
  leave(volume);
  return error;
}

static int path_entry(const char *path, uint32_t *inode, uint8_t *type)
{
  char parent[PATH_LIMIT];
  const char *slash, *name;
  size_t parent_length, name_length;
  ext4_dir directory;
  const ext4_direntry *entry;
  int error, close_error;
  slash = 0;
  for (const char *cursor = path; *cursor; cursor++)
    if (*cursor == '/') slash = cursor;
  if (!slash || !slash[1]) return -22;
  name = slash + 1;
  name_length = strlen(name);
  if (name_length > 255 ||
      (name_length == 1 && name[0] == '.') ||
      (name_length == 2 && name[0] == '.' && name[1] == '.'))
    return -22;
  parent_length = (size_t)(slash - path) + 1;
  if (!parent_length || parent_length >= sizeof(parent)) return -36;
  memcpy(parent, path, parent_length);
  parent[parent_length] = '\0';
  error = ext4_dir_open(&directory, parent);
  if (error != EOK) return whu_lwext4_to_linux_errno(error);
  error = -2;
  while ((entry = ext4_dir_entry_next(&directory)) != 0) {
    if (entry->name_length == name_length &&
        memcmp(entry->name, name, name_length) == 0) {
      *inode = entry->inode;
      *type = entry->inode_type;
      error = 0;
      break;
    }
  }
  if (error == -2 && directory.next_off != UINT64_MAX) error = -5;
  close_error = ext4_dir_close(&directory);
  if (!error && close_error != EOK)
    error = whu_lwext4_to_linux_errno(close_error);
  return error;
}

static int directory_empty(const char *path)
{
  ext4_dir directory;
  const ext4_direntry *entry;
  int error = ext4_dir_open(&directory, path);
  if (error != EOK) return whu_lwext4_to_linux_errno(error);
  error = 0;
  while ((entry = ext4_dir_entry_next(&directory)) != 0) {
    if ((entry->name_length == 1 && entry->name[0] == '.') ||
        (entry->name_length == 2 && entry->name[0] == '.' &&
         entry->name[1] == '.'))
      continue;
    error = -39;
    break;
  }
  if (!error && directory.next_off != UINT64_MAX) error = -5;
  {
    int close_error = ext4_dir_close(&directory);
    if (!error && close_error != EOK)
      error = whu_lwext4_to_linux_errno(close_error);
  }
  return error;
}

static int rename_one(const char *old_path, const char *new_path, int is_dir)
{
#ifdef WHU_LWEXT4_TEST_HOOKS
  extern int whu_lwext4_test_rename_fault(const char *, const char *);
  int injected = whu_lwext4_test_rename_fault(old_path, new_path);
  if (injected) return injected;
#endif
  int error = is_dir ? ext4_dir_mv(old_path, new_path) :
                       ext4_frename(old_path, new_path);
  return whu_lwext4_to_linux_errno(error);
}

static int path_is_descendant(const char *parent, const char *candidate)
{
  size_t length = strlen(parent);
  const char *suffix;
  while (length > 1 && parent[length - 1] == '/') length--;
  if (length == 1 && parent[0] == '/')
    return candidate[0] == '/' && candidate[1] != '\0';
  if (strncmp(parent, candidate, length)) return 0;
  suffix = candidate + length;
  if (*suffix != '/') return 0;
  while (*suffix == '/') suffix++;
  return *suffix != '\0';
}

int
whu_lwext4_rename2(struct whu_lwext4_volume *volume, const char *old_path,
                   const char *new_path, unsigned flags,
                   struct whu_lwext4_rename_result *result)
{
  struct whu_lwext4_object *target_object = 0;
  uint32_t source_inode, target_inode;
  uint8_t source_type, target_type;
  char orphan_path[WHU_LWEXT4_ORPHAN_PATH_MAX];
  int source_is_dir, target_is_dir, error, rollback_error;
  if (result) *result = (struct whu_lwext4_rename_result){0};
  if (flags & ~WHU_LWEXT4_RENAME_NOREPLACE) return -22;
  error = whu_lwext4_path_validate(volume, old_path);
  if (error) return error;
  error = whu_lwext4_path_validate(volume, new_path);
  if (error) return error;
  error = enter_writable(volume);
  if (error) return error;
  error = path_entry(old_path, &source_inode, &source_type);
  if (error) goto out;
  source_is_dir = source_type == EXT4_DE_DIR;
  error = path_entry(new_path, &target_inode, &target_type);
  if (error == -2) {
    if (source_is_dir && path_is_descendant(old_path, new_path)) {
      error = -22;
      goto out;
    }
    error = rename_one(old_path, new_path, source_is_dir);
    if (!error && result) result->moved = 1;
    goto out;
  }
  if (error) goto out;
  if (source_inode == target_inode) {
    error = 0;
    goto out;
  }
  if (flags & WHU_LWEXT4_RENAME_NOREPLACE) {
    error = -17;
    goto out;
  }
  target_is_dir = target_type == EXT4_DE_DIR;
  if (source_is_dir != target_is_dir) {
    error = source_is_dir ? -20 : -21;
    goto out;
  }
  if (source_is_dir) {
    error = directory_empty(new_path);
    if (error) goto out;
    if (path_is_descendant(old_path, new_path)) {
      error = -22;
      goto out;
    }
  }
  error = whu_lwext4_object_get(volume, target_inode, &target_object);
  if (error) goto out;
  error = whu_lwext4_object_get_orphan(target_object, orphan_path,
                                        sizeof(orphan_path));
  if (!error) {
    if (target_is_dir) {
      error = -5;
      goto put_target;
    }
    error = whu_lwext4_to_linux_errno(ext4_fremove(new_path));
    if (error) goto put_target;
    error = rename_one(old_path, new_path, source_is_dir);
    if (!error && result) result->moved = 1;
    if (error) {
      rollback_error = whu_lwext4_to_linux_errno(
          ext4_flink(orphan_path, new_path));
      if (rollback_error) {
        int remember_error =
            whu_lwext4_object_set_orphan_restore(target_object, new_path);
        if (remember_error)
          error = remember_error;
        else
          error = rollback_error;
      }
    }
    goto put_target;
  }
  if (error != -2) goto put_target;
  error = reserve_orphan_name(volume, target_object, orphan_path,
                              sizeof(orphan_path));
  if (!error)
    error = whu_lwext4_object_set_orphan(target_object, orphan_path);
  if (error) goto put_target;
  error = rename_one(new_path, orphan_path, target_is_dir);
  if (error) {
    (void)whu_lwext4_object_clear_orphan(target_object);
    goto put_target;
  }
  error = rename_one(old_path, new_path, source_is_dir);
  if (error) {
    rollback_error = rename_one(orphan_path, new_path, target_is_dir);
    if (!rollback_error) {
      (void)whu_lwext4_object_clear_orphan(target_object);
      goto put_target;
    }
    (void)whu_lwext4_object_set_orphan_restore(target_object, new_path);
    error = whu_lwext4_object_put(target_object);
    if (target_is_dir && result) {
      uint32_t visible_inode;
      uint8_t visible_type;
      if (path_entry(new_path, &visible_inode, &visible_type) ||
          visible_inode != target_inode)
        result->removed_dir = target_inode;
    }
    target_object = 0;
    if (!error) error = rollback_error;
    goto out;
  }
  if (result) {
    result->moved = 1;
    if (target_is_dir) result->removed_dir = target_inode;
  }
  error = 0;
put_target:
  if (target_object) {
    if (result && result->moved && !target_is_dir) {
      if (whu_lwext4_object_open_count(target_object))
        result->replaced_open_inode = target_inode;
      if (volume->inode_event)
        volume->inode_event(volume->generation, target_inode, WHU_LWEXT4_INODE_LINK_COUNT);
    }
    int put_error = whu_lwext4_object_put(target_object);
    if (!error) error = put_error;
  }
out:
  leave(volume);
  return error;
}

int
whu_lwext4_rename(struct whu_lwext4_volume *volume, const char *old_path,
                  const char *new_path)
{
  return whu_lwext4_rename2(volume, old_path, new_path, 0, NULL);
}

int
whu_lwext4_link(struct whu_lwext4_volume *volume, const char *old_path,
                const char *new_path)
{
  int error;
  error = whu_lwext4_path_validate(volume, old_path);
  if (error) return error;
  error = whu_lwext4_path_validate(volume, new_path);
  if (error) return error;
  error = enter_writable(volume);
  if (error) return error;
  error = whu_lwext4_to_linux_errno(ext4_flink(old_path, new_path));
  leave(volume);
  return error;
}

int
whu_lwext4_symlink(struct whu_lwext4_volume *volume, const char *target,
                   const char *path)
{
  struct ext4_inode raw_inode;
  int error;
  if (!target || !target[0]) return -22;
  error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  error = enter_writable(volume);
  if (error) return error;
  /* lwext4's create call replaces the contents of an existing symlink. */
  error = ext4_raw_inode_fill(path, 0, &raw_inode);
  if (error == EOK) error = EEXIST;
  else if (error == ENOENT) {
    error = ext4_fsymlink(target, path);
    /* The admitted filesystems have no journal. Creation can publish the
     * inode before writing the target, so remove the entry on failure. */
    if (error != EOK) {
      int cleanup_error = ext4_fremove(path);
      if (cleanup_error != EOK && cleanup_error != ENOENT) error = cleanup_error;
    }
  }
  leave(volume);
  return whu_lwext4_to_linux_errno(error);
}

int
whu_lwext4_readlink(struct whu_lwext4_volume *volume, const char *path,
                    char *buffer, size_t capacity, size_t *length)
{
  uint32_t mode;
  int error;
  if ((!buffer && capacity) || !length) return -22;
  error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  error = enter(volume);
  if (error) return error;
  *length = 0;
  error = ext4_mode_get(path, &mode);
  if (!error && (mode & 0170000U) != EXT4_INODE_MODE_SOFTLINK) error = EINVAL;
  if (!error && capacity) error = ext4_readlink(path, buffer, capacity, length);
  leave(volume);
  return whu_lwext4_to_linux_errno(error);
}

static int
get_user_xattr(struct ext4_inode_ref *inode, uint8_t index, const char *suffix,
              size_t name_length, void *buffer, size_t capacity, size_t *length)
{
  struct ext4_sblock *sb = &inode->fs->sb;
  struct ext4_inode_ref source = *inode;
  struct ext4_inode external;
  size_t inode_size = ext4_get16(sb, inode_size);
  size_t extra = ext4_inode_get_extra_isize(sb, inode->inode);
  if (extra) {
    size_t offset = EXT4_GOOD_OLD_INODE_SIZE + extra;
    uint32_t header = 0;
    if (offset > inode_size) return EIO;
    if (inode_size - offset >= sizeof(header))
      memcpy(&header, (char *)inode->inode + offset, sizeof(header));
    if (!header) {
      // extra_isize also reserves timestamp fields. A zero xattr header
      // is an absent inline area, which the pinned reader treats as EIO.
      // Read any external block using a copy, leaving the inode untouched.
      if (!ext4_inode_get_file_acl(inode->inode, sb)) return ENODATA;
      external = *inode->inode;
      ext4_inode_set_extra_isize(sb, &external, 0);
      source.inode = &external;
    } else if (inode_size - offset < sizeof(header) + sizeof(uint32_t)) {
      return EIO;
    }
  }
  int error = ext4_xattr_get(&source, index, suffix, name_length, 0, 0, length);
  if (error) return error;
  if (*length > ext4_sb_get_block_size(sb)) return EIO;
  if (!capacity) return 0;
  // lwext4 truncates a short result buffer. Linux reports ERANGE and
  // leaves the caller's buffer untouched.
  if (capacity < *length) return ERANGE;
  if (!*length) return 0;
  return ext4_xattr_get(&source, index, suffix, name_length, buffer, *length, length);
}

static bool
supported_xattr_name(const char *name)
{
  return !strncmp(name, "user.", 5) || !strncmp(name, "trusted.", 8) ||
         (!strncmp(name, "security.", 9) && strcmp(name, "security.capability"));
}

static bool
user_xattr_inode(struct ext4_inode_ref *inode)
{
  struct ext4_sblock *sb = &inode->fs->sb;
  return ext4_inode_is_type(sb, inode->inode, EXT4_INODE_MODE_FILE) ||
         ext4_inode_is_type(sb, inode->inode, EXT4_INODE_MODE_DIRECTORY);
}

int
whu_lwext4_get_user_xattr(struct whu_lwext4_volume *volume, uint32_t number,
                          const char *name, void *buffer, size_t capacity)
{
  struct ext4_inode_ref inode;
  uint8_t index;
  size_t name_length, length = 0;
  bool found;
  if (!number || !name || (capacity && !buffer)) return -22;
  if (!supported_xattr_name(name)) return -95;
  const char *suffix = ext4_extract_xattr_name(name, strlen(name), &index,
                                               &name_length, &found);
  if (!found) return -22;
  int error = enter(volume);
  if (error) return error;
  struct ext4_fs *fs = volume->blockdev.device.fs;
  error = ext4_fs_get_inode_ref(fs, number, &inode);
  if (!error) {
    if (!strncmp(name, "user.", 5) && !user_xattr_inode(&inode)) {
      error = ENODATA;
    } else {
      error = get_user_xattr(&inode, index, suffix, name_length, buffer, capacity, &length);
    }
    int release = ext4_fs_put_inode_ref(&inode);
    if (!error) error = release;
  }
  leave(volume);
  return error ? whu_lwext4_to_linux_errno(error) : (int)length;
}

int
whu_lwext4_change_user_xattr(struct whu_lwext4_volume *volume, uint32_t number,
                             const char *name, const void *value, size_t size,
                             int flags, int remove, uint64_t now_ns)
{
  uint8_t index;
  size_t name_length, previous;
  bool found;
  if (!number || !name || (size && !value) || flags < 0 || flags > 3)
    return -22;
  if (!supported_xattr_name(name)) return -95;
  const char *suffix = ext4_extract_xattr_name(name, strlen(name), &index,
                                               &name_length, &found);
  if (!found || !name_length) return -22;
  int64_t sec = now_ns / 1000000000U;
  uint32_t extra;
  int error = ext4_inode_encode_time_extra(sec, now_ns % 1000000000U, &extra);
  if (error) return whu_lwext4_to_linux_errno(error);

  error = enter_writable(volume);
  if (error) return error;
  struct ext4_fs *fs = volume->blockdev.device.fs;
  struct ext4_inode_ref inode;
  error = ext4_fs_get_inode_ref(fs, number, &inode);
  if (error) goto out;
  if (!strncmp(name, "user.", 5) && !user_xattr_inode(&inode)) {
    error = EPERM;
    goto put;
  }
  if (ext4_inode_has_flag(inode.inode, EXT4_INODE_FLAG_IMMUTABLE) ||
      ext4_inode_has_flag(inode.inode, EXT4_INODE_FLAG_APPEND)) {
    error = EPERM;
    goto put;
  }
  bool has_extra = ext4_inode_get_extra_isize(&fs->sb, inode.inode) >=
      offsetof(struct ext4_inode, ctime_extra) + sizeof(inode.inode->ctime_extra) - 128U;
  if (!has_extra && sec > INT32_MAX) {
    error = ERANGE;
    goto put;
  }
  if (flags) {
    int existing = get_user_xattr(&inode, index, suffix, name_length, 0, 0, &previous);
    if (!existing && (flags & 1)) error = EEXIST;
    else if (existing != ENODATA || (flags & 2)) error = existing;
    if (error) goto put;
  }
  if (remove)
    error = ext4_xattr_remove(&inode, index, suffix, name_length);
  else
    error = ext4_xattr_set(&inode, index, suffix, name_length, value, size);
  if (!error) {
    ext4_inode_set_change_inode_time(inode.inode, (uint32_t)sec);
    if (has_extra) inode.inode->ctime_extra = extra;
    inode.dirty = true;
  }
put:
  {
    int release = ext4_fs_put_inode_ref(&inode);
    if (!error) error = release;
  }
out:
  leave(volume);
  return whu_lwext4_to_linux_errno(error);
}

static const char *
list_xattr_prefix(const struct ext4_xattr_list_entry *entry, size_t *length, bool show_trusted)
{
  const char *prefix = ext4_get_xattr_name_prefix(entry->name_index, length);
  if (!prefix || !entry->name_len || *length + entry->name_len > 255)
    return NULL;
  if (!strcmp(prefix, "user.") || (show_trusted && !strcmp(prefix, "trusted.")) ||
      (!strcmp(prefix, "security.") && strcmp(entry->name, "capability")))
    return prefix;
  return NULL;
}

static int
list_xattrs(struct ext4_inode_ref *inode, char *output, size_t capacity, size_t *size,
            bool show_trusted)
{
  size_t bytes = 0;
  int error = ext4_xattr_list(inode, NULL, &bytes);
  if (error || !bytes) return error;
  struct ext4_xattr_list_entry *list = ext4_user_malloc(bytes);
  if (!list) return ENOMEM;
  error = ext4_xattr_list(inode, list, &bytes);
  if (error) goto done;
  for (const struct ext4_xattr_list_entry *entry = list; entry; entry = entry->next) {
    size_t prefix;
    if (list_xattr_prefix(entry, &prefix, show_trusted))
      *size += prefix + entry->name_len + 1;
  }
  if (capacity && *size > capacity) {
    error = ERANGE;
    goto done;
  }
  if (capacity)
    for (const struct ext4_xattr_list_entry *entry = list; entry; entry = entry->next) {
      size_t prefix_length;
      const char *prefix = list_xattr_prefix(entry, &prefix_length, show_trusted);
      if (!prefix) continue;
      memcpy(output, prefix, prefix_length);
      output += prefix_length;
      memcpy(output, entry->name, entry->name_len + 1);
      output += entry->name_len + 1;
    }
done:
  ext4_user_free(list);
  return error;
}

int
whu_lwext4_list_xattr(struct whu_lwext4_volume *volume, uint32_t number,
                     char *output, size_t capacity, bool show_trusted)
{
  if (!number || (capacity && !output)) return -22;
  int error = enter(volume);
  if (error) return error;
  struct ext4_inode_ref inode;
  size_t length = 0;
  error = ext4_fs_get_inode_ref(volume->blockdev.device.fs, number, &inode);
  if (!error) {
    error = list_xattrs(&inode, output, capacity, &length, show_trusted);
    int release = ext4_fs_put_inode_ref(&inode);
    if (!error) error = release;
  }
  leave(volume);
  return error ? whu_lwext4_to_linux_errno(error) : (int)length;
}

int
whu_lwext4_readdir(struct whu_lwext4_volume *volume, const char *path,
                   uint64_t *cookie, struct whu_lwext4_dirent *out)
{
  ext4_dir directory;
  const ext4_direntry *entry;
  int error;
  if (!cookie || !out) return -22;
  error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  error = enter(volume);
  if (error) return error;
  error = ext4_dir_open(&directory, path);
  if (error != EOK) {
    leave(volume);
    return whu_lwext4_to_linux_errno(error);
  }
  directory.next_off = *cookie;
  while ((entry = ext4_dir_entry_next(&directory)) != 0) {
    if (entry->name_length >= sizeof(WHU_LWEXT4_ORPHAN_PREFIX) - 1 &&
        memcmp(entry->name, WHU_LWEXT4_ORPHAN_PREFIX,
               sizeof(WHU_LWEXT4_ORPHAN_PREFIX) - 1) == 0) {
      *cookie = directory.next_off;
      continue;
    }
    memset(out, 0, sizeof(*out));
    out->inode = entry->inode;
    out->type = entry->inode_type;
    out->name_length = entry->name_length;
    memcpy(out->name, entry->name, entry->name_length);
    *cookie = directory.next_off;
    (void)ext4_dir_close(&directory);
    leave(volume);
    return 1;
  }
  *cookie = directory.next_off;
  if (directory.next_off != UINT64_MAX) {
    (void)ext4_dir_close(&directory);
    leave(volume);
    return -5;
  }
  error = ext4_dir_close(&directory);
  leave(volume);
  return error == EOK ? 0 : whu_lwext4_to_linux_errno(error);
}

int
whu_lwext4_dir_open(struct whu_lwext4_volume *volume, const char *path,
                    struct whu_lwext4_dir **out)
{
  struct whu_lwext4_dir *handle;
  int error;
  if (!out) return -22;
  error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  *out = 0;
  error = enter(volume);
  if (error) return error;
  handle = ext4_user_malloc(sizeof(*handle));
  if (!handle) {
    leave(volume);
    return -12;
  }
  memset(handle, 0, sizeof(*handle));
  handle->volume = volume;
  error = ext4_dir_open(&handle->directory, path);
  if (error != EOK) {
    ext4_user_free(handle);
    leave(volume);
    return whu_lwext4_to_linux_errno(error);
  }
  error = whu_lwext4_object_get(volume, handle->directory.f.inode,
                                &handle->object);
  if (error) {
    (void)ext4_dir_close(&handle->directory);
    ext4_user_free(handle);
    leave(volume);
    return error;
  }
  error = whu_lwext4_object_open_attach_mode(handle->object, 0);
  if (error) {
    (void)ext4_dir_close(&handle->directory);
    (void)whu_lwext4_object_put(handle->object);
    ext4_user_free(handle);
    leave(volume);
    return error;
  }
  if (volume->open_handles == UINT32_MAX) {
    (void)ext4_dir_close(&handle->directory);
    (void)whu_lwext4_object_open_detach_mode(handle->object, 0);
    (void)whu_lwext4_object_put(handle->object);
    ext4_user_free(handle);
    leave(volume);
    return -24;
  }
  volume->open_handles++;
  *out = handle;
  leave(volume);
  return 0;
}

int
whu_lwext4_dir_read(struct whu_lwext4_dir *handle, uint64_t *cookie,
                    struct whu_lwext4_dirent *out)
{
  const ext4_direntry *entry;
  struct whu_lwext4_volume *volume;
  int error;
  if (!handle || handle->closed || !cookie || !out) return -22;
  volume = handle->volume;
  error = enter(volume);
  if (error) return error;
  if (whu_lwext4_object_removed_directory(handle->object)) {
    leave(volume);
    return -2;
  }
  handle->directory.next_off = *cookie;
  while ((entry = ext4_dir_entry_next(&handle->directory)) != 0) {
    if (entry->name_length >= sizeof(WHU_LWEXT4_ORPHAN_PREFIX) - 1 &&
        memcmp(entry->name, WHU_LWEXT4_ORPHAN_PREFIX,
               sizeof(WHU_LWEXT4_ORPHAN_PREFIX) - 1) == 0) {
      *cookie = handle->directory.next_off;
      continue;
    }
    memset(out, 0, sizeof(*out));
    out->inode = entry->inode;
    out->type = entry->inode_type;
    out->name_length = entry->name_length;
    memcpy(out->name, entry->name, entry->name_length);
    *cookie = handle->directory.next_off;
    leave(volume);
    return 1;
  }
  *cookie = handle->directory.next_off;
  error = handle->directory.next_off == UINT64_MAX ? 0 : -5;
  leave(volume);
  return error;
}

int
whu_lwext4_dir_close(struct whu_lwext4_dir *handle)
{
  struct whu_lwext4_volume *volume;
  int error, object_error;
  if (!handle || handle->closed) return -22;
  volume = handle->volume;
  error = enter(volume);
  if (error) return error;
  handle->closed = 1;
  error = ext4_dir_close(&handle->directory);
  object_error = whu_lwext4_object_open_detach_mode(handle->object, 0);
  if (object_error) error = EIO;
  object_error = whu_lwext4_object_put(handle->object);
  if (volume->open_handles) volume->open_handles--;
  leave(volume);
  ext4_user_free(handle);
  if (object_error) return object_error;
  return whu_lwext4_to_linux_errno(error);
}

static int
stat_inode(struct ext4_sblock *superblock, struct ext4_inode *inode,
           uint32_t inode_number, struct whu_lwext4_stat *stat)
{
  uint16_t extra_size;
  int error;
  stat->inode = inode_number;
  stat->valid |= WHU_LWEXT4_STAT_INO;
  stat->size = ext4_inode_get_size(superblock, inode);
  stat->valid |= WHU_LWEXT4_STAT_SIZE;
  stat->nlink = ext4_inode_get_links_cnt(inode);
  stat->valid |= WHU_LWEXT4_STAT_NLINK;
  /* Writable admission rejects HUGE_FILE, so i_blocks uses 512-byte units
   * in the pinned profile and its low 32-bit field is the complete value. */
  stat->blocks = to_le32(inode->blocks_count_lo);
  stat->valid |= WHU_LWEXT4_STAT_BLOCKS;
  extra_size = to_le16(inode->extra_isize);
  if (extra_size >= offsetof(struct ext4_inode, ctime_extra) +
                    sizeof(inode->ctime_extra) - 128U)
    error = whu_lwext4_decode_ext4_timestamp(
        ext4_inode_get_change_inode_time(inode), inode->ctime_extra,
        &stat->ctime, &stat->ctime_nsec);
  else
    error = whu_lwext4_decode_ext4_timestamp(
        ext4_inode_get_change_inode_time(inode), 0,
        &stat->ctime, &stat->ctime_nsec);
  if (error == EOK) {
    if (extra_size >= offsetof(struct ext4_inode, mtime_extra) +
                      sizeof(inode->mtime_extra) - 128U)
      error = whu_lwext4_decode_ext4_timestamp(
          ext4_inode_get_modif_time(inode), inode->mtime_extra,
          &stat->mtime, &stat->mtime_nsec);
    else
      error = whu_lwext4_decode_ext4_timestamp(
          ext4_inode_get_modif_time(inode), 0,
          &stat->mtime, &stat->mtime_nsec);
  }
  if (error == EOK) {
    if (extra_size >= offsetof(struct ext4_inode, atime_extra) +
                      sizeof(inode->atime_extra) - 128U)
      error = whu_lwext4_decode_ext4_timestamp(
          ext4_inode_get_access_time(inode), inode->atime_extra,
          &stat->atime, &stat->atime_nsec);
    else
      error = whu_lwext4_decode_ext4_timestamp(
          ext4_inode_get_access_time(inode), 0,
          &stat->atime, &stat->atime_nsec);
  }
  stat->mode = ext4_inode_get_mode(superblock, inode);
  stat->flags = ext4_inode_get_flags(inode);
  uint32_t type = stat->mode & EXT4_INODE_MODE_TYPE_MASK;
  if (type == EXT4_INODE_MODE_CHARDEV || type == EXT4_INODE_MODE_BLOCKDEV)
    stat->rdev = ext4_inode_get_dev(inode);
  stat->uid = ext4_inode_get_uid(inode);
  stat->gid = ext4_inode_get_gid(inode);
  stat->valid |= WHU_LWEXT4_STAT_MODE | WHU_LWEXT4_STAT_UID |
                 WHU_LWEXT4_STAT_GID | WHU_LWEXT4_STAT_ATIME |
                 WHU_LWEXT4_STAT_MTIME | WHU_LWEXT4_STAT_CTIME;
  if (error != EOK) {
    memset(stat, 0, sizeof(*stat));
    return whu_lwext4_to_linux_errno(error);
  }
  return 0;
}

int
whu_lwext4_stat_path(struct whu_lwext4_volume *volume, const char *path,
                     struct whu_lwext4_stat *stat)
{
  struct ext4_inode inode;
  struct ext4_sblock *superblock;
  uint32_t inode_number;
  int error;
  if (!stat) return -22;
  error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  memset(stat, 0, sizeof(*stat));
  error = enter(volume);
  if (error) return error;
  error = ext4_get_sblock(volume->mount_path, &superblock);
  if (!error) error = ext4_raw_inode_fill(path, &inode_number, &inode);
  if (!error) error = stat_inode(superblock, &inode, inode_number, stat);
  else error = whu_lwext4_to_linux_errno(error);
  leave(volume);
  return error;
}

int
whu_lwext4_stat_inode(struct whu_lwext4_volume *volume, uint32_t ino,
                      uint32_t type, struct whu_lwext4_stat *stat)
{
  if (!stat) return -22;
  int rc = enter(volume);
  if (rc) return rc;
  struct ext4_fs *fs = volume->blockdev.device.fs;
  if (!ino || ino > ext4_get32(&fs->sb, inodes_count) ||
      ext4_get16(&fs->sb, inode_size) < sizeof(struct ext4_inode)) {
    leave(volume);
    return -116;
  }

  struct ext4_inode_ref ref;
  int error = ext4_fs_get_inode_ref(fs, ino, &ref);
  if (error == EOK) {
    if (ext4_inode_type(&fs->sb, ref.inode) == type &&
        ext4_inode_get_links_cnt(ref.inode)) {
      memset(stat, 0, sizeof(*stat));
      rc = stat_inode(&fs->sb, ref.inode, ino, stat);
    } else {
      rc = -116;
    }
    error = ext4_fs_put_inode_ref(&ref);
  }
  leave(volume);
  return error == EOK ? rc : whu_lwext4_to_linux_errno(error);
}

int
whu_lwext4_dir_stat_removed(struct whu_lwext4_dir *handle,
                            struct whu_lwext4_stat *stat)
{
  struct ext4_inode inode;
  struct ext4_sblock *superblock;
  if (!handle || handle->closed || !stat) return -22;
  struct whu_lwext4_volume *volume = handle->volume;
  int error = enter(volume);
  if (error) return error;
  if (!whu_lwext4_object_removed_directory(handle->object)) {
    leave(volume);
    return 1;
  }
  memset(stat, 0, sizeof(*stat));
  error = ext4_get_sblock(volume->mount_path, &superblock);
  if (!error) error = ext4_raw_inode_fill_file(&handle->directory.f, &inode);
  if (!error) {
    error = stat_inode(superblock, &inode, handle->directory.f.inode, stat);
    if (!error) {
      stat->nlink = 0;
      stat->size = 0;
    }
  } else {
    error = whu_lwext4_to_linux_errno(error);
  }
  leave(volume);
  return error;
}

int
whu_lwext4_statfs(struct whu_lwext4_volume *volume,
                 struct whu_lwext4_statfs *statfs)
{
  struct ext4_mount_stats raw;
  int error;
  if (!volume || !statfs) return -22;
  memset(statfs, 0, sizeof(*statfs));
  error = enter(volume);
  if (error) return error;
  error = ext4_mount_point_stats(volume->mount_path, &raw);
  leave(volume);
  if (error != EOK) return whu_lwext4_to_linux_errno(error);
  statfs->blocks = raw.blocks_count;
  statfs->blocks_free = raw.free_blocks_count;
  statfs->files = raw.inodes_count;
  statfs->files_free = raw.free_inodes_count;
  statfs->block_size = raw.block_size;
  return 0;
}

int
whu_lwext4_chmod(struct whu_lwext4_volume *volume, const char *path,
                 uint32_t mode)
{
  int error;
  if (mode & ~07777U) return -22;
  error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  error = enter_writable(volume);
  if (error) return error;
  error = whu_lwext4_to_linux_errno(ext4_mode_set(path, mode));
  leave(volume);
  return error;
}

int
whu_lwext4_chown(struct whu_lwext4_volume *volume, const char *path,
                 uint32_t uid, uint32_t gid)
{
  int error;
  error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  error = enter_writable(volume);
  if (error) return error;
  error = whu_lwext4_to_linux_errno(ext4_owner_set(path, uid, gid));
  leave(volume);
  return error;
}

/* The volume lock and an inode pin or namespace lock are held by the caller. */
static int
writable_inode_ref(struct whu_lwext4_volume *volume, uint32_t ino,
                   struct ext4_inode_ref *ref)
{
  struct ext4_fs *fs = volume->blockdev.device.fs;
  if (!fs || !ino || ino > ext4_get32(&fs->sb, inodes_count))
    return -116;
  if (fs->read_only) return -30;
  return whu_lwext4_to_linux_errno(ext4_fs_get_inode_ref(fs, ino, ref));
}

/* permissions == -1 selects the Linux ownership change and its set-ID rules. */
static int
update_inode_attributes(struct whu_lwext4_volume *volume, uint32_t ino,
                        int permissions, uint32_t uid, uint32_t gid, uint64_t now_ns)
{
  struct ext4_inode_ref ref;
  uint32_t ctime_extra;
  int64_t sec = now_ns / 1000000000U;
  int error = ext4_inode_encode_time_extra(sec, now_ns % 1000000000U, &ctime_extra);
  if (error) return whu_lwext4_to_linux_errno(error);
  int result = enter(volume);
  if (result) return result;
  result = writable_inode_ref(volume, ino, &ref);
  if (result) goto out;
  struct ext4_fs *fs = volume->blockdev.device.fs;
  struct ext4_inode *inode = ref.inode;
  uint32_t mode = ext4_inode_get_mode(&fs->sb, inode);
  bool has_extra = ext4_inode_get_extra_isize(&fs->sb, inode) >=
      offsetof(struct ext4_inode, ctime_extra) + sizeof(inode->ctime_extra) - 128U;
  if (!mode || !ext4_inode_get_links_cnt(inode)) {
    result = -116;
  } else if (!has_extra && sec > INT32_MAX) {
    result = -75;
  } else {
    if (permissions >= 0) {
      ext4_inode_set_mode(&fs->sb, inode, (mode & ~07777U) | (uint32_t)permissions);
    } else {
      if (uid != UINT32_MAX) ext4_inode_set_uid(inode, uid);
      if (gid != UINT32_MAX) ext4_inode_set_gid(inode, gid);
      if (!ext4_inode_is_type(&fs->sb, inode, EXT4_INODE_MODE_DIRECTORY)) {
        mode &= ~04000U;
        if (mode & 0010U) mode &= ~02000U;
        ext4_inode_set_mode(&fs->sb, inode, mode);
      }
    }
    ext4_inode_set_change_inode_time(inode, (uint32_t)sec);
    if (has_extra) inode->ctime_extra = ctime_extra;
    ref.dirty = true;
  }
  error = ext4_fs_put_inode_ref(&ref);
  if (error) result = whu_lwext4_to_linux_errno(error);
out:
  leave(volume);
  return result;
}

int
whu_lwext4_chown_inode(struct whu_lwext4_volume *volume, uint32_t ino,
                       uint32_t uid, uint32_t gid, uint64_t now_ns)
{
  return update_inode_attributes(volume, ino, -1, uid, gid, now_ns);
}

int
whu_lwext4_chmod_inode(struct whu_lwext4_volume *volume, uint32_t ino,
                       uint32_t mode, uint64_t now_ns)
{
  if (mode & ~07777U) return -22;
  return update_inode_attributes(volume, ino, (int)mode, UINT32_MAX, UINT32_MAX, now_ns);
}

struct inode_time {
  uint32_t seconds, extra;
};

static int
encode_inode_time(int64_t sec, uint32_t nsec, bool has_extra, struct inode_time *encoded)
{
  int64_t max_sec = has_extra ? (INT64_C(3) << 32) + INT32_MAX : INT32_MAX;
  if (nsec >= 1000000000U) return EINVAL;
  // Linux truncates at the filesystem's bounds and drops fractional seconds there.
  if (sec <= INT32_MIN) {
    sec = INT32_MIN;
    nsec = 0;
  } else if (sec >= max_sec) {
    sec = max_sec;
    nsec = 0;
  }
  encoded->seconds = (uint32_t)sec;
  return ext4_inode_encode_time_extra(sec, nsec, &encoded->extra);
}

static int
write_inode_times(struct ext4_inode_ref *ref, const struct whu_lwext4_stat *times)
{
  struct ext4_inode *inode = ref->inode;
  struct ext4_sblock *sb = &ref->fs->sb;
  uint16_t extra_size = ext4_inode_get_extra_isize(sb, inode);
  bool atime_extra = extra_size >= offsetof(struct ext4_inode, atime_extra) + sizeof(uint32_t) - 128U;
  bool mtime_extra = extra_size >= offsetof(struct ext4_inode, mtime_extra) + sizeof(uint32_t) - 128U;
  bool ctime_extra = extra_size >= offsetof(struct ext4_inode, ctime_extra) + sizeof(uint32_t) - 128U;
  bool set_atime = times->valid & WHU_LWEXT4_STAT_ATIME;
  bool set_mtime = times->valid & WHU_LWEXT4_STAT_MTIME;
  struct inode_time atime, mtime, ctime;
  if ((set_atime && encode_inode_time(times->atime, times->atime_nsec, atime_extra, &atime)) ||
      (set_mtime && encode_inode_time(times->mtime, times->mtime_nsec, mtime_extra, &mtime)) ||
      encode_inode_time(times->ctime, times->ctime_nsec, ctime_extra, &ctime)) {
    return -22;
  }
  if (set_atime) {
    ext4_inode_set_access_time(inode, atime.seconds);
    if (atime_extra) inode->atime_extra = atime.extra;
  }
  if (set_mtime) {
    ext4_inode_set_modif_time(inode, mtime.seconds);
    if (mtime_extra) inode->mtime_extra = mtime.extra;
  }
  ext4_inode_set_change_inode_time(inode, ctime.seconds);
  if (ctime_extra) inode->ctime_extra = ctime.extra;
  ref->dirty = true;
  return 0;
}

void
whu_lwext4_init_inode_times(struct ext4_inode_ref *ref, uint64_t now_ns)
{
  int64_t sec = now_ns / 1000000000U;
  uint32_t nsec = now_ns % 1000000000U;
  const struct whu_lwext4_stat times = {
    .atime = sec, .mtime = sec, .ctime = sec,
    .atime_nsec = nsec, .mtime_nsec = nsec, .ctime_nsec = nsec,
    .valid = WHU_LWEXT4_STAT_ATIME | WHU_LWEXT4_STAT_MTIME,
  };
  (void)write_inode_times(ref, &times);
}

int
whu_lwext4_set_times_inode(struct whu_lwext4_volume *volume, uint32_t ino,
                         const struct whu_lwext4_stat *times)
{
  if (!times || !times->valid ||
      (times->valid & ~(WHU_LWEXT4_STAT_ATIME | WHU_LWEXT4_STAT_MTIME)))
    return -22;
  int result = enter(volume);
  if (result) return result;
  struct ext4_inode_ref ref;
  result = writable_inode_ref(volume, ino, &ref);
  if (result) goto out;
  struct ext4_inode *inode = ref.inode;
  // An open orphan retains a hidden link until the final handle is released.
  if (!ext4_inode_get_mode(&ref.fs->sb, inode) || !ext4_inode_get_links_cnt(inode)) {
    result = -116;
    goto put;
  }
  result = write_inode_times(&ref, times);
put:
  {
    int error = ext4_fs_put_inode_ref(&ref);
    if (error) result = whu_lwext4_to_linux_errno(error);
  }
out:
  leave(volume);
  return result;
}

int
whu_lwext4_set_times(struct whu_lwext4_volume *volume, const char *path,
                     int64_t atime, uint32_t atime_nsec,
                     int64_t mtime, uint32_t mtime_nsec,
                     int64_t ctime, uint32_t ctime_nsec)
{
  int error;
  error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  error = enter(volume);
  if (error) return error;
  error = ext4_times_set_full(path, atime, atime_nsec, mtime, mtime_nsec,
                               ctime, ctime_nsec);
  error = whu_lwext4_to_linux_errno(error);
  leave(volume);
  return error;
}

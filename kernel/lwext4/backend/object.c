#include "object.h"
#include "errno.h"
#include <ext4_errno.h>
#include <ext4_inode.h>
#include <ext4_fs.h>
#include <string.h>

struct whu_lwext4_object {
  struct whu_lwext4_volume *volume;
  uint64_t generation;
  uint32_t inode;
  unsigned slot;
  uint32_t references;
  uint32_t open_handles;
  uint32_t writable_handles;
  uint32_t exec_refs;
  ext4_file mapping_source;
  int mapping_source_valid;
  struct {
    uint64_t start, end;
    uint32_t references;
    uint8_t shared_writable;
  } mappings[WHU_LWEXT4_MAPPING_LIMIT];
  char orphan_path[WHU_LWEXT4_ORPHAN_PATH_MAX];
  char orphan_restore_path[WHU_LWEXT4_ORPHAN_RESTORE_PATH_MAX];
  int removed_directory;
};

/* Keep inode identities out of the shared arena used by handles and I/O. */
static struct whu_lwext4_object object_storage[WHU_LWEXT4_OBJECT_LIMIT];
static struct whu_lwext4_object *object_table[WHU_LWEXT4_OBJECT_LIMIT];

static int lock_volume(struct whu_lwext4_volume *volume)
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

static void unlock_volume(struct whu_lwext4_volume *volume)
{
  volume->sleep_locks->unlock(volume->lock_context);
}

static unsigned object_slot(const struct whu_lwext4_object *object)
{
  unsigned i = object->slot;
  if (i < WHU_LWEXT4_OBJECT_LIMIT && object_table[i] == object) return i;
  return WHU_LWEXT4_OBJECT_LIMIT;
}

static bool object_has_writer(const struct whu_lwext4_object *object)
{
  if (object->writable_handles) return true;
  for (unsigned i = 0; i < WHU_LWEXT4_MAPPING_LIMIT; i++)
    if (object->mappings[i].references && object->mappings[i].shared_writable)
      return true;
  return false;
}

static int remove_orphan_path(const char *path)
{
  ext4_dir directory;
  int error;
  error = ext4_fremove(path);
  if (error != EOK) return error;
  error = ext4_dir_open(&directory, path);
  if (error == ENOENT) return EOK;
  if (error != EOK) return error;
  (void)ext4_dir_close(&directory);
  return ext4_dir_rm(path);
}

static int reap_orphan(struct whu_lwext4_object *object)
{
  if (object->orphan_restore_path[0])
    return ext4_frename(object->orphan_path, object->orphan_restore_path);
  struct whu_lwext4_volume *volume = object->volume;
  int removed = 0;
  if (volume->inode_event && volume->has_inode_listener && volume->has_inode_listener()) {
    struct ext4_inode inode;
    struct ext4_sblock *sb;
    uint32_t number;
    if (!ext4_get_sblock(volume->mount_path, &sb) &&
        !ext4_raw_inode_fill(object->orphan_path, &number, &inode) && number == object->inode)
      removed = ext4_inode_is_type(sb, &inode, EXT4_INODE_MODE_DIRECTORY) ||
                ext4_inode_get_links_cnt(&inode) == 1;
  }
  int error = remove_orphan_path(object->orphan_path);
  if (!error && removed)
    volume->inode_event(object->generation, object->inode, WHU_LWEXT4_INODE_REMOVED);
  return error;
}

int
whu_lwext4_orphan_recover(struct whu_lwext4_volume *volume)
{
  static const char prefix[] = WHU_LWEXT4_ORPHAN_PREFIX;
  const size_t prefix_length = sizeof(prefix) - 1;
  size_t root_length;
  unsigned pass;

  if (!volume || volume->state != WHU_LWEXT4_VOLUME_MOUNTED)
    return EINVAL;
  root_length = strlen(volume->mount_path);
  /* A crash drops the in-memory object table, so every hidden keep-alive
   * name on disk is stale. Delete in batches; directory iteration cannot
   * continue across a removal. */
  /* One hidden name per live object, plus a final scan to confirm empty. */
  for (pass = 0; pass <= WHU_LWEXT4_OBJECT_LIMIT / 4; pass++) {
    ext4_dir directory;
    const ext4_direntry *entry;
    char paths[4][WHU_LWEXT4_ORPHAN_PATH_MAX];
    unsigned count = 0;
    int error = ext4_dir_open(&directory, volume->mount_path);
    if (error != EOK)
      return error;
    while (count < 4 && (entry = ext4_dir_entry_next(&directory)) != 0) {
      size_t name_length = entry->name_length;
      size_t full;
      if (name_length < prefix_length ||
          memcmp(entry->name, prefix, prefix_length) != 0)
        continue;
      full = root_length + name_length;
      if (full >= WHU_LWEXT4_ORPHAN_PATH_MAX) {
        (void)ext4_dir_close(&directory);
        return EINVAL;
      }
      memcpy(paths[count], volume->mount_path, root_length);
      memcpy(paths[count] + root_length, entry->name, name_length);
      paths[count][full] = '\0';
      count++;
    }
    error = ext4_dir_close(&directory);
    if (error != EOK)
      return error;
    if (count == 0)
      return EOK;
    for (unsigned i = 0; i < count; i++) {
      error = remove_orphan_path(paths[i]);
      if (error != EOK)
        return error;
    }
  }
  return EIO;
}

int
whu_lwext4_path_is_internal(const char *path)
{
  static const char prefix[] = WHU_LWEXT4_ORPHAN_PREFIX;
  if (!path) return 0;
  for (size_t i = 0; path[i]; i++) {
    if ((i == 0 || path[i - 1] == '/') &&
        !strncmp(path + i, prefix, sizeof(prefix) - 1))
      return 1;
  }
  return 0;
}

int
whu_lwext4_object_get(struct whu_lwext4_volume *volume, uint32_t inode,
                      struct whu_lwext4_object **out)
{
  struct whu_lwext4_object *object = 0;
  unsigned free_slot = WHU_LWEXT4_OBJECT_LIMIT;
  int error;
  if (!out || !inode) return -22;
  *out = 0;
  error = lock_volume(volume);
  if (error) return error;
  // The registry gate serializes get, put, orphan reap and remount.
  // A hole alone does not prove absence. Once all identities for this
  // mount have been visited, keep only the first empty slot as before.
  unsigned seen = 0;
  for (unsigned i = 0; i < WHU_LWEXT4_OBJECT_LIMIT; i++) {
    struct whu_lwext4_object *candidate = object_table[i];
    if (!candidate) {
      if (free_slot == WHU_LWEXT4_OBJECT_LIMIT) free_slot = i;
    } else if (candidate->volume == volume &&
               candidate->generation == volume->generation) {
      if (candidate->inode == inode) {
        object = candidate;
        break;
      }
      ++seen;
    }
    if (free_slot != WHU_LWEXT4_OBJECT_LIMIT && seen == volume->live_objects)
      break;
  }
  if (object) {
    if (object->references == UINT32_MAX) {
      unlock_volume(volume);
      return -24;
    }
    object->references++;
    *out = object;
    unlock_volume(volume);
    return 0;
  }
  if (free_slot == WHU_LWEXT4_OBJECT_LIMIT) {
    unlock_volume(volume);
    return -24;
  }
  object = &object_storage[free_slot];
  memset(object, 0, sizeof(*object));
  object->volume = volume;
  object->generation = volume->generation;
  object->inode = inode;
  object->slot = free_slot;
  object->references = 1;
  object_table[free_slot] = object;
  volume->live_objects++;
  *out = object;
  unlock_volume(volume);
  return 0;
}

int
whu_lwext4_object_put(struct whu_lwext4_object *object)
{
  struct whu_lwext4_volume *volume;
  unsigned slot;
  int error;
  if (!object) return -22;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return error;
  slot = object_slot(object);
  if (slot == WHU_LWEXT4_OBJECT_LIMIT || !object->references) {
    unlock_volume(volume);
    return -22;
  }
  object->references--;
  if (object->references) {
    unlock_volume(volume);
    return 0;
  }
  if (object->open_handles) {
    object->references = 1;
    unlock_volume(volume);
    return -16;
  }
  if (object->orphan_path[0]) {
    error = reap_orphan(object);
    if (error != EOK && error != ENOENT) {
      object->references = 1;
      unlock_volume(volume);
      return whu_lwext4_to_linux_errno(error);
    }
    object->orphan_path[0] = '\0';
    object->orphan_restore_path[0] = '\0';
  }
  object_table[slot] = 0;
  if (volume->live_objects) volume->live_objects--;
  unlock_volume(volume);
  return 0;
}

int
whu_lwext4_object_open_attach(struct whu_lwext4_object *object)
{
  return whu_lwext4_object_open_attach_mode(object, 0);
}

int
whu_lwext4_object_open_attach_mode(struct whu_lwext4_object *object,
                                   int writable)
{
  struct whu_lwext4_volume *volume;
  int error;
  if (!object) return -22;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return error;
  if (writable && volume->blockdev.device.fs->read_only) {
    unlock_volume(volume);
    return -30;
  }
  if (object_slot(object) == WHU_LWEXT4_OBJECT_LIMIT ||
      object->open_handles == UINT32_MAX) {
    unlock_volume(volume);
    return -24;
  }
  if (writable && object->exec_refs) {
    unlock_volume(volume);
    return -26;
  }
  if (writable && object->writable_handles == UINT32_MAX) {
    unlock_volume(volume);
    return -24;
  }
  object->open_handles++;
  if (writable) object->writable_handles++;
  unlock_volume(volume);
  return 0;
}

int
whu_lwext4_object_open_detach(struct whu_lwext4_object *object)
{
  return whu_lwext4_object_open_detach_mode(object, 0);
}

int
whu_lwext4_object_open_detach_mode(struct whu_lwext4_object *object,
                                   int writable)
{
  struct whu_lwext4_volume *volume;
  int error;
  if (!object) return -22;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return error;
  if (object_slot(object) == WHU_LWEXT4_OBJECT_LIMIT || !object->open_handles ||
      (writable && !object->writable_handles)) {
    unlock_volume(volume);
    return -22;
  }
  object->open_handles--;
  if (writable) object->writable_handles--;
  unlock_volume(volume);
  return 0;
}

int
whu_lwext4_object_exec_pin(struct whu_lwext4_object *object)
{
  struct whu_lwext4_volume *volume;
  int error;
  if (!object) return -22;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return error;
  if (object_slot(object) == WHU_LWEXT4_OBJECT_LIMIT) error = -22;
  else if (object_has_writer(object)) error = -26;
  if (!error && (object->references == UINT32_MAX ||
                 object->exec_refs == UINT32_MAX))
    error = -24;
  if (!error) {
    object->references++;
    object->exec_refs++;
  }
  unlock_volume(volume);
  return error;
}

int
whu_lwext4_object_exec_unpin(struct whu_lwext4_object *object)
{
  struct whu_lwext4_volume *volume;
  int error;
  if (!object) return -22;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return error;
  if (object_slot(object) == WHU_LWEXT4_OBJECT_LIMIT || !object->exec_refs) {
    unlock_volume(volume);
    return -22;
  }
  object->exec_refs--;
  unlock_volume(volume);
  return whu_lwext4_object_put(object);
}

int
whu_lwext4_object_mapping_pin(struct whu_lwext4_object *object,
                              uint64_t offset, uint64_t length,
                              int shared_writable)
{
  struct whu_lwext4_volume *volume;
  unsigned free_slot = WHU_LWEXT4_MAPPING_LIMIT;
  uint64_t end;
  int error;
  if (!object || !length || offset > UINT64_MAX - length) return -22;
  end = offset + length;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return error;
  if (shared_writable && volume->blockdev.device.fs->read_only) {
    unlock_volume(volume);
    return -30;
  }
  for (unsigned i = 0; i < WHU_LWEXT4_MAPPING_LIMIT; i++) {
    if (!object->mappings[i].references) {
      if (free_slot == WHU_LWEXT4_MAPPING_LIMIT) free_slot = i;
      continue;
    }
    if (object->mappings[i].start == offset && object->mappings[i].end == end &&
        object->mappings[i].shared_writable == !!shared_writable) {
      free_slot = i;
      break;
    }
  }
  if (object_slot(object) == WHU_LWEXT4_OBJECT_LIMIT) error = -22;
  else if (shared_writable && object->exec_refs) error = -26;
  else if (free_slot == WHU_LWEXT4_MAPPING_LIMIT ||
           object->mappings[free_slot].references == UINT32_MAX ||
           object->references == UINT32_MAX) error = -24;
  else {
    object->mappings[free_slot].start = offset;
    object->mappings[free_slot].end = end;
    object->mappings[free_slot].shared_writable = !!shared_writable;
    object->mappings[free_slot].references++;
    object->references++;
    error = 0;
  }
  unlock_volume(volume);
  return error;
}

int
whu_lwext4_object_mapping_set_source(struct whu_lwext4_object *object,
                                    const ext4_file *source)
{
  struct whu_lwext4_volume *volume;
  int error;
  if (!object || !source || !source->mp) return -22;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return error;
  if (object_slot(object) == WHU_LWEXT4_OBJECT_LIMIT ||
      source->inode != object->inode) {
    error = -22;
  } else if (object->mapping_source_valid &&
             (object->mapping_source.mp != source->mp ||
              object->mapping_source.inode != source->inode)) {
    error = -22;
  } else {
    if (!object->mapping_source_valid ||
        ((object->mapping_source.flags & 3U) == 0 &&
         (source->flags & 3U) != 0))
      object->mapping_source = *source;
    object->mapping_source_valid = 1;
    error = 0;
  }
  unlock_volume(volume);
  return error;
}

int
whu_lwext4_object_mapping_get_source(struct whu_lwext4_object *object,
                                    ext4_file *source,
                                    struct whu_lwext4_volume **volume_out)
{
  struct whu_lwext4_volume *volume;
  int error;
  if (!object || !source || !volume_out) return -22;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return error;
  if (object_slot(object) == WHU_LWEXT4_OBJECT_LIMIT ||
      !object->mapping_source_valid) {
    error = -22;
  } else {
    *source = object->mapping_source;
    *volume_out = volume;
    error = 0;
  }
  unlock_volume(volume);
  return error;
}

int
whu_lwext4_object_mapping_unpin(struct whu_lwext4_object *object,
                                uint64_t offset, uint64_t length,
                                int shared_writable)
{
  struct whu_lwext4_volume *volume;
  uint64_t end;
  int error;
  if (!object || !length || offset > UINT64_MAX - length) return -22;
  end = offset + length;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return error;
  for (unsigned i = 0; i < WHU_LWEXT4_MAPPING_LIMIT; i++) {
    if (object->mappings[i].references && object->mappings[i].start == offset &&
        object->mappings[i].end == end &&
        object->mappings[i].shared_writable == !!shared_writable) {
      object->mappings[i].references--;
      {
        int still_mapped = 0;
        for (unsigned j = 0; j < WHU_LWEXT4_MAPPING_LIMIT; j++)
          if (object->mappings[j].references) still_mapped = 1;
        if (!still_mapped) {
          memset(&object->mapping_source, 0, sizeof(object->mapping_source));
          object->mapping_source_valid = 0;
        }
      }
      unlock_volume(volume);
      return whu_lwext4_object_put(object);
    }
  }
  unlock_volume(volume);
  return -22;
}

int
whu_lwext4_object_mapping_check(struct whu_lwext4_object *object,
                                uint64_t offset, uint64_t length,
                                int require_shared_writable)
{
  struct whu_lwext4_volume *volume;
  uint64_t end;
  int error;
  if (!object || !length || offset > UINT64_MAX - length) return -22;
  end = offset + length;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return error;
  error = -13;
  if (object_slot(object) != WHU_LWEXT4_OBJECT_LIMIT) {
    for (unsigned i = 0; i < WHU_LWEXT4_MAPPING_LIMIT; i++) {
      if (object->mappings[i].references &&
          object->mappings[i].start <= offset &&
          object->mappings[i].end >= end &&
          (!require_shared_writable ||
           object->mappings[i].shared_writable)) {
        error = 0;
        break;
      }
    }
  } else {
    error = -22;
  }
  unlock_volume(volume);
  return error;
}

int
whu_lwext4_object_truncate_check(struct whu_lwext4_object *object,
                                 uint64_t new_size)
{
  struct whu_lwext4_volume *volume;
  int error = 0;
  if (!object) return -22;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return error;
  if (object_slot(object) == WHU_LWEXT4_OBJECT_LIMIT) error = -22;
  else for (unsigned i = 0; i < WHU_LWEXT4_MAPPING_LIMIT; i++)
    if (object->mappings[i].references && object->mappings[i].end > new_size) {
      error = -16;
      break;
    }
  unlock_volume(volume);
  return error;
}

int
whu_lwext4_object_open_count(struct whu_lwext4_object *object)
{
  struct whu_lwext4_volume *volume;
  int count, error;
  if (!object) return 0;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return 0;
  count = object_slot(object) == WHU_LWEXT4_OBJECT_LIMIT ? 0 :
          (int)object->open_handles;
  unlock_volume(volume);
  return count;
}

int
whu_lwext4_object_has_other_refs(struct whu_lwext4_object *object)
{
  struct whu_lwext4_volume *volume;
  int has_refs, error;
  if (!object) return 0;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return 0;
  has_refs = object_slot(object) != WHU_LWEXT4_OBJECT_LIMIT &&
             object->references > 1;
  unlock_volume(volume);
  return has_refs;
}

static int
set_orphan(struct whu_lwext4_object *object, const char *path,
           int removed_directory)
{
  struct whu_lwext4_volume *volume;
  size_t length;
  int error;
  if (!object || !path || !path[0]) return -22;
  length = strlen(path);
  if (length >= WHU_LWEXT4_ORPHAN_PATH_MAX) return -36;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return error;
  if (object_slot(object) == WHU_LWEXT4_OBJECT_LIMIT || object->orphan_path[0]) {
    unlock_volume(volume);
    return -17;
  }
  memcpy(object->orphan_path, path, length + 1);
  object->removed_directory = removed_directory;
  unlock_volume(volume);
  return 0;
}

int
whu_lwext4_object_set_orphan(struct whu_lwext4_object *object,
                             const char *path)
{
  return set_orphan(object, path, 0);
}

int
whu_lwext4_object_set_removed_directory(struct whu_lwext4_object *object,
                                       const char *path)
{
  return set_orphan(object, path, 1);
}

int
whu_lwext4_object_removed_directory(const struct whu_lwext4_object *object)
{
  return object->removed_directory;
}

int
whu_lwext4_object_set_orphan_restore(struct whu_lwext4_object *object,
                                     const char *path)
{
  struct whu_lwext4_volume *volume;
  size_t length;
  int error;
  if (!object || !path || !path[0]) return -22;
  length = strlen(path);
  if (length >= WHU_LWEXT4_ORPHAN_RESTORE_PATH_MAX) return -36;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return error;
  if (object_slot(object) == WHU_LWEXT4_OBJECT_LIMIT ||
      !object->orphan_path[0]) {
    unlock_volume(volume);
    return -22;
  }
  memcpy(object->orphan_restore_path, path, length + 1);
  unlock_volume(volume);
  return 0;
}

int
whu_lwext4_object_clear_orphan(struct whu_lwext4_object *object)
{
  struct whu_lwext4_volume *volume;
  int error;
  if (!object) return -22;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return error;
  if (object_slot(object) == WHU_LWEXT4_OBJECT_LIMIT) {
    unlock_volume(volume);
    return -22;
  }
  object->orphan_path[0] = '\0';
  object->orphan_restore_path[0] = '\0';
  object->removed_directory = 0;
  unlock_volume(volume);
  return 0;
}

int
whu_lwext4_object_get_orphan(struct whu_lwext4_object *object,
                             char *buffer, unsigned capacity)
{
  struct whu_lwext4_volume *volume;
  size_t length;
  int error;
  if (!object || !buffer || !capacity) return -22;
  volume = object->volume;
  error = lock_volume(volume);
  if (error) return error;
  length = strlen(object->orphan_path);
  if (!length) error = -2;
  else if (length + 1 > capacity) error = -34;
  else memcpy(buffer, object->orphan_path, length + 1);
  unlock_volume(volume);
  return error;
}

int
whu_lwext4_object_reap(struct whu_lwext4_volume *volume)
{
  for (;;) {
    int reaped = 0;
    int error = lock_volume(volume);
    if (error) return error;
    for (unsigned i = 0; i < WHU_LWEXT4_OBJECT_LIMIT; i++) {
      struct whu_lwext4_object *object = object_table[i];
      if (!object || object->volume != volume || !object->orphan_path[0] ||
          object->references != 1 || object->open_handles)
        continue;
      error = reap_orphan(object);
      if (error != EOK && error != ENOENT) {
        unlock_volume(volume);
        return whu_lwext4_to_linux_errno(error);
      }
      object->orphan_path[0] = '\0';
      object->orphan_restore_path[0] = '\0';
      if (object->references == 1) {
        object_table[i] = 0;
        if (volume->live_objects) volume->live_objects--;
        reaped = 1;
        break;
      }
    }
    unlock_volume(volume);
    if (!reaped) return 0;
  }
}

int
whu_lwext4_object_prepare_readonly(struct whu_lwext4_volume *volume)
{
  int rc = lock_volume(volume);
  if (rc) return rc;
  rc = whu_lwext4_object_reap(volume);
  for (unsigned i = 0; !rc && i < WHU_LWEXT4_OBJECT_LIMIT; i++) {
    struct whu_lwext4_object *object = object_table[i];
    if (!object || object->volume != volume) continue;
    if (object_has_writer(object) || object->orphan_path[0]) {
      rc = -16;
      break;
    }
  }
  unlock_volume(volume);
  return rc;
}

int
whu_lwext4_object_key(const struct whu_lwext4_object *object,
                      struct whu_lwext4_object_key *key)
{
  if (!object || !key || !object->inode || !object->generation)
    return -22;
  key->mount_generation = object->generation;
  key->inode = object->inode;
  return 0;
}

uint32_t
whu_lwext4_object_inode(const struct whu_lwext4_object *object)
{
  return object ? object->inode : 0;
}

uint64_t
whu_lwext4_object_generation(const struct whu_lwext4_object *object)
{
  return object ? object->generation : 0;
}

int
whu_lwext4_object_same(const struct whu_lwext4_object *a,
                       const struct whu_lwext4_object *b)
{
  return a && b && a->volume == b->volume && a->generation == b->generation &&
         a->inode == b->inode;
}

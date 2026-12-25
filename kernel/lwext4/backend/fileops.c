#include "fileops.h"
#include "alloc.h"
#include "errno.h"
#include "object.h"
#include "namespace.h"
#include <ext4_errno.h>
#include <ext4_oflags.h>
#include <ext4_inode.h>
#include <ext4_fs.h>
#include <ext4_misc.h>
#include "timestamp.h"
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define WHU_LWEXT4_ZERO_CHUNK 4096U
#define WHU_LWEXT4_PATH_LIMIT 1024U

struct whu_lwext4_open {
  struct whu_lwext4_volume *volume;
  struct whu_lwext4_object *object;
  ext4_file file;
  uint32_t references;
  int closed;
  int readable;
  int writable;
  int path_only;
};

static unsigned char zero_chunk[WHU_LWEXT4_ZERO_CHUNK];

static int enter_volume(struct whu_lwext4_volume *volume)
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

static void leave_volume(struct whu_lwext4_volume *volume)
{
  volume->sleep_locks->unlock(volume->lock_context);
}

static uint64_t max_file_end(const struct whu_lwext4_volume *volume)
{
  uint64_t library_limit = (uint64_t)UINT32_MAX * volume->block_size;
  uint64_t volume_limit = volume->blockdev.device.part_size;
  return library_limit < volume_limit ? library_limit : volume_limit;
}

/* A read at offset zero refreshes ext4_file.fsize from the inode before the
 * requested position is installed. It also avoids lwext4's fsize-fpos
 * unsigned underflow when a stale handle is asked to read past EOF. */
static int refresh_size(ext4_file *file)
{
  ext4_file probe = *file;
  unsigned char byte;
  size_t received = 0;
  int error;
  probe.fpos = 0;
  error = ext4_fread(&probe, &byte, 1, &received);
  if (error != EOK)
    return error;
  file->fsize = probe.fsize;
  return EOK;
}

static int
open_file_impl(struct whu_lwext4_volume *volume, const char *path, int flags,
               int known_missing, const struct whu_lwext4_stat *stat, struct ext4_mountpoint **mount_hint,
               struct whu_lwext4_open **out)
{
  struct whu_lwext4_open *open_file;
  struct whu_lwext4_object *reserved_object = 0;
  size_t path_len;
  int error, reserved_write = 0;
  if (!out || !path || !path[0]) return -22;
  *out = 0;
  if (whu_lwext4_path_is_internal(path)) return -2;
  error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  if (((unsigned)flags & 3U) == 3U ||
      ((flags & O_TRUNC) && ((flags & 3) == O_RDONLY))) return -22;
  path_len = strlen(path);
  if (path_len >= WHU_LWEXT4_PATH_LIMIT) return -36;
  error = enter_volume(volume);
  if (error) return error;
  if ((flags & (3 | O_CREAT | O_TRUNC)) && volume->blockdev.device.fs->read_only) {
    leave_volume(volume);
    return -30;
  }
  open_file = ext4_user_malloc(sizeof(*open_file));
  if (!open_file) {
    leave_volume(volume);
    return -12;
  }
  memset(open_file, 0, sizeof(*open_file));
  open_file->volume = volume;
  open_file->references = 1;
  open_file->readable = (flags & 3) != O_WRONLY;
  open_file->writable = (flags & 3) != O_RDONLY;
  if (open_file->writable && !known_missing) {
    ext4_file probe;
    error = ext4_fopen2(&probe, path, O_RDONLY);
    if (error == EOK) {
      error = whu_lwext4_object_get(volume, probe.inode, &reserved_object);
      (void)ext4_fclose(&probe);
      if (error) {
        ext4_user_free(open_file);
        leave_volume(volume);
        return error;
      }
      error = whu_lwext4_object_open_attach_mode(reserved_object, 1);
      if (error) {
        (void)whu_lwext4_object_put(reserved_object);
        ext4_user_free(open_file);
        leave_volume(volume);
        return error;
      }
      reserved_write = 1;
    } else if (error != ENOENT || !(flags & O_CREAT)) {
      ext4_user_free(open_file);
      leave_volume(volume);
      return whu_lwext4_to_linux_errno(error);
    }
  }
  if (mount_hint && *mount_hint && !volume->blockdev.write_error_sticky) {
    // A previous full read-only open verified this exact directory
    // entry. The current inode and size were sampled under the same
    // gate. Keep lwext4's delayed-cache flush boundary on an open.
    struct ext4_blockdev *device = &volume->blockdev.device;
    ext4_block_cache_write_back(device, 1);
    open_file->file = (ext4_file){.mp = *mount_hint, .inode = (uint32_t)stat->inode,
                                  .flags = O_RDONLY, .fsize = stat->size, .fpos = 0};
    ext4_block_cache_write_back(device, 0);
    error = EOK;
  } else {
    error = ext4_fopen2(&open_file->file, path, flags);
  }
  if (error != EOK) {
    if (reserved_write) {
      (void)whu_lwext4_object_open_detach_mode(reserved_object, 1);
      (void)whu_lwext4_object_put(reserved_object);
    }
    ext4_user_free(open_file);
    leave_volume(volume);
    return whu_lwext4_to_linux_errno(error);
  }
  if (reserved_write) {
    open_file->object = reserved_object;
  } else {
    error = whu_lwext4_object_get(volume, open_file->file.inode,
                                  &open_file->object);
    if (error) {
      (void)ext4_fclose(&open_file->file);
      ext4_user_free(open_file);
      leave_volume(volume);
      return error;
    }
  }
  error = reserved_write ? 0 :
          whu_lwext4_object_open_attach_mode(open_file->object,
                                             open_file->writable);
  if (error) {
    (void)ext4_fclose(&open_file->file);
    (void)whu_lwext4_object_put(open_file->object);
    ext4_user_free(open_file);
    leave_volume(volume);
    return error;
  }
  if (volume->open_handles == UINT32_MAX) {
    (void)ext4_fclose(&open_file->file);
    (void)whu_lwext4_object_open_detach_mode(open_file->object,
                                             open_file->writable);
    (void)whu_lwext4_object_put(open_file->object);
    ext4_user_free(open_file);
    leave_volume(volume);
    return -24;
  }
  volume->open_handles++;
  *out = open_file;
  if (mount_hint && open_file->file.inode == stat->inode &&
      !volume->blockdev.write_error_sticky)
    *mount_hint = open_file->file.mp;
  leave_volume(volume);
  return 0;
}

int
whu_lwext4_open(struct whu_lwext4_volume *volume, const char *path,
                int flags, struct whu_lwext4_open **out)
{
  return open_file_impl(volume, path, flags, 0, NULL, NULL, out);
}

int
whu_lwext4_create_missing(struct whu_lwext4_volume *volume, const char *path,
                          int flags, struct whu_lwext4_open **out)
{
  if (!(flags & O_CREAT)) return -22;
  return open_file_impl(volume, path, flags, 1, NULL, NULL, out);
}

int
whu_lwext4_open_read_cached(struct whu_lwext4_volume *volume, const char *path,
                            const struct whu_lwext4_stat *stat,
                            struct ext4_mountpoint **mount_hint,
                            struct whu_lwext4_open **out)
{
  if (!stat || !mount_hint || !stat->inode || stat->inode > UINT32_MAX ||
      (stat->mode & EXT4_INODE_MODE_TYPE_MASK) != EXT4_INODE_MODE_FILE)
    return whu_lwext4_open(volume, path, O_RDONLY, out);
  return open_file_impl(volume, path, O_RDONLY, 0, stat, mount_hint, out);
}

int
whu_lwext4_open_path(struct whu_lwext4_volume *volume, const char *path,
                     struct whu_lwext4_open **out)
{
  struct ext4_inode inode;
  ext4_dir root;
  uint32_t number;
  int error = whu_lwext4_path_validate(volume, path);
  if (error) return error;
  *out = 0;
  error = enter_volume(volume);
  if (error) return error;
  struct whu_lwext4_open *handle = 0;
  if (volume->open_handles == UINT32_MAX) {
    error = -24;
    goto done;
  }
  error = ext4_raw_inode_fill(path, &number, &inode);
  if (!error) error = ext4_dir_open(&root, volume->mount_path);
  if (error) {
    error = whu_lwext4_to_linux_errno(error);
    goto done;
  }
  // Reuse the mounted volume pointer through an ordinary lwext4 FD. Resolve
  // the final entry by inode so a symbolic link never opens its target.
  ext4_file file = root.f;
  (void)ext4_dir_close(&root);
  handle = ext4_user_malloc(sizeof(*handle));
  if (!handle) {
    error = -12;
    goto done;
  }
  *handle = (struct whu_lwext4_open){
    .volume = volume,
    .file = file,
    .references = 1,
    .readable = 1, // Private readlink data access.
    .path_only = 1,
  };
  handle->file.inode = number;
  handle->file.flags = O_RDONLY;
  handle->file.fpos = 0;
  error = whu_lwext4_object_get(volume, number, &handle->object);
  if (!error) {
    error = whu_lwext4_object_open_attach(handle->object);
    if (error) (void)whu_lwext4_object_put(handle->object);
  }
  if (!error) {
    volume->open_handles++;
    *out = handle;
  }
done:
  if (error && handle) ext4_user_free(handle);
  leave_volume(volume);
  return error;
}

int
whu_lwext4_open_get(struct whu_lwext4_open *open_file)
{
  struct whu_lwext4_volume *volume;
  int error;
  if (!open_file || open_file->closed) return -22;
  volume = open_file->volume;
  error = enter_volume(volume);
  if (error) return error;
  if (open_file->closed) {
    leave_volume(volume);
    return -22;
  }
  if (open_file->references == UINT32_MAX) {
    leave_volume(volume);
    return -24;
  }
  open_file->references++;
  leave_volume(volume);
  return 0;
}

int
whu_lwext4_open_put(struct whu_lwext4_open *open_file)
{
  struct whu_lwext4_volume *volume;
  int error = EOK;
  int object_error;
  if (!open_file || open_file->closed) return -22;
  volume = open_file->volume;
  {
    int enter_error = enter_volume(volume);
    if (enter_error) return enter_error;
  }
  if (!open_file->references) {
    leave_volume(volume);
    return -22;
  }
  if (--open_file->references) {
    leave_volume(volume);
    return 0;
  }
  open_file->closed = 1;
  error = ext4_fclose(&open_file->file);
  object_error = whu_lwext4_object_open_detach_mode(open_file->object,
                                                    open_file->writable);
  if (object_error)
    error = EIO;
  object_error = whu_lwext4_object_put(open_file->object);
  if (volume->open_handles)
    volume->open_handles--;
  leave_volume(volume);
  ext4_user_free(open_file);
  if (object_error) return object_error;
  return whu_lwext4_to_linux_errno(error);
}

int
whu_lwext4_open_same_object(const struct whu_lwext4_open *a,
                            const struct whu_lwext4_open *b)
{
  int same;
  struct whu_lwext4_volume *volume;
  if (!a || !b || a->volume != b->volume) return 0;
  volume = a->volume;
  if (enter_volume(volume)) return 0;
  same = !a->closed && !b->closed &&
         whu_lwext4_object_same(a->object, b->object);
  leave_volume(volume);
  return same;
}

int
whu_lwext4_mapping_pin(struct whu_lwext4_open *open_file, uint64_t offset,
                       uint64_t length, int shared_writable)
{
  struct whu_lwext4_volume *volume;
  int error;
  if (!open_file || open_file->closed || !length ||
      offset > UINT64_MAX - length ||
      (shared_writable != 0 && shared_writable != 1))
    return -22;
  if (!open_file->readable || (shared_writable && !open_file->writable))
    return -13;
  volume = open_file->volume;
  error = enter_volume(volume);
  if (error) return error;
  error = whu_lwext4_object_mapping_pin(open_file->object, offset, length,
                                        shared_writable);
  if (!error) {
    error = whu_lwext4_object_mapping_set_source(open_file->object,
                                                 &open_file->file);
    if (error)
      (void)whu_lwext4_object_mapping_unpin(open_file->object, offset,
                                             length, shared_writable);
  }
  leave_volume(volume);
  return error;
}

int64_t
whu_lwext4_read_at(struct whu_lwext4_open *open_file, uint64_t offset,
                   void *buffer, size_t length)
{
  struct whu_lwext4_volume *volume;
  struct ext4_inode inode;
  uint64_t saved_position;
  size_t received = 0;
  int error;
  if (!open_file || open_file->closed || (!buffer && length) ||
      length > WHU_LWEXT4_MAX_IO || offset > UINT64_MAX - length)
    return -22;
  if (!length) return 0;
  if (!open_file->readable) return -13;
  volume = open_file->volume;
  error = enter_volume(volume);
  if (error) return error;
  saved_position = open_file->file.fpos;
  // Check EOF before ext4_fread subtracts fpos from the current inode size.
  error = ext4_raw_inode_fill_file(&open_file->file, &inode);
  if (error == EOK)
    open_file->file.fsize = ext4_inode_get_size(&volume->blockdev.device.fs->sb, &inode);
  if (error == EOK && offset < open_file->file.fsize) {
    open_file->file.fpos = offset;
    error = ext4_fread(&open_file->file, buffer, length, &received);
  }
  open_file->file.fpos = saved_position;
  leave_volume(volume);
  if (received) return (int64_t)received;
  return error == EOK ? 0 : whu_lwext4_to_linux_errno(error);
}

int
whu_lwext4_stat_open(struct whu_lwext4_open *open_file,
                     struct whu_lwext4_stat *stat)
{
  struct ext4_inode inode;
  char orphan_path[WHU_LWEXT4_ORPHAN_PATH_MAX];
  uint16_t extra_size;
  uint64_t size;
  int error, orphaned;
  if (!open_file || open_file->closed || !stat) return -22;
  memset(stat, 0, sizeof(*stat));
  error = enter_volume(open_file->volume);
  if (error) return error;
  error = ext4_raw_inode_fill_file(&open_file->file, &inode);
  orphaned = whu_lwext4_object_get_orphan(open_file->object, orphan_path,
                                           sizeof(orphan_path)) == 0;
  if (error == EOK) {
    size = ext4_inode_get_size(&open_file->volume->blockdev.device.fs->sb, &inode);
    if (!open_file->path_only) open_file->file.fsize = size;
    stat->inode = open_file->file.inode;
    stat->size = size;
    stat->mode = ext4_inode_get_mode(&open_file->volume->blockdev.device.fs->sb,
                                     &inode);
    uint32_t type = stat->mode & EXT4_INODE_MODE_TYPE_MASK;
    if (type == EXT4_INODE_MODE_CHARDEV || type == EXT4_INODE_MODE_BLOCKDEV)
      stat->rdev = ext4_inode_get_dev(&inode);
    stat->uid = ext4_inode_get_uid(&inode);
    stat->gid = ext4_inode_get_gid(&inode);
    stat->nlink = ext4_inode_get_links_cnt(&inode);
    stat->flags = ext4_inode_get_flags(&inode);
    if (whu_lwext4_object_removed_directory(open_file->object)) {
      stat->nlink = 0;
      stat->size = 0;
    } else if (orphaned && stat->nlink) {
      stat->nlink--;
    }
    /* Admission rejects HUGE_FILE, so i_blocks remains in 512-byte units. */
    stat->blocks = to_le32(inode.blocks_count_lo);
    stat->valid = WHU_LWEXT4_STAT_INO | WHU_LWEXT4_STAT_SIZE |
                  WHU_LWEXT4_STAT_MODE | WHU_LWEXT4_STAT_UID |
                  WHU_LWEXT4_STAT_GID | WHU_LWEXT4_STAT_NLINK |
                  WHU_LWEXT4_STAT_BLOCKS;
    extra_size = to_le16(inode.extra_isize);
#define DECODE_OPEN_TIME(field, extra, output, output_nsec, valid_bit) do { \
    if (extra_size >= offsetof(struct ext4_inode, extra) + \
                      sizeof(inode.extra) - 128U) \
      error = whu_lwext4_decode_ext4_timestamp( \
          ext4_inode_get_##field(&inode), inode.extra, \
          &stat->output, &stat->output_nsec); \
    else \
      error = whu_lwext4_decode_ext4_timestamp( \
          ext4_inode_get_##field(&inode), 0, &stat->output, \
          &stat->output_nsec); \
    if (error == EOK) stat->valid |= valid_bit; \
  } while (0)
    DECODE_OPEN_TIME(change_inode_time, ctime_extra, ctime, ctime_nsec,
                     WHU_LWEXT4_STAT_CTIME);
    if (error == EOK)
      DECODE_OPEN_TIME(modif_time, mtime_extra, mtime, mtime_nsec,
                       WHU_LWEXT4_STAT_MTIME);
    if (error == EOK)
      DECODE_OPEN_TIME(access_time, atime_extra, atime, atime_nsec,
                       WHU_LWEXT4_STAT_ATIME);
#undef DECODE_OPEN_TIME
  }
  leave_volume(open_file->volume);
  if (error != EOK) {
    memset(stat, 0, sizeof(*stat));
    return whu_lwext4_to_linux_errno(error);
  }
  return 0;
}

int
whu_lwext4_mapping_page_read(struct whu_lwext4_object *object,
                             uint64_t offset, void *buffer,
                             size_t page_size, size_t *valid_bytes)
{
  struct whu_lwext4_volume *volume;
  ext4_file page_file;
  struct ext4_inode inode;
  uint64_t saved_position, file_size;
  size_t valid, received = 0;
  int error;
  if (!valid_bytes || !object || !buffer ||
      !page_size || page_size > WHU_LWEXT4_MAX_IO ||
      offset > UINT64_MAX - page_size)
    return -22;
  *valid_bytes = 0;
  error = whu_lwext4_object_mapping_get_source(object, &page_file, &volume);
  if (error) return error;
  error = enter_volume(volume);
  if (error) return error;
  error = whu_lwext4_object_mapping_check(object, offset,
                                          page_size, 0);
  saved_position = page_file.fpos;
  if (!error) {
    // Check EOF against the current inode before installing the read offset.
    error = ext4_raw_inode_fill_file(&page_file, &inode);
    if (error == EOK)
      page_file.fsize = ext4_inode_get_size(&volume->blockdev.device.fs->sb, &inode);
  }
  file_size = page_file.fsize;
  if (!error && offset >= file_size) error = -6;
  valid = !error && file_size - offset < page_size ?
          (size_t)(file_size - offset) : page_size;
  if (!error) {
    page_file.fpos = offset;
    error = ext4_fread(&page_file, buffer, valid, &received);
    if (error == EOK && received != valid) error = EIO;
  }
  if (!error) {
    if (valid < page_size)
      memset((unsigned char *)buffer + valid, 0, page_size - valid);
    *valid_bytes = valid;
  }
  page_file.fpos = saved_position;
  leave_volume(volume);
  return error < 0 ? error : whu_lwext4_to_linux_errno(error);
}

int64_t
whu_lwext4_mapping_page_writeback(struct whu_lwext4_object *object,
                                  uint64_t offset, const void *buffer,
                                  size_t page_size)
{
  struct whu_lwext4_volume *volume;
  ext4_file page_file;
  uint64_t saved_position, file_size;
  size_t valid, written = 0;
  int error;
  if (!object || (!buffer && page_size) ||
      page_size > WHU_LWEXT4_MAX_IO || offset > UINT64_MAX - page_size)
    return -22;
  if (!page_size) return 0;
  error = whu_lwext4_object_mapping_get_source(object, &page_file, &volume);
  if (error) return error;
  error = enter_volume(volume);
  if (error) return error;
  error = whu_lwext4_object_mapping_check(object, offset,
                                          page_size, 1);
  saved_position = page_file.fpos;
  if (!error) {
    // Clip the write to live EOF without reading an unrelated data block.
    // The volume lock keeps this inode size stable through ext4_fwrite.
    struct ext4_inode inode;
    error = ext4_raw_inode_fill_file(&page_file, &inode);
    if (error == EOK)
      page_file.fsize = ext4_inode_get_size(&volume->blockdev.device.fs->sb, &inode);
  }
  file_size = page_file.fsize;
  if (!error && offset >= file_size) error = -6;
  valid = !error && file_size - offset < page_size ?
          (size_t)(file_size - offset) : page_size;
  if (!error) {
    page_file.fpos = offset;
    error = ext4_fwrite(&page_file, buffer, valid, &written);
    if (error == EOK && written != valid) error = ENOSPC;
  }
  page_file.fpos = saved_position;
  leave_volume(volume);
  if (written) return (int64_t)written;
  return error == EOK ? 0 :
         (error < 0 ? error : whu_lwext4_to_linux_errno(error));
}

static int write_zeroes(ext4_file *file, uint64_t from, uint64_t to)
{
  while (from < to) {
    size_t amount = to - from < sizeof(zero_chunk) ?
                    (size_t)(to - from) : sizeof(zero_chunk);
    size_t written = 0;
    int error;
    file->fpos = from;
    error = ext4_fwrite(file, zero_chunk, amount, &written);
    from += written;
    if (error != EOK) return error;
    if (written != amount) return ENOSPC;
  }
  return EOK;
}

struct whu_lwext4_object *
whu_lwext4_open_object(const struct whu_lwext4_open *open_file)
{
  return open_file && !open_file->closed ? open_file->object : 0;
}

static int64_t
write_at(struct whu_lwext4_volume *held, struct whu_lwext4_open *open_file, uint64_t offset,
         const void *buffer, size_t length)
{
  struct whu_lwext4_volume *volume;
  uint64_t saved_position;
  size_t written = 0;
  bool gap;
  int error;
  if (!open_file || open_file->closed || (!buffer && length) ||
      length > WHU_LWEXT4_MAX_IO || offset > UINT64_MAX - length)
    return -22;
  if (!length) return 0;
  if (offset > max_file_end(open_file->volume) ||
      length > max_file_end(open_file->volume) - offset) return -27;
  if (!open_file->writable) return -13;
  volume = open_file->volume;
  if (held) {
    if (held != volume || held->state != WHU_LWEXT4_VOLUME_MOUNTED) return -22;
  } else {
    error = enter_volume(volume);
    if (error) return error;
  }
  saved_position = open_file->file.fpos;
  open_file->file.fpos = offset;
  // Let the writer check live EOF using the inode reference it already holds.
  error = ext4_fwrite_defer_inode(&open_file->file, buffer, length, &written, &gap);
  if (error == EOK && gap) {
    uint64_t old_size = open_file->file.fsize;
    error = ext4_fwrite_sparse(&open_file->file, buffer, length, &written);
    if (error == ENOTSUP) {
      error = write_zeroes(&open_file->file, old_size, offset);
      if (error == EOK) {
        open_file->file.fpos = offset;
        error = ext4_fwrite(&open_file->file, buffer, length, &written);
      }
    }
  }
  if (error == EOK && !written) error = ENOSPC;
  open_file->file.fpos = saved_position;
  if (!held) leave_volume(volume);
  if (written) return (int64_t)written;
  return error == EOK ? 0 : whu_lwext4_to_linux_errno(error);
}

int64_t
whu_lwext4_write_at(struct whu_lwext4_open *open_file, uint64_t offset,
                    const void *buffer, size_t length)
{
  return write_at(NULL, open_file, offset, buffer, length);
}

int64_t
whu_lwext4_write_at_locked(struct whu_lwext4_volume *held,
                           struct whu_lwext4_open *open_file, uint64_t offset,
                           const void *buffer, size_t length)
{
  return write_at(held, open_file, offset, buffer, length);
}

int64_t
whu_lwext4_append(struct whu_lwext4_open *open_file, const void *buffer,
                  size_t length, uint64_t *start_offset)
{
  struct whu_lwext4_volume *volume;
  uint64_t saved_position, offset;
  size_t written = 0;
  int error;
  if (!open_file || open_file->closed || (!buffer && length) ||
      length > WHU_LWEXT4_MAX_IO)
    return -22;
  if (!length) {
    if (start_offset) *start_offset = 0;
    return 0;
  }
  if (!open_file->writable) return -13;
  volume = open_file->volume;
  error = enter_volume(volume);
  if (error) return error;
  saved_position = open_file->file.fpos;
  error = refresh_size(&open_file->file);
  offset = open_file->file.fsize;
  if (error == EOK && (offset > max_file_end(volume) ||
      length > max_file_end(volume) - offset)) error = EFBIG;
  if (error == EOK) {
    open_file->file.fpos = offset;
    error = ext4_fwrite(&open_file->file, buffer, length, &written);
    if (error == EOK && !written) error = ENOSPC;
  }
  open_file->file.fpos = saved_position;
  leave_volume(volume);
  if (start_offset && (written || error == EOK)) *start_offset = offset;
  if (written) return (int64_t)written;
  return error == EOK ? 0 : whu_lwext4_to_linux_errno(error);
}

int
whu_lwext4_truncate(struct whu_lwext4_open *open_file, uint64_t size)
{
  struct whu_lwext4_volume *volume;
  uint64_t saved_position, old_size;
  int error;
  if (!open_file || open_file->closed) return -22;
  if (size > max_file_end(open_file->volume)) return -27;
  if (!open_file->writable) return -13;
  volume = open_file->volume;
  error = enter_volume(volume);
  if (error) return error;
  saved_position = open_file->file.fpos;
  error = refresh_size(&open_file->file);
  old_size = open_file->file.fsize;
  if (error == EOK && size < old_size)
    error = whu_lwext4_object_truncate_check(open_file->object, size);
  if (error == EOK && size <= old_size)
    error = ext4_ftruncate(&open_file->file, size);
  else if (error == EOK && size > old_size) {
    error = ext4_fgrow_sparse(&open_file->file, size);
    if (error == ENOTSUP)
      error = write_zeroes(&open_file->file, old_size, size);
  }
  open_file->file.fpos = saved_position;
  leave_volume(volume);
  if (error < 0) return error;
  return whu_lwext4_to_linux_errno(error);
}

int
whu_lwext4_data_offset(struct whu_lwext4_open *open_file, uint64_t offset,
                       int data, uint64_t *result)
{
  if (!open_file || open_file->closed) return -22;
  struct whu_lwext4_volume *volume = open_file->volume;
  int error = enter_volume(volume);
  if (error) return error;
  error = ext4_fdata_offset(&open_file->file, offset, !!data, result);
  leave_volume(volume);
  return whu_lwext4_to_linux_errno(error);
}

int
whu_lwext4_fallocate(struct whu_lwext4_open *open_file, uint64_t offset,
                     uint64_t length, int keep_size)
{
  if (!open_file || open_file->closed || !length) return -22;
  if (!open_file->writable) return -9;
  struct whu_lwext4_volume *volume = open_file->volume;
  uint64_t maximum = max_file_end(volume);
  if (offset > maximum || length > maximum - offset) return -27;
  int error = enter_volume(volume);
  if (error) return error;
  error = ext4_fallocate(&open_file->file, offset, length, !!keep_size);
  leave_volume(volume);
  return whu_lwext4_to_linux_errno(error);
}

int
whu_lwext4_sync_open(struct whu_lwext4_open *open_file, int data_only)
{
  (void)data_only; /* lwext4 exposes a volume cache flush, not data-only flush. */
  if (!open_file || open_file->closed) return -22;
  return whu_lwext4_volume_sync(open_file->volume);
}

#define _FILE_OFFSET_BITS 64
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <ext4.h>
#include <ext4_errno.h>
#include <ext4_fs.h>
#include "kernel/types.h"
#include "kernel/spinlock.h"
#include "kernel/lwext4/backend/alloc.h"
#include "kernel/lwext4/backend/fileops.h"
#include "kernel/lwext4/backend/object.h"
#include "kernel/lwext4/backend/namespace.h"
#include "kernel/lwext4/backend/timestamp.h"
#include "kernel/lwext4/backend/volume.h"

#define IO_CHUNK (32U * 1024U)
#define FILE_4M (4U * 1024U * 1024U)
#define FILE_8000K (8000U * 1024U)

struct disk_context {
  int fd;
  uint64_t bytes;
  unsigned fail_writes;
  int fail_next_flush;
  unsigned writes;
  unsigned flushes;
};

static pthread_mutex_t mount_mutex;
static pthread_once_t mount_mutex_once = PTHREAD_ONCE_INIT;
static int failures;
static int rename_fault_mode;
static int fail_next_unregister;
static struct disk_context *kernel_disk;

int whu_lwext4_test_unregister_fail(void)
{
  if (!fail_next_unregister)
    return 0;
  fail_next_unregister = 0;
  return 1;
}

static int timestamp_decode_test(void)
{
  int64_t seconds;
  uint32_t nanoseconds;
  uint32_t extra = (123456789U << 2) | 2U;
  if (whu_lwext4_decode_ext4_timestamp(0xf1234567U, extra,
                                        &seconds, &nanoseconds) != EOK ||
      seconds != (2LL << 32) + (int32_t)0xf1234567U ||
      nanoseconds != 123456789U)
    return EIO;
  if (whu_lwext4_decode_ext4_timestamp(41, 0, &seconds, &nanoseconds) != EOK ||
      seconds != 41 || nanoseconds != 0)
    return EIO;
  if (whu_lwext4_decode_ext4_timestamp(41, 1000000000U << 2,
                                        &seconds, &nanoseconds) != EIO)
    return EIO;
  return 0;
}

int whu_lwext4_test_rename_fault(const char *old_path, const char *new_path)
{
  static const char source[] = "/whu/fault-source";
  static const char target[] = "/whu/fault-target";
  static const char orphan_source[] = "/whu/orphan-replace-fault-source";
  static const char orphan_target[] = "/whu/orphan-replace-fault-alias";
  static const char orphan[] = "/whu/.whu-orphan-";
  if (rename_fault_mode == 4 && strcmp(old_path, orphan_source) == 0 &&
      strcmp(new_path, orphan_target) == 0) {
    rename_fault_mode = 0;
    return -EIO;
  }
  if (strcmp(old_path, source) == 0 && strcmp(new_path, target) == 0) {
    if (rename_fault_mode == 1) {
      rename_fault_mode = 0;
      return -EIO;
    }
    if (rename_fault_mode == 2) {
      rename_fault_mode = 3;
      return -EIO;
    }
  }
  if (rename_fault_mode == 3 && strncmp(old_path, orphan, sizeof(orphan) - 1) == 0 &&
      strcmp(new_path, target) == 0) {
    rename_fault_mode = 0;
    return -EIO;
  }
  return 0;
}

static void init_mount_mutex(void)
{
  pthread_mutexattr_t attr;
  if (pthread_mutexattr_init(&attr) != 0 ||
      pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE) != 0 ||
      pthread_mutex_init(&mount_mutex, &attr) != 0) {
    fprintf(stderr, "cannot initialize recursive mount mutex\n");
    abort();
  }
  pthread_mutexattr_destroy(&attr);
}

void initlock(struct spinlock *lock, char *name)
{
  lock->locked = 0;
  lock->name = name;
  lock->cpu = 0;
}

void acquire(struct spinlock *lock)
{
  while (__atomic_exchange_n(&lock->locked, 1, __ATOMIC_ACQUIRE)) {}
}

void release(struct spinlock *lock)
{
  __atomic_store_n(&lock->locked, 0, __ATOMIC_RELEASE);
}

_Noreturn void whu_lwext4_assert_fail(const char *expr, const char *file,
                                      unsigned line)
{
  fprintf(stderr, "lwext4 assert %s at %s:%u\n", expr, file, line);
  abort();
}

static void check(int condition, const char *what)
{
  if (!condition) {
    fprintf(stderr, "FAIL %s\n", what);
    failures++;
  }
}

static int disk_sector_read(void *context, uint64_t sector, void *buffer,
                            uint32_t count)
{
  struct disk_context *disk = context;
  uint64_t offset;
  size_t bytes = (size_t)count * 512;
  ssize_t got;
  if (sector > UINT64_MAX / 512) return -1;
  offset = sector * 512;
  if (offset > disk->bytes ||
      bytes > disk->bytes - offset)
    return -1;
  got = pread(disk->fd, buffer, bytes, (off_t)offset);
  return got == (ssize_t)bytes ? 0 : -1;
}

static int disk_sector_write(void *context, uint64_t sector, const void *buffer,
                             uint32_t count)
{
  struct disk_context *disk = context;
  uint64_t offset;
  size_t bytes = (size_t)count * 512;
  ssize_t put;
  disk->writes++;
  if (disk->fail_writes) {
    disk->fail_writes--;
    return -1;
  }
  if (sector > UINT64_MAX / 512) return -1;
  offset = sector * 512;
  if (offset > disk->bytes ||
      bytes > disk->bytes - offset)
    return -1;
  put = pwrite(disk->fd, buffer, bytes, (off_t)offset);
  return put == (ssize_t)bytes ? 0 : -1;
}

static int disk_sector_flush(void *context)
{
  struct disk_context *disk = context;
  disk->flushes++;
  if (disk->fail_next_flush) {
    disk->fail_next_flush = 0;
    return -1;
  }
  return fsync(disk->fd);
}

int disk_capacity(uint minor, uint64 *bytes)
{
  if (minor != 7 || !kernel_disk || !bytes) return -22;
  *bytes = kernel_disk->bytes;
  return 0;
}

int disk_readonly(uint minor)
{
  return minor == 7 && kernel_disk ? 0 : -22;
}

int disk_read(uint minor, uint64 offset, void *data, uint length)
{
  if (minor != 7 || !kernel_disk || offset % 512 || length % 512)
    return -22;
  return disk_sector_read(kernel_disk, offset / 512, data, length / 512);
}

int disk_write(uint minor, uint64 offset, const void *data, uint length)
{
  if (minor != 7 || !kernel_disk || offset % 512 || length % 512)
    return -22;
  return disk_sector_write(kernel_disk, offset / 512, data, length / 512);
}

int disk_flush(uint minor)
{ return minor == 7 && kernel_disk ? disk_sector_flush(kernel_disk) : -22; }

static void mount_lock_cb(void *context)
{ (void)pthread_once(&mount_mutex_once, init_mount_mutex); (void)pthread_mutex_lock(context); }

static void mount_unlock_cb(void *context)
{ (void)pthread_mutex_unlock(context); }

static uint8_t pattern_byte(uint32_t seed, uint64_t offset)
{
  return (uint8_t)(seed + offset * 13U + (offset >> 8));
}

static int write_pattern(const char *path, uint64_t size, uint32_t seed)
{
  static uint8_t buffer[IO_CHUNK];
  ext4_file file;
  uint64_t offset = 0;
  int error = ext4_fopen2(&file, path, O_CREAT | O_TRUNC | O_RDWR);
  if (error) return error;
  while (offset < size) {
    size_t amount = (size - offset < sizeof(buffer)) ?
                    (size_t)(size - offset) : sizeof(buffer);
    size_t written = 0;
    for (size_t i = 0; i < amount; i++)
      buffer[i] = pattern_byte(seed, offset + i);
    error = ext4_fwrite(&file, buffer, amount, &written);
    if (error || written != amount) {
      if (!error) error = EIO;
      break;
    }
    offset += written;
  }
  if (ext4_fclose(&file) && !error) error = EIO;
  return error;
}

static int verify_pattern(const char *path, uint64_t size, uint32_t seed)
{
  static uint8_t buffer[IO_CHUNK];
  ext4_file file;
  uint64_t offset = 0;
  int error = ext4_fopen2(&file, path, O_RDONLY);
  if (error) return error;
  while (offset < size) {
    size_t amount = (size - offset < sizeof(buffer)) ?
                    (size_t)(size - offset) : sizeof(buffer);
    size_t received = 0;
    error = ext4_fread(&file, buffer, amount, &received);
    if (error || received != amount) {
      if (!error) error = EIO;
      break;
    }
    for (size_t i = 0; i < received; i++)
      if (buffer[i] != pattern_byte(seed, offset + i)) {
        error = EIO;
        break;
      }
    if (error) break;
    offset += received;
  }
  if (!error) {
    uint8_t byte;
    size_t received = 1;
    file.fpos = file.fsize;
    error = ext4_fread(&file, &byte, 1, &received);
    if (!error && received != 0) error = EIO;
  }
  if (ext4_fclose(&file) && !error) error = EIO;
  return error;
}

static int check_directory_entry(const char *path, const char *target)
{
  ext4_dir dir;
  const ext4_direntry *entry;
  size_t target_len = strlen(target);
  int found = 0;
  int error = ext4_dir_open(&dir, path);
  if (error) return error;
  while ((entry = ext4_dir_entry_next(&dir)) != NULL) {
    if (entry->name_length == target_len &&
        memcmp(entry->name, target, target_len) == 0) {
      found = 1;
      break;
    }
  }
  error = ext4_dir_close(&dir);
  return error ? error : found ? 0 : ENOENT;
}

static int check_no_internal_entries(struct whu_lwext4_volume *volume,
                                     const char *path)
{
  uint64_t cookie = 0;
  struct whu_lwext4_dirent entry;
  int result;
  while ((result = whu_lwext4_readdir(volume, path, &cookie, &entry)) > 0)
    if (strncmp(entry.name, WHU_LWEXT4_ORPHAN_PREFIX,
                sizeof(WHU_LWEXT4_ORPHAN_PREFIX) - 1) == 0)
      return EIO;
  return result < 0 ? EIO : 0;
}

static int raw_internal_entries_exist(const char *path)
{
  ext4_dir dir;
  const ext4_direntry *entry;
  int found = 0;
  if (ext4_dir_open(&dir, path) != EOK) return 1;
  while ((entry = ext4_dir_entry_next(&dir)) != 0)
    if (entry->name_length >= sizeof(WHU_LWEXT4_ORPHAN_PREFIX) - 1 &&
        memcmp(entry->name, WHU_LWEXT4_ORPHAN_PREFIX,
               sizeof(WHU_LWEXT4_ORPHAN_PREFIX) - 1) == 0) {
      found = 1;
    }
  (void)ext4_dir_close(&dir);
  return found;
}

static void close_test_open_set(struct whu_lwext4_open *a,
                                struct whu_lwext4_open *b,
                                struct whu_lwext4_open *c,
                                struct whu_lwext4_open *d,
                                struct whu_lwext4_open *e,
                                struct whu_lwext4_open *f)
{
  if (a) (void)whu_lwext4_open_put(a);
  if (b) (void)whu_lwext4_open_put(b);
  if (c) (void)whu_lwext4_open_put(c);
  if (d) (void)whu_lwext4_open_put(d);
  if (e) (void)whu_lwext4_open_put(e);
  if (f) (void)whu_lwext4_open_put(f);
}

static int mapping_page_test(struct whu_lwext4_volume *volume)
{
  enum { TEST_PAGE_SIZE = 4096 };
  unsigned char page[TEST_PAGE_SIZE];
  struct whu_lwext4_open *open_file = 0;
  struct whu_lwext4_object *object = 0;
  size_t valid = 0;
  int error;

  error = whu_lwext4_create_file(volume, "/whu/private-page", 0600);
  if (!error) error = whu_lwext4_open(volume, "/whu/private-page", O_RDWR,
                                      &open_file);
  if (error) goto private_fail;
  if (whu_lwext4_write_at(open_file, 0, "priv", 4) != 4) goto private_fail;
  object = whu_lwext4_open_object(open_file);
  if (whu_lwext4_mapping_pin(open_file, 0, 2 * TEST_PAGE_SIZE, 0) != 0)
    goto private_fail;
  memset(page, 0xa5, sizeof(page));
  if (whu_lwext4_mapping_page_read(object, 0, page, sizeof(page), &valid) ||
      valid != 4 || memcmp(page, "priv", 4) || page[4] != 0 ||
      whu_lwext4_mapping_page_read(object, TEST_PAGE_SIZE, page,
                                   sizeof(page), &valid) != -6 ||
      whu_lwext4_mapping_page_writeback(object, 0, "nope", 4) != -13)
    goto private_unpin_fail;
  if (whu_lwext4_open_put(open_file) != 0)
    goto private_unpin_fail;
  open_file = 0;
  if (
      whu_lwext4_unlink(volume, "/whu/private-page") != 0 ||
      !raw_internal_entries_exist("/whu/") ||
      whu_lwext4_mapping_page_read(object, 0, page, sizeof(page), &valid) ||
      valid != 4 || memcmp(page, "priv", 4))
    goto private_unpin_fail;
  if (whu_lwext4_object_mapping_unpin(object, 0, 2 * TEST_PAGE_SIZE, 0) != 0 ||
      raw_internal_entries_exist("/whu/")) return EIO;

  open_file = 0;
  error = whu_lwext4_create_file(volume, "/whu/shared-page", 0600);
  if (!error) error = whu_lwext4_open(volume, "/whu/shared-page", O_RDWR,
                                      &open_file);
  if (error) goto shared_fail;
  if (whu_lwext4_write_at(open_file, 0, "initial!", 8) != 8) goto shared_fail;
  object = whu_lwext4_open_object(open_file);
  if (whu_lwext4_mapping_pin(open_file, 0, TEST_PAGE_SIZE, 1) != 0)
    goto shared_fail;
  memset(page, 0, sizeof(page));
  memcpy(page, "share!!!", 8);
  if (whu_lwext4_open_put(open_file) != 0)
    goto shared_unpin_fail;
  open_file = 0;
  if (whu_lwext4_unlink(volume, "/whu/shared-page") != 0 ||
      whu_lwext4_mapping_page_writeback(object, 0, page, sizeof(page)) != 8)
    goto shared_unpin_fail;
  memset(page, 0xa5, sizeof(page));
  if (whu_lwext4_mapping_page_read(object, 0, page, sizeof(page), &valid) ||
      valid != 8 || memcmp(page, "share!!!", 8) || page[8] != 0 ||
      whu_lwext4_object_mapping_unpin(object, 0, TEST_PAGE_SIZE, 1) != 0 ||
      raw_internal_entries_exist("/whu/")) return EIO;
  return 0;

private_unpin_fail:
  if (object)
    (void)whu_lwext4_object_mapping_unpin(object, 0, 2 * TEST_PAGE_SIZE, 0);
private_fail:
  if (open_file) (void)whu_lwext4_open_put(open_file);
  return EIO;
shared_unpin_fail:
  if (object)
    (void)whu_lwext4_object_mapping_unpin(object, 0, TEST_PAGE_SIZE, 1);
shared_fail:
  if (open_file) (void)whu_lwext4_open_put(open_file);
  return EIO;
}

static int filesystem_enospc_test(struct whu_lwext4_volume *volume)
{
  unsigned char buffer[256U * 1024U];
  struct whu_lwext4_open *file = 0;
  uint64_t offset = 0, capacity;
  int saw_enospc = 0, error;

  memset(buffer, 0x6d, sizeof(buffer));
  error = whu_lwext4_open(volume, "/whu/enospc-fill",
                          O_CREAT | O_RDWR, &file);
  if (error) return error;
  capacity = volume->blockdev.device.part_size;
  while (offset < capacity) {
    size_t amount = capacity - offset < sizeof(buffer) ?
                    (size_t)(capacity - offset) : sizeof(buffer);
    int64_t written = whu_lwext4_write_at(file, offset, buffer, amount);
    if (written == -28) {
      saw_enospc = 1;
      break;
    }
    if (written <= 0 || (uint64_t)written > amount) {
      fprintf(stderr, "filesystem fill write at %llu returned %lld\n",
              (unsigned long long)offset, (long long)written);
      error = EIO;
      goto cleanup;
    }
    offset += (uint64_t)written;
  }
  if (!saw_enospc || offset < 32U * 1024U * 1024U) {
    fprintf(stderr, "filesystem did not reach ENOSPC: bytes=%llu capacity=%llu\n",
            (unsigned long long)offset, (unsigned long long)capacity);
    error = EIO;
    goto cleanup;
  }
  {
    const char *link = "/whu/enospc-link";
    const char *large_target =
      "a-symlink-target-longer-than-sixty-bytes-must-allocate-a-data-block";
    struct whu_lwext4_stat stat;
    unsigned cache_depth = volume->blockdev.device.cache_write_back;
    int created = whu_lwext4_symlink(volume, large_target, link);
    int present = whu_lwext4_stat_path(volume, link, &stat);
    if (created != -28 || present != -2 ||
        volume->blockdev.device.cache_write_back != cache_depth) {
      fprintf(stderr, "symlink ENOSPC: create=%d stat=%d writeback depth=%u (was %u)\n",
              created, present, volume->blockdev.device.cache_write_back, cache_depth);
      error = EIO;
      goto cleanup;
    }
  }

cleanup:
  if (file) {
    int close_error = whu_lwext4_open_put(file);
    if (!error && close_error) error = close_error;
  }
  if (saw_enospc && whu_lwext4_unlink(volume, "/whu/enospc-fill") != 0 &&
      !error)
    error = EIO;
  if (saw_enospc && whu_lwext4_volume_sync(volume) != 0 && !error)
    error = EIO;
  if (saw_enospc && !error)
    error = write_pattern("/whu/enospc-recovered", FILE_4M, 113);
  if (saw_enospc && !error)
    error = verify_pattern("/whu/enospc-recovered", FILE_4M, 113);
  if (saw_enospc && !error &&
      whu_lwext4_unlink(volume, "/whu/enospc-recovered") != 0)
    error = EIO;
  if (saw_enospc && !error && whu_lwext4_volume_sync(volume) != 0)
    error = EIO;
  if (!error)
    printf("checkpoint: filesystem ENOSPC returned and freed blocks were reusable\n");
  return error;
}

static int orphaned_target_replace_case(struct whu_lwext4_volume *volume,
                                        const char *source_path,
                                        const char *target_path,
                                        const char *alias_path,
                                        int inject_move_failure)
{
  struct whu_lwext4_open *old_target = 0, *source = 0, *replacement = 0;
  unsigned char contents[3];
  uint32_t inode, mode;
  int error;
  error = whu_lwext4_create_file(volume, source_path, 0600);
  if (!error) error = whu_lwext4_create_file(volume, target_path, 0600);
  if (!error) error = whu_lwext4_open(volume, target_path, O_RDWR, &old_target);
  if (!error) error = whu_lwext4_open(volume, source_path, O_RDWR, &source);
  if (error) goto fail;
  if (whu_lwext4_write_at(old_target, 0, "old", 3) != 3 ||
      whu_lwext4_write_at(source, 0, "new", 3) != 3) {
    error = EIO;
    goto fail;
  }
  error = whu_lwext4_open_put(source);
  source = 0;
  if (error) goto fail;
  error = whu_lwext4_link(volume, target_path, alias_path);
  if (!error) error = whu_lwext4_unlink(volume, target_path);
  if (error || !raw_internal_entries_exist("/whu/")) {
    error = EIO;
    goto fail;
  }
  if (inject_move_failure) rename_fault_mode = 4;
  error = whu_lwext4_rename(volume, source_path, alias_path);
  if ((inject_move_failure && error != -EIO) ||
      (!inject_move_failure && error != 0)) {
    error = EIO;
    goto fail;
  }
  if (whu_lwext4_lookup(volume, alias_path, &inode, &mode) != 0 ||
      (inject_move_failure &&
       whu_lwext4_lookup(volume, source_path, &inode, &mode) != 0) ||
      (!inject_move_failure &&
       whu_lwext4_lookup(volume, source_path, &inode, &mode) != -ENOENT)) {
    error = EIO;
    goto fail;
  }
  error = whu_lwext4_open(volume, alias_path, O_RDONLY, &replacement);
  if (error || whu_lwext4_read_at(replacement, 0, contents, sizeof(contents)) !=
                   sizeof(contents) ||
      memcmp(contents, inject_move_failure ? "old" : "new", sizeof(contents)) ||
      whu_lwext4_read_at(old_target, 0, contents, sizeof(contents)) !=
          sizeof(contents) || memcmp(contents, "old", sizeof(contents))) {
    error = EIO;
    goto fail;
  }
  error = whu_lwext4_open_put(replacement);
  replacement = 0;
  if (!error) error = whu_lwext4_open_put(old_target);
  old_target = 0;
  if (error || raw_internal_entries_exist("/whu/")) return EIO;
  if (inject_move_failure && whu_lwext4_unlink(volume, source_path) != 0)
    return EIO;
  if (whu_lwext4_unlink(volume, alias_path) != 0) return EIO;
  return 0;

fail:
  if (replacement) (void)whu_lwext4_open_put(replacement);
  if (source) (void)whu_lwext4_open_put(source);
  if (old_target) (void)whu_lwext4_open_put(old_target);
  return error ? error : EIO;
}

static int short_read_and_object_key(struct whu_lwext4_volume *volume);

static int owner_and_mode_test(struct whu_lwext4_volume *volume)
{
  const char *file = "/whu/owner-file", *renamed = "/whu/owner-renamed";
  const uint64_t now = UINT64_C(2147483648) * 1000000000U + 999999999U;
  const uint32_t uid = 0xfedcba98, gid = 0x87654321;
  struct whu_lwext4_open *open_file;
  struct whu_lwext4_stat before, after;
  if (whu_lwext4_create_file(volume, file, 06751) ||
      whu_lwext4_set_times(volume, file, -1, 123, INT32_MIN, 456, 10, 42) ||
      whu_lwext4_open(volume, file, O_RDONLY, &open_file))
    return EIO;
  int result = EIO;
  if (whu_lwext4_stat_open(open_file, &before) ||
      whu_lwext4_chown_inode(volume, before.inode, uid, gid, now) ||
      whu_lwext4_stat_path(volume, file, &after) ||
      after.uid != uid || after.gid != gid || (after.mode & 07777) != 0751 ||
      after.ctime != (1LL << 31) || after.ctime_nsec != 999999999U ||
      after.atime != -1 || after.atime_nsec != 123 ||
      after.mtime != INT32_MIN || after.mtime_nsec != 456)
    goto close;
  if (whu_lwext4_rename(volume, file, renamed) ||
      whu_lwext4_chmod(volume, renamed, 06701) ||
      whu_lwext4_unlink(volume, renamed) ||
      whu_lwext4_create_file(volume, file, 0600) ||
      whu_lwext4_chown_inode(volume, before.inode, UINT32_MAX, 41, now - 1) ||
      whu_lwext4_stat_open(open_file, &after) || after.uid != uid ||
      after.gid != 41 || (after.mode & 07777) != 02701 || after.nlink ||
      after.ctime_nsec != 999999998U ||
      whu_lwext4_chown_inode(volume, before.inode, 42, UINT32_MAX, now - 2) ||
      whu_lwext4_stat_open(open_file, &after) || after.uid != 42 || after.gid != 41 ||
      whu_lwext4_stat_path(volume, file, &after) ||
      after.inode == before.inode || after.uid || after.gid)
    goto close;
  if (whu_lwext4_chmod_inode(volume, before.inode, 07777, now - 3) ||
      whu_lwext4_chmod_inode(volume, before.inode, 0100000, now - 4) != -22 ||
      whu_lwext4_stat_open(open_file, &after) || after.mode != 0107777 ||
      after.uid != 42 || after.gid != 41 || after.ctime_nsec != 999999996U ||
      after.atime != -1 || after.mtime != INT32_MIN ||
      whu_lwext4_stat_path(volume, file, &after) || after.mode != 0100600)
    goto close;
  if (whu_lwext4_chown_inode(volume, 0, 1, 2, now) != -116 ||
      whu_lwext4_chown_inode(volume, UINT32_MAX, 1, 2, now) != -116)
    goto close;
  volume->blockdev.device.fs->read_only = true;
  int ro_error = whu_lwext4_chown_inode(volume, before.inode, 1, 2, now);
  int ro_mode = whu_lwext4_chmod_inode(volume, before.inode, 0, now);
  volume->blockdev.device.fs->read_only = false;
  if (ro_error != -30 || ro_mode != -30 || whu_lwext4_stat_open(open_file, &after) ||
      after.uid != 42 || after.gid != 41 || after.ctime_nsec != 999999996U ||
      after.mode != 0107777)
    goto close;
  result = 0;
close:
  if (whu_lwext4_open_put(open_file) || result) return EIO;
  if (whu_lwext4_unlink(volume, file) ||
      whu_lwext4_chown_inode(volume, before.inode, 1, 2, now) != -116 ||
      whu_lwext4_chmod_inode(volume, before.inode, 0, now) != -116)
    return EIO;
  const char *dir = "/whu/owner-dir";
  if (whu_lwext4_mkdir(volume, dir) || whu_lwext4_chmod(volume, dir, 06770) ||
      whu_lwext4_stat_path(volume, dir, &before) ||
      whu_lwext4_chown_inode(volume, before.inode, uid, gid, now) ||
      whu_lwext4_chown_inode(volume, before.inode, UINT32_MAX, UINT32_MAX, now-1) ||
      whu_lwext4_stat_path(volume, dir, &after) || (after.mode & 07777) != 06770 ||
      after.uid != uid || after.gid != gid || after.ctime_nsec != 999999998U ||
      whu_lwext4_chmod_inode(volume, before.inode, 0777, now - 2) ||
      whu_lwext4_stat_path(volume, dir, &after) || after.mode != 0040777 ||
      after.uid != uid || after.gid != gid || after.ctime_nsec != 999999997U ||
      whu_lwext4_rmdir(volume, dir))
    return EIO;
  return 0;
}

static int buffered_tail_test(struct whu_lwext4_volume *volume)
{
  const char *path = "/whu/buffered-tail";
  unsigned char data[12288], check[12288];
  struct whu_lwext4_open *file;
  uint32_t inode, mode;
  for (unsigned i = 0; i < sizeof(data); i++)
    data[i] = (unsigned char)(i * 13 + i / 4096);
  if (whu_lwext4_open(volume, path, O_CREAT | O_RDWR, &file))
    return EIO;
  int error = whu_lwext4_write_at(file, 0, data, 10240) != 10240 ||
              whu_lwext4_sync_open(file, 0) ||
              whu_lwext4_read_at(file, 0, check, sizeof(check)) != 10240 ||
              memcmp(data, check, 10240) ||
              whu_lwext4_truncate(file, sizeof(data)) ||
              whu_lwext4_read_at(file, 0, check, sizeof(check)) != sizeof(check);
  for (unsigned i = 10240; !error && i < sizeof(check); i++)
    if (check[i]) error = EIO;
  // An aligned overwrite inside EOF must preserve the rest of the block.
  if (!error && (whu_lwext4_write_at(file, 8192, data + 8192, 4096) != 4096 ||
                 whu_lwext4_write_at(file, 8192, data, 2048) != 2048 ||
                 whu_lwext4_sync_open(file, 0) ||
                 whu_lwext4_read_at(file, 0, check, sizeof(check)) != sizeof(check) ||
                 memcmp(check, data, 8192) || memcmp(check + 8192, data, 2048) ||
                 memcmp(check + 10240, data + 10240, 2048)))
    error = EIO;
  if (whu_lwext4_open_put(file) || error ||
      whu_lwext4_lookup(volume, path, &inode, &mode) ||
      whu_lwext4_unlink_regular(volume, path, inode + 1, NULL) != -5 ||
      whu_lwext4_lookup(volume, path, &inode, &mode) ||
      whu_lwext4_unlink_regular(volume, path, inode, NULL))
    return EIO;
  printf("PASS buffered tail, overwrite and checked unlink\n");
  return 0;
}

static int sparse_extent_test(struct whu_lwext4_volume *volume)
{
  const uint64_t block = 4096, end = 9 * block + 17;
  const char *path = "/whu/sparse-seek-check";
  struct whu_lwext4_open *file;
  uint64_t position = UINT64_MAX;
  unsigned char bytes[32];
  memset(bytes, 0xff, sizeof(bytes));
  int error = whu_lwext4_open(volume, path, O_CREAT | O_RDWR, &file);
  if (error) return error;
  if (whu_lwext4_write_at(file, 3 * block + 3, "abc", 3) != 3 ||
      whu_lwext4_truncate(file, end) ||
      whu_lwext4_fallocate(file, 5 * block, 2 * block, 1) ||
      whu_lwext4_write_at(file, 6 * block + 9, "z", 1) != 1 ||
      whu_lwext4_data_offset(file, 0, 1, &position) || position != 3 * block ||
      whu_lwext4_data_offset(file, 3 * block + 3, 1, &position) || position != 3 * block + 3 ||
      whu_lwext4_data_offset(file, 3 * block, 0, &position) || position != 4 * block ||
      whu_lwext4_data_offset(file, 5 * block, 0, &position) || position != 5 * block ||
      whu_lwext4_data_offset(file, 5 * block, 1, &position) || position != 6 * block ||
      whu_lwext4_data_offset(file, 7 * block, 1, &position) != -6 ||
      whu_lwext4_data_offset(file, end, 0, &position) != -6 ||
      whu_lwext4_read_at(file, 6 * block, bytes, sizeof(bytes)) != sizeof(bytes))
    error = EIO;
  for (unsigned i = 0; !error && i < sizeof(bytes); i++)
    if (bytes[i] != (i == 9 ? 'z' : 0))
      error = EIO;
  if (!error && (whu_lwext4_sync_open(file, 0) ||
                 whu_lwext4_truncate(file, 3 * block + 4) ||
                 whu_lwext4_truncate(file, 4 * block) ||
                 whu_lwext4_read_at(file, 3 * block, bytes, sizeof(bytes)) != sizeof(bytes)))
    error = EIO;
  for (unsigned i = 0; !error && i < sizeof(bytes); i++)
    if (bytes[i] != (i == 3 ? 'a' : 0))
      error = EIO;
  int close_error = whu_lwext4_open_put(file);
  int unlink_error = whu_lwext4_unlink(volume, path);
  if (error || close_error || unlink_error)
    return EIO;
  printf("PASS sparse data/hole positions, unwritten reservation and old EOF zeroing\n");
  return 0;
}

static int path_only_removed_directory_test(struct whu_lwext4_volume *volume)
{
  const char *name = "/whu/path-only-directory";
  struct whu_lwext4_open *path_handle = NULL, *replacement = NULL;
  struct whu_lwext4_dir *directory = NULL;
  struct whu_lwext4_stat before, after, current;
  struct whu_lwext4_dirent entry;
  uint64_t cookie = 0;
  int error = EIO;

  if (!whu_lwext4_mkdir(volume, name) &&
      !whu_lwext4_open_path(volume, name, &path_handle) &&
      !whu_lwext4_dir_open(volume, name, &directory) &&
      !whu_lwext4_stat_open(path_handle, &before) &&
      !whu_lwext4_rmdir(volume, name) &&
      !whu_lwext4_stat_open(path_handle, &after) &&
      after.inode == before.inode && !after.nlink && !after.size &&
      whu_lwext4_dir_read(directory, &cookie, &entry) == -2 &&
      !whu_lwext4_mkdir(volume, name) &&
      !whu_lwext4_open_path(volume, name, &replacement) &&
      !whu_lwext4_stat_open(replacement, &current) &&
      current.inode != before.inode && current.nlink)
    error = 0;
  if (replacement && whu_lwext4_open_put(replacement)) error = EIO;
  if (directory && whu_lwext4_dir_close(directory)) error = EIO;
  if (path_handle && whu_lwext4_open_put(path_handle)) error = EIO;
  if (whu_lwext4_rmdir(volume, name)) error = EIO;
  if (!error) printf("PASS directory removal and same-name replacement with an O_PATH handle\n");
  return error;
}

static int workload(struct whu_lwext4_volume *volume)
{
  static const unsigned char marker[] = {0x41, 0x00, 0x7f};
  unsigned char contents[16];
  struct whu_lwext4_open *open_file = 0;
  struct whu_lwext4_open *stale_reader = 0, *append_a = 0, *append_b = 0;
  struct whu_lwext4_open *hardlink_open = 0, *renamed_open = 0;
  struct whu_lwext4_open *pin_probe = 0, *write_probe = 0;
  struct whu_lwext4_open *replace_old = 0, *replace_source = 0;
  struct whu_lwext4_open *replace_new = 0;
  struct whu_lwext4_open *reserved_probe = 0;
  struct whu_lwext4_dir *directory_handle = 0;
  struct whu_lwext4_dir *replaced_directory_handle = 0;
  struct whu_lwext4_stat file_stat;
  struct whu_lwext4_stat handle_stat;
  struct whu_lwext4_statfs fs_stat;
  uint32_t lookup_inode, lookup_mode;
  uint32_t old_directory_inode, new_directory_inode;
  uint64_t append_offset_a = 0, append_offset_b = 0;
  uint64_t directory_cookie = 0;
  char link_target[64];
  char long_name_path[270];
  size_t link_length = 0;
  struct whu_lwext4_dirent directory_entry;
  int long_entry_valid;
  int64_t injected_write_result;
  int injected_sync_error, injected_error_observed;
  int error;
  if (short_read_and_object_key(volume) != 0) return EIO;
  if (whu_lwext4_mkdir(volume, "/whu-other/escape") != -22 ||
      whu_lwext4_mkdir(volume, "/whu/../escape") != -22) {
    fprintf(stderr, "namespace mount-root path rejection\n");
    return EIO;
  }
  if (whu_lwext4_statfs(volume, &fs_stat) != 0 ||
      fs_stat.block_size != 4096 || !fs_stat.blocks ||
      fs_stat.blocks_free >= fs_stat.blocks || !fs_stat.files)
    { fprintf(stderr, "statfs values: bsize=%u blocks=%llu free=%llu files=%u\n",
              fs_stat.block_size, (unsigned long long)fs_stat.blocks,
              (unsigned long long)fs_stat.blocks_free, fs_stat.files); return EIO; }
  if (whu_lwext4_create_file(volume, "/whu/created", 0600) != 0 ||
      whu_lwext4_lookup(volume, "/whu/created", &lookup_inode,
                        &lookup_mode) != 0 ||
      !lookup_inode || (lookup_mode & 07777U) != 0600 ||
      whu_lwext4_create_file(volume, "/whu/created", 0600) != -17 ||
      whu_lwext4_lookup(volume, "/whu/missing", &lookup_inode,
                        &lookup_mode) != -2)
    { fprintf(stderr, "create/lookup values: inode=%u mode=%o\n",
              lookup_inode, lookup_mode); return EIO; }
  error = write_pattern("/whu/file-4m", FILE_4M, 17);
  if (error) { fprintf(stderr, "write pattern 4m: %d\n", error); return error; }
  error = write_pattern("/whu/file-a", FILE_8000K, 29);
  if (error) { fprintf(stderr, "write pattern file-a: %d\n", error); return error; }
  error = write_pattern("/whu/file-b", FILE_8000K, 71);
  if (error) { fprintf(stderr, "write pattern file-b: %d\n", error); return error; }
  if (whu_lwext4_chmod(volume, "/whu/file-4m", 0640) != 0 ||
      whu_lwext4_chown(volume, "/whu/file-4m", 1001, 1002) != 0 ||
      whu_lwext4_set_times(volume, "/whu/file-4m",
                           (1ULL << 32) | 1700000001ULL, 123456789U,
                           (2ULL << 32) | 1700000002ULL, 987654321U,
                           (3ULL << 32) | 1700000003ULL, 42U) != 0 ||
      whu_lwext4_stat_path(volume, "/whu/file-4m", &file_stat) != 0 ||
      file_stat.inode == 0 || file_stat.size != FILE_4M ||
      (file_stat.mode & 07777U) != 0640 || file_stat.uid != 1001 ||
      file_stat.gid != 1002 ||
      file_stat.atime != ((1ULL << 32) | 1700000001ULL) ||
      file_stat.mtime != ((2ULL << 32) | 1700000002ULL) ||
      file_stat.ctime != ((3ULL << 32) | 1700000003ULL) ||
      file_stat.atime_nsec != 123456789U ||
      file_stat.mtime_nsec != 987654321U || file_stat.ctime_nsec != 42U ||
      file_stat.nlink != 1 || file_stat.blocks < FILE_4M / 512 ||
      (file_stat.valid & 0x3ffU) != 0x3ffU)
    { fprintf(stderr, "stat fields: ino=%llu size=%llu blocks=%llu nlink=%u valid=%x\n",
              (unsigned long long)file_stat.inode,
              (unsigned long long)file_stat.size,
              (unsigned long long)file_stat.blocks, file_stat.nlink,
              file_stat.valid); return EIO; }
  if (whu_lwext4_set_times(volume, "/whu/file-4m",
                           1, 1000000000U, 2, 0, 3, 0) != -22 ||
      whu_lwext4_set_times(volume, "/whu/file-4m",
                           (3LL << 32) + INT32_MAX + 1, 0, 2, 0, 3, 0) != -22 ||
      whu_lwext4_set_times(volume, "/whu/file-4m",
                           (int64_t)INT32_MIN - 1, 0, 2, 0, 3, 0) != -22 ||
      whu_lwext4_stat_path(volume, "/whu/file-4m", &file_stat) != 0 ||
      file_stat.atime != ((1ULL << 32) | 1700000001ULL) ||
      file_stat.atime_nsec != 123456789U)
    { fprintf(stderr, "invalid nanoseconds changed inode timestamps\n");
      return EIO; }
  if (whu_lwext4_set_times(volume, "/whu/created",
                           (3LL << 32) + INT32_MAX, 999999999U,
                           INT32_MIN, 0, -1, 0) != 0 ||
      whu_lwext4_stat_path(volume, "/whu/created", &file_stat) != 0 ||
      file_stat.atime != (3LL << 32) + INT32_MAX ||
      file_stat.mtime != INT32_MIN || file_stat.ctime != -1 ||
      file_stat.atime_nsec != 999999999U)
    { fprintf(stderr, "epoch-3 timestamp with maximum nanoseconds was not preserved\n");
      return EIO; }

  error = whu_lwext4_open(volume, "/whu/file-4m", O_RDONLY, &pin_probe);
  if (error) { fprintf(stderr, "B4 read open: %d\n", error); return -error; }
  error = whu_lwext4_object_exec_pin(whu_lwext4_open_object(pin_probe));
  if (error) { fprintf(stderr, "B4 exec pin: %d\n", error); return -error; }
  error = whu_lwext4_open(volume, "/whu/file-4m", O_RDWR, &write_probe);
  if (error != -26) {
    fprintf(stderr, "B4 write open during exec: %d\n", error);
    (void)whu_lwext4_object_exec_unpin(whu_lwext4_open_object(pin_probe));
    (void)whu_lwext4_open_put(pin_probe);
    return EIO;
  }
  error = whu_lwext4_object_mapping_pin(whu_lwext4_open_object(pin_probe), 0,
                                        4096, 1);
  if (error != -26) {
    fprintf(stderr, "B4 shared write map during exec: %d\n", error);
    (void)whu_lwext4_object_exec_unpin(whu_lwext4_open_object(pin_probe));
    (void)whu_lwext4_open_put(pin_probe);
    return EIO;
  }
  error = whu_lwext4_object_exec_unpin(whu_lwext4_open_object(pin_probe));
  if (error) { fprintf(stderr, "B4 exec unpin: %d\n", error); return EIO; }
  error = whu_lwext4_open_put(pin_probe);
  if (error)
  {
    fprintf(stderr, "B4 pin handle close: %d\n", error);
    return EIO;
  }
  pin_probe = 0;
  error = whu_lwext4_open(volume, "/whu/file-4m", O_RDONLY, &pin_probe);
  if (error) { fprintf(stderr, "B4 second read open: %d\n", error); return -error; }
  error = whu_lwext4_object_mapping_pin(whu_lwext4_open_object(pin_probe), 0,
                                       4096, 1);
  {
    int blocked_exec = error ? 0 : whu_lwext4_object_exec_pin(
        whu_lwext4_open_object(pin_probe));
    int map_unpin = error ? -1 : whu_lwext4_object_mapping_unpin(
        whu_lwext4_open_object(pin_probe), 0, 4096, 1);
    if (blocked_exec == 0)
      (void)whu_lwext4_object_exec_unpin(whu_lwext4_open_object(pin_probe));
    if (error || blocked_exec != -26 || map_unpin != 0) {
      fprintf(stderr, "B4 shared map blocks exec pin: pin=%d exec=%d unpin=%d\n",
              error, blocked_exec, map_unpin);
      return EIO;
    }
  }
  error = whu_lwext4_object_mapping_pin(whu_lwext4_open_object(pin_probe), 0,
                                        4096, 0);
  if (error) { fprintf(stderr, "B4 private map pin: %d\n", error); return EIO; }
  error = whu_lwext4_open(volume, "/whu/file-4m", O_RDWR, &write_probe);
  if (error) { fprintf(stderr, "B4 write open for truncate: %d\n", error); return EIO; }
  if (whu_lwext4_object_exec_pin(whu_lwext4_open_object(write_probe)) != -26) {
    fprintf(stderr, "B4 writable handle blocks exec pin\n");
    return EIO;
  }
  error = whu_lwext4_truncate(write_probe, 0);
  if (error != -16) { fprintf(stderr, "B4 truncate mapped range: %d\n", error); return EIO; }
  error = whu_lwext4_object_mapping_unpin(whu_lwext4_open_object(pin_probe), 0,
                                          4096, 0);
  if (error) { fprintf(stderr, "B4 private map unpin: %d\n", error); return EIO; }
  error = whu_lwext4_open_put(write_probe);
  if (error) { fprintf(stderr, "B4 write handle close: %d\n", error); return EIO; }
  error = whu_lwext4_open_put(pin_probe);
  if (error) { fprintf(stderr, "B4 read handle close: %d\n", error); return EIO; }
  write_probe = pin_probe = 0;

  error = whu_lwext4_rename(volume, "/whu/file-b", "/whu/renamed-b");
  if (error) { fprintf(stderr, "file rename: %d\n", error); return -error; }
  error = whu_lwext4_link(volume, "/whu/file-4m", "/whu/hardlink-4m");
  if (error) { fprintf(stderr, "hardlink create: %d\n", error); return -error; }
  if (whu_lwext4_stat_path(volume, "/whu/file-4m", &file_stat) != 0 ||
      file_stat.nlink != 2) {
    fprintf(stderr, "hardlink stat nlink: %u\n", file_stat.nlink);
    return EIO;
  }
  error = whu_lwext4_rename(volume, "/whu/file-4m", "/whu/hardlink-4m");
  if (error ||
      whu_lwext4_lookup(volume, "/whu/file-4m", &old_directory_inode,
                        &lookup_mode) != 0 ||
      whu_lwext4_lookup(volume, "/whu/hardlink-4m", &new_directory_inode,
                        &lookup_mode) != 0 ||
      old_directory_inode != new_directory_inode ||
      whu_lwext4_stat_path(volume, "/whu/file-4m", &file_stat) != 0 ||
      file_stat.nlink != 2) {
    fprintf(stderr, "same-inode hardlink rename: error=%d\n", error);
    return EIO;
  }
  error = whu_lwext4_symlink(volume, "/whu/file-a", "/whu/symlink-a");
  if (error) { fprintf(stderr, "symlink create: %d\n", error); return -error; }
  error = whu_lwext4_readlink(volume, "/whu/symlink-a", link_target,
                              sizeof(link_target), &link_length);
  if (error || link_length != strlen("/whu/file-a") ||
      memcmp(link_target, "/whu/file-a", link_length))
    { fprintf(stderr, "readlink: error=%d length=%zu\n", error, link_length);
      return error ? -error : EIO; }
  error = whu_lwext4_mkdir(volume, "/whu/subdir");
  if (error) { fprintf(stderr, "mkdir subdir: %d\n", error); return -error; }
  error = whu_lwext4_create_file(volume, "/whu/subdir/entry", 0600);
  if (error) { fprintf(stderr, "dir child create: %d\n", error); return -error; }
  error = whu_lwext4_dir_open(volume, "/whu/subdir", &directory_handle);
  if (error) { fprintf(stderr, "dir handle open: %d\n", error); return -error; }
  error = whu_lwext4_rmdir(volume, "/whu/subdir");
  if (error != -39) {
    fprintf(stderr, "rmdir nonempty open directory: %d\n", error);
    return EIO;
  }
  error = whu_lwext4_rename(volume, "/whu/subdir", "/whu/moved-dir");
  if (error) { fprintf(stderr, "rename open directory: %d\n", error); return -error; }
  while ((error = whu_lwext4_dir_read(directory_handle, &directory_cookie,
                                      &directory_entry)) > 0) {
    if (directory_entry.name_length == 5 &&
        memcmp(directory_entry.name, "entry", 5) == 0)
      break;
  }
  if (error != 1) {
    fprintf(stderr, "read renamed directory entry: %d\n", error);
    return EIO;
  }
  error = whu_lwext4_dir_close(directory_handle);
  if (error) { fprintf(stderr, "dir handle close: %d\n", error); return EIO; }
  directory_handle = 0;
  error = whu_lwext4_unlink(volume, "/whu/moved-dir/entry");
  if (error) { fprintf(stderr, "unlink renamed child: %d\n", error); return EIO; }
  error = whu_lwext4_rmdir(volume, "/whu/moved-dir");
  if (error)
  {
    fprintf(stderr, "rmdir renamed directory: %d\n", error);
    return EIO;
  }
  error = whu_lwext4_mkdir(volume, "/whu/tree");
  if (error) { fprintf(stderr, "mkdir prefix boundary: %d\n", error); return EIO; }
  error = whu_lwext4_rename(volume, "/whu/tree", "/whu/treehouse");
  if (error) { fprintf(stderr, "rename sibling prefix: %d\n", error); return EIO; }
  error = whu_lwext4_rmdir(volume, "/whu/treehouse");
  if (error) { fprintf(stderr, "rmdir sibling prefix: %d\n", error); return EIO; }

  memcpy(long_name_path, "/whu/", 5);
  memset(long_name_path + 5, 'n', 254);
  long_name_path[259] = '\0';
  error = whu_lwext4_create_file(volume, long_name_path, 0600);
  if (error) { fprintf(stderr, "create 254-byte name: %d\n", error); return EIO; }
  memset(long_name_path + 5, 'm', 255);
  long_name_path[260] = '\0';
  error = whu_lwext4_create_file(volume, long_name_path, 0600);
  if (error != -36) {
    fprintf(stderr, "reject 255-byte name: %d\n", error);
    return EIO;
  }
  memset(&directory_entry, 0, sizeof(directory_entry));
  directory_cookie = 0;
  do {
    error = whu_lwext4_readdir(volume, "/whu/", &directory_cookie,
                               &directory_entry);
  } while (error == 1 && directory_entry.name_length != 254);
  long_entry_valid = error == 1 && directory_entry.name_length == 254;
  for (unsigned i = 0; long_entry_valid && i < 254; i++)
    if (directory_entry.name[i] != 'n') long_entry_valid = 0;
  if (!long_entry_valid) {
    fprintf(stderr, "read 254-byte name entry: result=%d length=%u\n",
            error, directory_entry.name_length);
    return EIO;
  }
  memset(long_name_path + 5, 'n', 254);
  long_name_path[259] = '\0';
  error = whu_lwext4_unlink(volume, long_name_path);
  if (error) { fprintf(stderr, "unlink 254-byte name: %d\n", error); return EIO; }

  error = whu_lwext4_create_file(volume, "/whu/rename-source", 0600);
  if (error) { fprintf(stderr, "create rename source: %d\n", error); return EIO; }
  error = whu_lwext4_create_file(volume, "/whu/rename-target", 0600);
  if (error) { fprintf(stderr, "create rename target: %d\n", error); return EIO; }
  error = whu_lwext4_open(volume, "/whu/rename-source", O_RDWR,
                          &replace_source);
  if (error) { fprintf(stderr, "open rename source: %d\n", error); return EIO; }
  error = whu_lwext4_open(volume, "/whu/rename-target", O_RDWR,
                          &replace_new);
  if (error) { fprintf(stderr, "open rename target: %d\n", error); return EIO; }
  if (whu_lwext4_write_at(replace_source, 0, "new", 3) != 3 ||
      whu_lwext4_write_at(replace_new, 0, "old", 3) != 3 ||
      whu_lwext4_open_put(replace_source) != 0 ||
      whu_lwext4_open_put(replace_new) != 0) {
    fprintf(stderr, "write/close rename files failed\n");
    return EIO;
  }
  replace_source = replace_new = 0;
  error = whu_lwext4_open(volume, "/whu/rename-target", O_RDONLY,
                          &replace_old);
  if (error) { fprintf(stderr, "open old rename target: %d\n", error); return EIO; }
  error = whu_lwext4_rename2(volume, "/whu/rename-source", "/whu/rename-target",
                             WHU_LWEXT4_RENAME_NOREPLACE, NULL);
  if (error != -17) { fprintf(stderr, "rename no-replace: %d\n", error); return EIO; }
  error = whu_lwext4_rename2(volume, "/whu/rename-source", "/whu/rename-target",
                             2, NULL);
  if (error != -22) { fprintf(stderr, "rename unsupported flags: %d\n", error); return EIO; }
  error = whu_lwext4_rename(volume, "/whu/rename-source", "/whu/rename-target");
  if (error) { fprintf(stderr, "replace file rename: %d\n", error); return EIO; }
  if (whu_lwext4_read_at(replace_old, 0, contents, 3) != 3 ||
      memcmp(contents, "old", 3) != 0 ||
      !raw_internal_entries_exist("/whu/")) {
    fprintf(stderr, "old open target did not retain contents/orphan\n");
    return EIO;
  }
  error = whu_lwext4_open(volume, "/whu/rename-target", O_RDONLY,
                          &replace_new);
  if (error || whu_lwext4_read_at(replace_new, 0, contents, 3) != 3 ||
      memcmp(contents, "new", 3) != 0) {
    fprintf(stderr, "replacement target content: open=%d\n", error);
    return EIO;
  }
  error = whu_lwext4_open_put(replace_new);
  if (error) { fprintf(stderr, "close replacement handle: %d\n", error); return EIO; }
  error = whu_lwext4_open_put(replace_old);
  if (error) { fprintf(stderr, "close replaced old handle: %d\n", error); return EIO; }
  if (raw_internal_entries_exist("/whu/")) {
    fprintf(stderr, "file replacement orphan remained after close\n");
    return EIO;
  }
  replace_new = replace_old = 0;
  fprintf(stderr, "checkpoint: file replacement complete\n");

  error = whu_lwext4_mkdir(volume, "/whu/dir-source");
  if (error) { fprintf(stderr, "mkdir rename source dir: %d\n", error); return EIO; }
  error = whu_lwext4_create_file(volume, "/whu/dir-source/child", 0600);
  if (error) { fprintf(stderr, "create rename source child: %d\n", error); return EIO; }
  error = whu_lwext4_mkdir(volume, "/whu/dir-target");
  if (error) { fprintf(stderr, "mkdir rename target dir: %d\n", error); return EIO; }
  error = whu_lwext4_lookup(volume, "/whu/dir-target", &old_directory_inode,
                            &lookup_mode);
  if (error || (lookup_mode & S_IFMT) != S_IFDIR) {
    fprintf(stderr, "lookup old rename dir: error=%d mode=%o\n", error, lookup_mode);
    return EIO;
  }
  error = whu_lwext4_stat_path(volume, "/whu/dir-target", &file_stat);
  if (error || file_stat.inode != old_directory_inode ||
      (file_stat.mode & S_IFMT) != S_IFDIR ||
      (file_stat.valid & (WHU_LWEXT4_STAT_INO | WHU_LWEXT4_STAT_SIZE |
                          WHU_LWEXT4_STAT_MODE | WHU_LWEXT4_STAT_NLINK |
                          WHU_LWEXT4_STAT_BLOCKS)) !=
       (WHU_LWEXT4_STAT_INO | WHU_LWEXT4_STAT_SIZE |
        WHU_LWEXT4_STAT_MODE | WHU_LWEXT4_STAT_NLINK |
        WHU_LWEXT4_STAT_BLOCKS)) {
    fprintf(stderr, "stat directory: error=%d inode=%llu mode=%o valid=%x\n",
            error, (unsigned long long)file_stat.inode, file_stat.mode,
            file_stat.valid);
    return EIO;
  }
  error = whu_lwext4_dir_open(volume, "/whu/dir-target",
                              &replaced_directory_handle);
  if (error) { fprintf(stderr, "open old rename dir: %d\n", error); return EIO; }
  struct whu_lwext4_rename_result rename_result;
  error = whu_lwext4_rename2(volume, "/whu/dir-source", "/whu/dir-target",
                             WHU_LWEXT4_RENAME_NOREPLACE, &rename_result);
  if (error != -17 || rename_result.moved || rename_result.removed_dir)
    { fprintf(stderr, "directory no-replace: %d\n", error); return EIO; }
  error = whu_lwext4_rename2(volume, "/whu/dir-source", "/whu/dir-target",
                             0, &rename_result);
  if (error || !rename_result.moved || rename_result.removed_dir != old_directory_inode)
    { fprintf(stderr, "replace directory rename: %d\n", error); return EIO; }
  error = whu_lwext4_lookup(volume, "/whu/dir-target", &new_directory_inode,
                            &lookup_mode);
  if (error || old_directory_inode == new_directory_inode ||
      (lookup_mode & S_IFMT) != S_IFDIR) {
    fprintf(stderr, "lookup replacement directory: error=%d old=%u new=%u\n",
            error, old_directory_inode, new_directory_inode);
    return EIO;
  }
  error = whu_lwext4_lookup(volume, "/whu/dir-target/child", &lookup_inode,
                            &lookup_mode);
  if (error || !raw_internal_entries_exist("/whu/")) {
    fprintf(stderr, "replacement directory child/orphan: error=%d\n", error);
    return EIO;
  }
  directory_cookie = 0;
  error = whu_lwext4_dir_read(replaced_directory_handle, &directory_cookie,
                              &directory_entry);
  if (error != 1) { fprintf(stderr, "read old replaced directory: %d\n", error); return EIO; }
  error = whu_lwext4_dir_close(replaced_directory_handle);
  if (error) { fprintf(stderr, "close old replaced directory: %d\n", error); return EIO; }
  if (raw_internal_entries_exist("/whu/")) { fprintf(stderr, "replaced directory orphan remained\n"); return EIO; }
  error = whu_lwext4_unlink(volume, "/whu/dir-target/child");
  if (error) { fprintf(stderr, "unlink replacement directory child: %d\n", error); return EIO; }
  error = whu_lwext4_rmdir(volume, "/whu/dir-target");
  if (error) { fprintf(stderr, "rmdir replacement directory: %d\n", error); return EIO; }
  replaced_directory_handle = 0;

  error = whu_lwext4_create_file(volume, "/whu/fault-source", 0600);
  if (!error) error = whu_lwext4_create_file(volume, "/whu/fault-target", 0600);
  if (!error) error = whu_lwext4_open(volume, "/whu/fault-target", O_RDWR,
                                      &replace_old);
  if (error || whu_lwext4_write_at(replace_old, 0, "kept", 4) != 4) {
    fprintf(stderr, "prepare rename compensation case: %d\n", error);
    return EIO;
  }
  rename_fault_mode = 1;
  error = whu_lwext4_rename(volume, "/whu/fault-source", "/whu/fault-target");
  if (error != -EIO ||
      whu_lwext4_lookup(volume, "/whu/fault-source", &lookup_inode,
                        &lookup_mode) != 0 ||
      whu_lwext4_lookup(volume, "/whu/fault-target", &lookup_inode,
                        &lookup_mode) != 0 ||
      whu_lwext4_read_at(replace_old, 0, contents, 4) != 4 ||
      memcmp(contents, "kept", 4) != 0 || raw_internal_entries_exist("/whu/")) {
    fprintf(stderr, "rename source failure rollback: error=%d\n", error);
    return EIO;
  }
  rename_fault_mode = 2;
  error = whu_lwext4_rename(volume, "/whu/fault-source", "/whu/fault-target");
  if (error != -EIO ||
      whu_lwext4_lookup(volume, "/whu/fault-source", &lookup_inode,
                        &lookup_mode) != 0 ||
      whu_lwext4_lookup(volume, "/whu/fault-target", &lookup_inode,
                        &lookup_mode) != -ENOENT ||
      !raw_internal_entries_exist("/whu/") ||
      whu_lwext4_read_at(replace_old, 0, contents, 4) != 4 ||
      memcmp(contents, "kept", 4) != 0) {
    fprintf(stderr, "rename compensation failure state: error=%d\n", error);
    return EIO;
  }
  error = whu_lwext4_open_put(replace_old);
  replace_old = 0;
  if (error || whu_lwext4_lookup(volume, "/whu/fault-target", &lookup_inode,
                                 &lookup_mode) != 0 ||
      raw_internal_entries_exist("/whu/")) {
    fprintf(stderr, "rename deferred target restoration: error=%d\n", error);
    return EIO;
  }
  if (whu_lwext4_unlink(volume, "/whu/fault-source") != 0 ||
      whu_lwext4_unlink(volume, "/whu/fault-target") != 0) {
    fprintf(stderr, "cleanup rename compensation files\n");
    return EIO;
  }
  if (orphaned_target_replace_case(volume,
          "/whu/orphan-replace-source", "/whu/orphan-replace-target",
          "/whu/orphan-replace-alias", 0) != 0 ||
      orphaned_target_replace_case(volume,
          "/whu/orphan-replace-fault-source",
          "/whu/orphan-replace-fault-target",
          "/whu/orphan-replace-fault-alias", 1) != 0) {
    fprintf(stderr, "rename over an already orphaned hardlink failed\n");
    return EIO;
  }

  error = whu_lwext4_mkdir(volume, "/whu/dir-source-busy");
  if (error) { fprintf(stderr, "mkdir busy source: %d\n", error); return EIO; }
  error = whu_lwext4_mkdir(volume, "/whu/dir-target-busy");
  if (error) { fprintf(stderr, "mkdir busy target: %d\n", error); return EIO; }
  error = whu_lwext4_create_file(volume, "/whu/dir-target-busy/entry", 0600);
  if (error) { fprintf(stderr, "create busy entry: %d\n", error); return EIO; }
  error = whu_lwext4_rename(volume, "/whu/dir-source-busy",
                            "/whu/dir-target-busy");
  if (error != -39) { fprintf(stderr, "rename over busy directory: %d\n", error); return EIO; }
  error = whu_lwext4_lookup(volume, "/whu/dir-source-busy", &lookup_inode,
                            &lookup_mode);
  if (error) { fprintf(stderr, "source after busy rename: %d\n", error); return EIO; }
  error = whu_lwext4_unlink(volume, "/whu/dir-target-busy/entry");
  if (error) { fprintf(stderr, "unlink busy entry: %d\n", error); return EIO; }
  error = whu_lwext4_rmdir(volume, "/whu/dir-source-busy");
  if (error) { fprintf(stderr, "rmdir busy source: %d\n", error); return EIO; }
  error = whu_lwext4_rmdir(volume, "/whu/dir-target-busy");
  if (error) { fprintf(stderr, "rmdir busy target: %d\n", error); return EIO; }
  fprintf(stderr, "checkpoint: replace tests complete\n");

  error = check_directory_entry("/whu/", "renamed-b");
  if (error) { fprintf(stderr, "verify renamed-b after directory work: %d\n", error); return error; }

  error = whu_lwext4_open(volume, "/whu/backend-file",
                          O_CREAT | O_TRUNC | O_RDWR, &open_file);
  if (error) { fprintf(stderr, "create backend-file: %d\n", error); return EIO; }
  error = whu_lwext4_open(volume, "/whu/backend-file", O_RDONLY,
                          &stale_reader);
  if (error) fprintf(stderr, "open stale reader: %d\n", error);
  if (!error) {
    error = whu_lwext4_open(volume, "/whu/backend-file", O_RDWR | O_APPEND,
                            &append_a);
    if (error) fprintf(stderr, "open first append handle: %d\n", error);
  }
  if (!error) {
    error = whu_lwext4_open(volume, "/whu/backend-file", O_RDWR | O_APPEND,
                            &append_b);
    if (error) fprintf(stderr, "open second append handle: %d\n", error);
  }
  if (error) {
    close_test_open_set(open_file, stale_reader, append_a, append_b,
                        hardlink_open, renamed_open);
    return EIO;
  }
  error = whu_lwext4_link(volume, "/whu/backend-file",
                          "/whu/backend-hardlink");
  if (error) fprintf(stderr, "create backend hardlink: %d\n", error);
  if (!error) {
    error = whu_lwext4_link(volume, "/whu/backend-file",
                            "/whu/backend-survivor");
    if (error) fprintf(stderr, "create backend survivor: %d\n", error);
  }
  if (!error) {
    error = whu_lwext4_open(volume, "/whu/backend-hardlink", O_RDONLY,
                            &hardlink_open);
    if (error) fprintf(stderr, "open backend hardlink: %d\n", error);
  }
  if (!error && !whu_lwext4_open_same_object(open_file, hardlink_open)) {
    fprintf(stderr, "hardlink object identity mismatch\n");
    error = EIO;
  }
  if (!error) {
    error = whu_lwext4_rename(volume, "/whu/backend-file",
                              "/whu/backend-renamed");
    if (error) fprintf(stderr, "rename backend file: %d\n", error);
  }
  if (!error) {
    error = whu_lwext4_open(volume, "/whu/backend-renamed", O_RDONLY,
                            &renamed_open);
    if (error) fprintf(stderr, "open renamed backend file: %d\n", error);
  }
  if (!error && !whu_lwext4_open_same_object(open_file, renamed_open)) {
    fprintf(stderr, "renamed object identity mismatch\n");
    error = EIO;
  }
  if (error) {
    close_test_open_set(open_file, stale_reader, append_a, append_b,
                        hardlink_open, renamed_open);
    return EIO;
  }
  error = whu_lwext4_open_get(open_file);
  if (error) fprintf(stderr, "open get: %d\n", error);
  if (!error) {
    error = whu_lwext4_open_put(open_file);
    if (error) fprintf(stderr, "open put: %d\n", error);
  }
  if (!error && whu_lwext4_read_at(stale_reader, 0, 0, 0) != 0) {
    fprintf(stderr, "zero read rejected\n"); error = EIO;
  }
  if (!error && whu_lwext4_read_at(stale_reader,
             volume->blockdev.device.part_size + 1, contents, 1) != 0) {
    fprintf(stderr, "read past eof mismatch\n"); error = EIO;
  }
  if (!error && whu_lwext4_read_at(stale_reader, UINT64_MAX, contents, 1) != -22) {
    fprintf(stderr, "read overflow mismatch\n"); error = EIO;
  }
  if (!error && whu_lwext4_write_at(stale_reader, 0, "x", 1) != -13) {
    fprintf(stderr, "write to read-only handle mismatch\n"); error = EIO;
  }
  if (!error && whu_lwext4_write_at(open_file,
             volume->blockdev.device.part_size, "x", 1) != -27) {
    fprintf(stderr, "write past volume mismatch\n"); error = EIO;
  }
  if (error) {
    close_test_open_set(open_file, stale_reader, append_a, append_b,
                        hardlink_open, renamed_open);
    return EIO;
  }
  if (whu_lwext4_write_at(open_file, 8, marker, sizeof(marker)) !=
      (int64_t)sizeof(marker)) {
    fprintf(stderr, "write marker failed\n");
    close_test_open_set(open_file, stale_reader, append_a, append_b,
                        hardlink_open, renamed_open);
    return EIO;
  }
  memset(contents, 0xff, sizeof(contents));
  if (whu_lwext4_read_at(open_file, 0, contents, 11) != 11) {
    fprintf(stderr, "read zero-filled hole failed\n");
    close_test_open_set(open_file, stale_reader, append_a, append_b,
                        hardlink_open, renamed_open);
    return EIO;
  }
  for (unsigned i = 0; i < 8; i++)
    if (contents[i] != 0) {
      close_test_open_set(open_file, stale_reader, append_a, append_b,
                          hardlink_open, renamed_open);
      return EIO;
    }
  if (memcmp(contents + 8, marker, sizeof(marker)) != 0 ||
      whu_lwext4_read_at(open_file, 11, contents, 1) != 0 ||
      whu_lwext4_read_at(stale_reader, 8, contents, 3) != 3 ||
      memcmp(contents, marker, sizeof(marker)) != 0 ||
      whu_lwext4_append(append_a, "A", 1, &append_offset_a) != 1 ||
      whu_lwext4_append(append_b, "B", 1, &append_offset_b) != 1 ||
      append_offset_a != 11 || append_offset_b != 12 ||
      whu_lwext4_read_at(stale_reader, 11, contents, 2) != 2 ||
      memcmp(contents, "AB", 2) != 0 ||
      whu_lwext4_truncate(open_file, 5000) != 0 ||
      whu_lwext4_truncate(open_file, 4) != 0 ||
      whu_lwext4_truncate(open_file, 9) != 0 ||
      whu_lwext4_read_at(open_file, 0, contents, 9) != 9) {
    fprintf(stderr, "append/truncate/read sequence failed: offsets=%llu,%llu\n",
            (unsigned long long)append_offset_a,
            (unsigned long long)append_offset_b);
    close_test_open_set(open_file, stale_reader, append_a, append_b,
                        hardlink_open, renamed_open);
    return EIO;
  }
  for (unsigned i = 0; i < 9; i++)
    if (contents[i] != 0) {
      fprintf(stderr, "truncate regrow byte %u is %u\n", i, contents[i]);
      close_test_open_set(open_file, stale_reader, append_a, append_b,
                          hardlink_open, renamed_open);
      return EIO;
    }
  if (whu_lwext4_unlink(volume, "/whu/backend-renamed") != 0 ||
      whu_lwext4_unlink(volume, "/whu/backend-hardlink") != 0 ||
      whu_lwext4_open(volume, "/whu/backend-renamed", O_RDONLY,
                      &reserved_probe) != -2 ||
      whu_lwext4_open(volume, "/whu/.whu-orphan-hidden", O_RDONLY,
                      &reserved_probe) != -2 ||
      whu_lwext4_write_at(open_file, 0, "Q", 1) != 1 ||
      whu_lwext4_read_at(hardlink_open, 0, contents, 1) != 1 ||
      contents[0] != 'Q' || !raw_internal_entries_exist("/whu/") ||
      check_no_internal_entries(volume, "/whu/") != 0) {
    fprintf(stderr, "open-unlink alias and readdir checks failed\n");
    close_test_open_set(open_file, stale_reader, append_a, append_b,
                        hardlink_open, renamed_open);
    return EIO;
  }
  error = whu_lwext4_open_put(append_b);
  if (error) { fprintf(stderr, "close append handle B: %d\n", error); return EIO; }
  error = whu_lwext4_open_put(append_a);
  if (error) { fprintf(stderr, "close append handle A: %d\n", error); return EIO; }
  error = whu_lwext4_open_put(stale_reader);
  if (error) { fprintf(stderr, "close stale reader: %d\n", error); return EIO; }
  error = whu_lwext4_open_put(open_file);
  if (error) { fprintf(stderr, "close primary handle: %d\n", error); return EIO; }
  error = whu_lwext4_open_put(hardlink_open);
  if (error) { fprintf(stderr, "close hardlink handle: %d\n", error); return EIO; }
  error = whu_lwext4_open_put(renamed_open);
  if (error) { fprintf(stderr, "close renamed handle: %d\n", error); return EIO; }
  if (raw_internal_entries_exist("/whu/")) { fprintf(stderr, "orphan remains after close set\n"); return EIO; }
  if (whu_lwext4_mkdir(volume, "/whu/nonempty") != 0) return EIO;
  if (whu_lwext4_open(volume, "/whu/nonempty/child",
                      O_CREAT | O_WRONLY, &reserved_probe) != 0)
    return EIO;
  if (whu_lwext4_open_put(reserved_probe) != 0 ||
      whu_lwext4_rmdir(volume, "/whu/nonempty") != -39 ||
      whu_lwext4_unlink(volume, "/whu/nonempty/child") != 0 ||
      whu_lwext4_rmdir(volume, "/whu/nonempty") != 0 ||
      whu_lwext4_mkdir(volume, "/whu/unlink-directory") != 0 ||
      whu_lwext4_unlink(volume, "/whu/unlink-directory") != -21 ||
      whu_lwext4_rmdir(volume, "/whu/unlink-directory") != 0)
    return EIO;
  if (whu_lwext4_open(volume, "/whu/open-unlink-only",
                      O_CREAT | O_RDWR, &reserved_probe) != 0 ||
      whu_lwext4_write_at(reserved_probe, 0, "orphan", 6) != 6 ||
      whu_lwext4_link(volume, "/whu/open-unlink-only",
                      "/whu/open-unlink-alias") != 0 ||
      whu_lwext4_unlink(volume, "/whu/open-unlink-only") != 0 ||
      !raw_internal_entries_exist("/whu/") ||
      whu_lwext4_stat_open(reserved_probe, &handle_stat) != 0 ||
      handle_stat.inode == 0 || handle_stat.size != 6 ||
      handle_stat.nlink != 1 ||
      !handle_stat.blocks || (handle_stat.mode & 0170000U) != 0100000U ||
      (handle_stat.valid & (WHU_LWEXT4_STAT_INO | WHU_LWEXT4_STAT_SIZE |
                            WHU_LWEXT4_STAT_MODE | WHU_LWEXT4_STAT_UID |
                            WHU_LWEXT4_STAT_GID | WHU_LWEXT4_STAT_NLINK |
                            WHU_LWEXT4_STAT_BLOCKS | WHU_LWEXT4_STAT_ATIME |
                            WHU_LWEXT4_STAT_MTIME | WHU_LWEXT4_STAT_CTIME)) !=
          (WHU_LWEXT4_STAT_INO | WHU_LWEXT4_STAT_SIZE |
           WHU_LWEXT4_STAT_MODE | WHU_LWEXT4_STAT_UID |
           WHU_LWEXT4_STAT_GID | WHU_LWEXT4_STAT_NLINK |
           WHU_LWEXT4_STAT_BLOCKS | WHU_LWEXT4_STAT_ATIME |
           WHU_LWEXT4_STAT_MTIME | WHU_LWEXT4_STAT_CTIME) ||
      whu_lwext4_read_at(reserved_probe, 0, contents, 6) != 6 ||
      memcmp(contents, "orphan", 6) != 0 ||
      check_no_internal_entries(volume, "/whu/") != 0)
    return EIO;
  if (whu_lwext4_unlink(volume, "/whu/open-unlink-alias") != 0 ||
      whu_lwext4_stat_open(reserved_probe, &handle_stat) != 0 ||
      handle_stat.nlink != 0)
    return EIO;
  error = whu_lwext4_open_put(reserved_probe);
  reserved_probe = 0;
  if (error != 0 || volume->live_objects != 0 ||
      raw_internal_entries_exist("/whu/")) return EIO;
  error = mapping_page_test(volume);
  if (error) { fprintf(stderr, "mapping page source/writeback: %d\n", error); return error; }
  if (volume->live_objects != 0 || raw_internal_entries_exist("/whu/"))
    return EIO;
  if (whu_lwext4_mkdir(volume, "/whu/empty-dir") != 0 ||
      whu_lwext4_rmdir(volume, "/whu/empty-dir") != 0) return EIO;

  error = whu_lwext4_open(volume, "/whu/device-write-fault",
                          O_CREAT | O_RDWR, &reserved_probe);
  if (error) { fprintf(stderr, "open device-write fault file: %d\n", error); return EIO; }
  kernel_disk->fail_writes = 1;
  injected_write_result = whu_lwext4_write_at(reserved_probe, 0,
                                               "block-write", 11);
  if (kernel_disk->fail_writes ||
      injected_write_result > 11 ||
      (injected_write_result < 0 && injected_write_result != -5)) {
    fprintf(stderr, "device write fault not reached/mapped: result=%lld\n",
            (long long)injected_write_result);
    return EIO;
  }
  injected_error_observed = injected_write_result != 11;
  injected_sync_error = whu_lwext4_volume_sync(volume);
  if (injected_sync_error == -5) injected_error_observed = 1;
  else if (injected_sync_error) {
    fprintf(stderr, "sync after device write fault: %d\n", injected_sync_error);
    return EIO;
  }
  if (!injected_error_observed) {
    fprintf(stderr, "device write failure was not propagated by write or sync\n");
    return EIO;
  }
  error = whu_lwext4_volume_sync(volume);
  if (error) {
    fprintf(stderr, "retry after device write failure: %d\n", error);
    return -error;
  }
  error = whu_lwext4_open_put(reserved_probe);
  reserved_probe = 0;
  if (error) {
    fprintf(stderr, "cleanup device-write fault file: %d\n", error);
    return EIO;
  }
  if (injected_write_result == 11) {
    error = whu_lwext4_open(volume, "/whu/device-write-fault", O_RDONLY,
                            &reserved_probe);
    if (error || whu_lwext4_read_at(reserved_probe, 0, contents, 11) != 11 ||
        memcmp(contents, "block-write", 11) != 0) {
      fprintf(stderr, "readback after recovered block write: %d\n", error);
      return EIO;
    }
    error = whu_lwext4_open_put(reserved_probe);
    reserved_probe = 0;
    if (error) return EIO;
  }
  if (whu_lwext4_unlink(volume, "/whu/device-write-fault") != 0) {
    fprintf(stderr, "unlink device-write fault file\n");
    return EIO;
  }
  kernel_disk->fail_next_flush = 1;
  if (whu_lwext4_volume_sync(volume) != -5)
    return EIO;
  error = whu_lwext4_volume_sync(volume);
  if (error) return -error;
  error = buffered_tail_test(volume);
  if (error) return error;
  error = sparse_extent_test(volume);
  if (error) return error;
  error = path_only_removed_directory_test(volume);
  if (error) return error;
  error = filesystem_enospc_test(volume);
  if (error) return error;
  if (volume->open_handles || volume->live_objects) return 16;
  return 0;
}

static int object_capacity_test(struct whu_lwext4_volume *volume)
{
  struct whu_lwext4_object *objects[WHU_LWEXT4_OBJECT_LIMIT];
  struct whu_lwext4_object *duplicate = 0, *overflow = 0;
  int error;
  if (whu_lwext4_object_get(volume, UINT32_MAX, &objects[0]) != 0 ||
      whu_lwext4_object_get(volume, UINT32_MAX, &duplicate) != 0 ||
      !whu_lwext4_object_same(objects[0], duplicate))
    return EIO;
  for (unsigned i = 1; i < WHU_LWEXT4_OBJECT_LIMIT; i++) {
    error = whu_lwext4_object_get(volume, UINT32_MAX - i, &objects[i]);
    if (error) {
      for (unsigned j = 0; j < i; j++) (void)whu_lwext4_object_put(objects[j]);
      (void)whu_lwext4_object_put(objects[0]);
      return EIO;
    }
  }
  if (whu_lwext4_object_get(volume, 1, &overflow) != -24) {
    for (unsigned i = 0; i < WHU_LWEXT4_OBJECT_LIMIT; i++)
      (void)whu_lwext4_object_put(objects[i]);
    (void)whu_lwext4_object_put(duplicate);
    if (overflow) (void)whu_lwext4_object_put(overflow);
    return EIO;
  }
  for (unsigned i = 0; i < WHU_LWEXT4_OBJECT_LIMIT; i++)
    if (whu_lwext4_object_put(objects[i]) != 0) return EIO;
  if (whu_lwext4_object_put(duplicate) != 0 || volume->live_objects != 0)
    return EIO;

  for (unsigned i = 0; i < WHU_LWEXT4_OBJECT_LIMIT; i++) {
    char path[48], orphan[64];
    uint32_t inode, mode;
    struct whu_lwext4_object *object = 0;
    if (snprintf(path, sizeof(path), "/whu/reap-batch-%03u", i) < 0 ||
        snprintf(orphan, sizeof(orphan), "/whu/.whu-orphan-batch-%03u", i) < 0)
      return EIO;
    error = whu_lwext4_create_file(volume, path, 0600);
    if (!error) error = whu_lwext4_lookup(volume, path, &inode, &mode);
    if (!error) error = whu_lwext4_object_get(volume, inode, &object);
    if (error) {
      if (object) (void)whu_lwext4_object_put(object);
      (void)whu_lwext4_unlink(volume, path);
      (void)whu_lwext4_object_reap(volume);
      return EIO;
    }
    if (ext4_frename(path, orphan) != EOK ||
        whu_lwext4_object_set_orphan(object, orphan) != 0) {
      (void)whu_lwext4_object_put(object);
      (void)ext4_frename(orphan, path);
      (void)whu_lwext4_unlink(volume, path);
      (void)whu_lwext4_object_reap(volume);
      return EIO;
    }
  }
  if (volume->live_objects != WHU_LWEXT4_OBJECT_LIMIT ||
      whu_lwext4_object_reap(volume) != 0 || volume->live_objects != 0 ||
      raw_internal_entries_exist("/whu/"))
    return EIO;
  return 0;
}

static int verify_after_remount(struct whu_lwext4_volume *volume)
{
  unsigned char buffer[9];
  ext4_file backend_file;
  struct whu_lwext4_stat file_stat;
  uint32_t lookup_inode, lookup_mode;
  size_t received = 0;
  const char *backend_paths[] = { "/whu/backend-survivor" };
  int error = verify_pattern("/whu/file-4m", FILE_4M, 17);
  if (error) return error;
  error = verify_pattern("/whu/hardlink-4m", FILE_4M, 17);
  if (error) return error;
  error = verify_pattern("/whu/file-a", FILE_8000K, 29);
  if (error) return error;
  error = verify_pattern("/whu/renamed-b", FILE_8000K, 71);
  if (error) return error;
  if (whu_lwext4_stat_path(volume, "/whu/file-4m", &file_stat) != 0 ||
      file_stat.size != FILE_4M || (file_stat.mode & 07777U) != 0640 ||
      file_stat.uid != 1001 || file_stat.gid != 1002 ||
      file_stat.atime != ((1ULL << 32) | 1700000001ULL) ||
      file_stat.mtime != ((2ULL << 32) | 1700000002ULL) ||
      file_stat.ctime != ((3ULL << 32) | 1700000003ULL) ||
      file_stat.atime_nsec != 123456789U ||
      file_stat.mtime_nsec != 987654321U || file_stat.ctime_nsec != 42U ||
      file_stat.nlink != 2 ||
      file_stat.blocks < FILE_4M / 512 ||
      (file_stat.valid & 0x3ffU) != 0x3ffU)
    return EIO;
  for (unsigned i = 0; i < sizeof(backend_paths) / sizeof(backend_paths[0]); i++) {
    received = 0;
    error = ext4_fopen2(&backend_file, backend_paths[i], O_RDONLY);
    if (error) return error;
    error = ext4_fread(&backend_file, buffer, sizeof(buffer), &received);
    if (!error && (received != sizeof(buffer) || buffer[0] != 'Q' ||
        memcmp(buffer + 1, "\0\0\0\0\0\0\0\0", sizeof(buffer) - 1))) error = EIO;
    if (ext4_fclose(&backend_file) && !error) error = EIO;
    if (error) return error;
  }
  if (ext4_fopen2(&backend_file, "/whu/backend-renamed", O_RDONLY) != ENOENT ||
      ext4_fopen2(&backend_file, "/whu/backend-hardlink", O_RDONLY) != ENOENT)
    return EIO;
  if (whu_lwext4_lookup(volume, "/whu/created", &lookup_inode,
                        &lookup_mode) != 0 || !lookup_inode ||
      (lookup_mode & 07777U) != 0600)
    return EIO;
  return check_directory_entry("/whu/", "created");
}

static int verify_time_extra_fixture(struct whu_lwext4_volume *volume)
{
  struct whu_lwext4_stat stat;
  int error = whu_lwext4_stat_path(volume, "/whu/file-4m", &stat);
  if (error) return error;
  if (stat.atime != ((2ULL << 32) | 1700000001ULL) ||
      stat.atime_nsec != 123456789U ||
      stat.mtime != ((1ULL << 32) | 1700000002ULL) ||
      stat.mtime_nsec != 987654321U ||
      stat.ctime != ((3ULL << 32) | 1700000003ULL) ||
      stat.ctime_nsec != 42U) {
    fprintf(stderr, "timestamp fixture: atime=%llu.%09u mtime=%llu.%09u "
            "ctime=%llu.%09u\n",
            (unsigned long long)stat.atime, stat.atime_nsec,
            (unsigned long long)stat.mtime, stat.mtime_nsec,
            (unsigned long long)stat.ctime, stat.ctime_nsec);
    return EIO;
  }
  return 0;
}

static int verify_time_extra_reject(struct whu_lwext4_volume *volume)
{
  struct whu_lwext4_stat before, after;
  int error = whu_lwext4_stat_path(volume, "/whu/file-4m", &before);
  if (error) return error;
  error = whu_lwext4_set_times(volume, "/whu/file-4m", 10, 1,
                               20, 2, 30, 3);
  if (error != -95) return EIO;
  error = whu_lwext4_stat_path(volume, "/whu/file-4m", &after);
  if (error) return error;
  if (before.atime != after.atime || before.atime_nsec != after.atime_nsec ||
      before.mtime != after.mtime || before.mtime_nsec != after.mtime_nsec ||
      before.ctime != after.ctime || before.ctime_nsec != after.ctime_nsec)
    return EIO;
  return 0;
}

static int short_read_and_object_key(struct whu_lwext4_volume *volume)
{
  struct whu_lwext4_open *file = 0;
  struct whu_lwext4_object *object = 0;
  struct whu_lwext4_object_key key;
  struct whu_lwext4_stat file_stat;
  unsigned char buffer[8];
  int64_t count;
  if (whu_lwext4_create_file(volume, "/whu/short-io", 0600) != 0)
    return EIO;
  if (whu_lwext4_open(volume, "/whu/short-io", O_RDWR, &file) != 0)
    return EIO;
  count = whu_lwext4_write_at(file, 0, "abcd", 4);
  memset(buffer, 0x5a, sizeof(buffer));
  if (count == 4)
    count = whu_lwext4_read_at(file, 2, buffer, sizeof(buffer));
  if (count != 2 || memcmp(buffer, "cd", 2) != 0 || buffer[2] != 0x5a) {
    fprintf(stderr, "short read returned %lld\n", (long long)count);
    (void)whu_lwext4_open_put(file);
    return EIO;
  }
  if (whu_lwext4_read_at(file, 4, buffer, sizeof(buffer)) != 0) {
    fprintf(stderr, "read at EOF was not a zero-length result\n");
    (void)whu_lwext4_open_put(file);
    return EIO;
  }
  if (whu_lwext4_stat_open(file, &file_stat) != 0 ||
      file_stat.inode == 0 || file_stat.inode > UINT32_MAX ||
      whu_lwext4_object_get(volume, (uint32_t)file_stat.inode, &object) != 0) {
    (void)whu_lwext4_open_put(file);
    return EIO;
  }
  if (whu_lwext4_object_key(object, &key) != 0 ||
      key.inode != file_stat.inode ||
      key.mount_generation != volume->generation ||
      key.mount_generation == 0) {
    fprintf(stderr, "object key generation=%llu inode=%u\n",
            (unsigned long long)key.mount_generation, key.inode);
    (void)whu_lwext4_object_put(object);
    (void)whu_lwext4_open_put(file);
    return EIO;
  }
  if (whu_lwext4_object_put(object) != 0 ||
      whu_lwext4_open_put(file) != 0 ||
      whu_lwext4_unlink(volume, "/whu/short-io") != 0)
    return EIO;
  return 0;
}

/* Imitate a process that died after committing a hidden keep-alive name.
 * The public API refuses these names, so the setup uses the upstream rename
 * calls directly. The next mount must delete both the file and the directory. */
static int recover_stale_orphans(struct whu_lwext4_volume *volume)
{
  uint32_t inode, mode;
  int error;
  if (whu_lwext4_create_file(volume, "/whu/kept", 0600) != 0 ||
      whu_lwext4_create_file(volume, "/whu/stale-file", 0600) != 0 ||
      whu_lwext4_mkdir(volume, "/whu/stale-dir") != 0)
    return EIO;
  if (ext4_frename("/whu/stale-file", "/whu/.whu-orphan-stale-file") != EOK ||
      ext4_dir_mv("/whu/stale-dir", "/whu/.whu-orphan-stale-dir") != EOK)
    return EIO;
  if (!raw_internal_entries_exist("/whu/") ||
      whu_lwext4_volume_sync(volume) != 0 ||
      whu_lwext4_volume_unmount(volume) != 0)
    return EIO;
  error = whu_lwext4_volume_mount_disk(volume, 7, "hostdisk", "/whu/");
  if (error) return error;
  if (raw_internal_entries_exist("/whu/") ||
      whu_lwext4_lookup(volume, "/whu/kept", &inode, &mode) != 0 ||
      whu_lwext4_lookup(volume, "/whu/stale-file", &inode, &mode) != -2 ||
      whu_lwext4_lookup(volume, "/whu/stale-dir", &inode, &mode) != -2 ||
      whu_lwext4_unlink(volume, "/whu/kept") != 0)
    return EIO;
  return 0;
}

static void verify_resuming_write_lease(struct whu_lwext4_volume *volume,
                                        struct disk_context *disk)
{
  check(whu_lwext4_volume_remount_readonly(volume) == 0, "suspend writable lease");
  check(whu_lwext4_create_file(volume, "/whu/ro-check", 0600) == -30,
        "suspended lease rejects new files");
  disk->fail_writes = 1;
  check(whu_lwext4_volume_restore_writable(volume) == -EIO,
        "report dirty superblock write failure");
  check(whu_lwext4_create_file(volume, "/whu/ro-check", 0600) == -30,
        "failed write lease restore keeps filesystem read only");
  check(whu_lwext4_volume_sync(volume) == -EIO, "sync reports the deferred write error");
  check(whu_lwext4_volume_restore_writable(volume) == 0, "retry writable lease");
  check(whu_lwext4_create_file(volume, "/whu/ro-check", 0600) == 0,
        "restored lease allows new files");
  check(whu_lwext4_unlink(volume, "/whu/ro-check") == 0, "remove lease check file");
}

int main(int argc, char **argv)
{
  const struct whu_lwext4_sleep_lock_ops lock_ops = {
    .lock = mount_lock_cb, .unlock = mount_unlock_cb
  };
  struct whu_lwext4_volume volume = {0};
  struct whu_lwext4_open *busy_open = 0;
  struct disk_context disk;
  struct stat st;
  int check_time_fixture = 0;
  int check_time_reject = 0;
  const char *image_path;
  int error;
  if (argc == 2) {
    image_path = argv[1];
  } else if (argc == 3 && strcmp(argv[1], "--check-time-fixture") == 0) {
    check_time_fixture = 1;
    image_path = argv[2];
  } else if (argc == 3 && strcmp(argv[1], "--check-time-reject") == 0) {
    check_time_reject = 1;
    image_path = argv[2];
  } else {
    fprintf(stderr, "usage: %s [--check-time-fixture|--check-time-reject] private-image\n", argv[0]);
    return 2;
  }
  (void)pthread_once(&mount_mutex_once, init_mount_mutex);
  disk.fd = open(image_path, O_RDWR);
  if (disk.fd < 0 || fstat(disk.fd, &st) != 0) return 2;
  disk.bytes = (uint64_t)st.st_size;
  disk.fail_writes = 0;
  disk.fail_next_flush = 0;
  disk.writes = 0;
  disk.flushes = 0;
  kernel_disk = &disk;
  if (whu_lwext4_allocator_init() != 0 ||
      whu_lwext4_registry_init(&lock_ops, &mount_mutex) != 0) return 2;
  check(timestamp_decode_test() == 0,
        "ext4 timestamp epoch and nanosecond decoding");

  error = whu_lwext4_volume_mount_disk(&volume, 7, "hostdisk", "/whu/");
  if (error) fprintf(stderr, "volume_mount_disk returned %d\n", error);
  check(error == 0, "mount admitted private image");
  if (!error && !check_time_fixture && !check_time_reject) {
    verify_resuming_write_lease(&volume, &disk);
    error = recover_stale_orphans(&volume);
    if (error) fprintf(stderr, "stale orphan recovery returned %d\n", error);
    check(error == 0, "stale orphan names are removed on the next mount");
  }
  if (!error && check_time_reject) {
    check(verify_time_extra_reject(&volume) == 0,
          "set-times rejects inode without extra fields unchanged");
    check(whu_lwext4_volume_unmount(&volume) == 0,
          "timestamp rejection fixture clean unmount");
    if (!failures) puts("PASS set-times returns ENOTSUP unchanged without inode extra fields");
    close(disk.fd);
    return failures ? 1 : 0;
  }
  if (!error && check_time_fixture) {
    check(verify_time_extra_fixture(&volume) == 0,
          "stat decodes persisted ext4 epoch and nanoseconds");
    check(whu_lwext4_volume_unmount(&volume) == 0,
          "timestamp fixture clean unmount");
    if (!failures) puts("PASS persisted timestamp epoch and nanoseconds");
    close(disk.fd);
    return failures ? 1 : 0;
  }
  if (!error) {
    check(owner_and_mode_test(&volume) == 0,
          "inode chown/chmod, full IDs, set-ID, ctime, orphan and directory identity");
    error = workload(&volume);
    if (error) fprintf(stderr, "workload returned %d\n", error);
    check(error == 0, "create write rename link symlink readdir sync");
    if (!error) {
        check(object_capacity_test(&volume) == 0,
              "object identity, 128 slot capacity, and iterative orphan reaping");
      check(whu_lwext4_open(&volume, "/whu/backend-survivor", O_RDONLY,
                            &busy_open) == 0,
            "open handle acquired before busy-unmount check");
      if (busy_open) {
        check(whu_lwext4_volume_unmount(&volume) == -16,
              "volume unmount refuses live open handle");
        check(whu_lwext4_open_put(busy_open) == 0,
              "live open handle released");
      }
      check(whu_lwext4_volume_sync(&volume) == 0,
            "flush dirty blocks before unmount fault check");
      disk.fail_writes = 3;
      check(whu_lwext4_volume_unmount(&volume) == -EIO &&
                volume.state == WHU_LWEXT4_VOLUME_UNMOUNTING,
            "failed unmount keeps the volume closed to file operations");
      check(whu_lwext4_volume_sync(&volume) == -EINVAL,
            "data sync rejects a volume during unmount");
      check(whu_lwext4_volume_unmount(&volume) == -EIO &&
                volume.state == WHU_LWEXT4_VOLUME_UNMOUNTING,
            "pending write failure leaves unmount retryable");
      fail_next_unregister = 1;
      error = whu_lwext4_volume_unmount(&volume);
      check(error == -EIO &&
                volume.state == WHU_LWEXT4_VOLUME_UNREGISTER_FAILED,
            "unregister failure remains retryable after filesystem unmount");
      check(whu_lwext4_volume_unmount(&volume) == 0 &&
                volume.state == WHU_LWEXT4_VOLUME_EMPTY,
            "retry unregister releases the volume registration");
      check(whu_lwext4_volume_mount_disk(&volume, 7, "hostdisk", "/whu/") == 0,
          "remount same image");
      check(verify_after_remount(&volume) == 0,
            "verify contents after close and remount");
      check(whu_lwext4_volume_unmount(&volume) == 0,
            "second clean unmount");
    } else {
      (void)whu_lwext4_volume_unmount(&volume);
    }
  }
  check(disk.flushes >= 4, "device flush called before and after unmounts");
  close(disk.fd);
  if (failures) return 1;
  puts("PASS lwext4 private image: namespace, stat/statfs, file I/O, object lifetime, exec deny-write, mapping ranges, sync, remount");
  return 0;
}

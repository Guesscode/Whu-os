#ifndef WHU_LWEXT4_FILEOPS_H
#define WHU_LWEXT4_FILEOPS_H

#include <stddef.h>
#include <stdint.h>
#include "volume.h"
#include "namespace.h"

#define WHU_LWEXT4_MAX_IO (256U * 1024U)

struct whu_lwext4_open;
struct whu_lwext4_object;
struct whu_lwext4_object *whu_lwext4_open_object(
    const struct whu_lwext4_open *open_file);

/* flags are lwext4 O_* flags. Buffers are kernel memory, never user pointers. */
int whu_lwext4_open(struct whu_lwext4_volume *volume, const char *path,
                    int flags, struct whu_lwext4_open **out);
/* Only after ENOENT with the same mount gate held through creation.
 * Existing writable files must reserve their object before truncation. */
int whu_lwext4_create_missing(struct whu_lwext4_volume *volume, const char *path,
                             int flags, struct whu_lwext4_open **out);
/* Under an outer volume lock, the caller supplies the current stat and
 * an exact-name cache entry. Clear the mount hint at every invalidation
 * or replacement, including detach and remount. Read-only handles only. */
int whu_lwext4_open_read_cached(struct whu_lwext4_volume *volume, const char *path,
                                const struct whu_lwext4_stat *stat,
                                struct ext4_mountpoint **mount_hint,
                                struct whu_lwext4_open **out);
int whu_lwext4_open_get(struct whu_lwext4_open *open_file);
int whu_lwext4_open_put(struct whu_lwext4_open *open_file);
int whu_lwext4_open_path(struct whu_lwext4_volume *volume, const char *path,
                         struct whu_lwext4_open **out);
int whu_lwext4_open_same_object(const struct whu_lwext4_open *a,
                                const struct whu_lwext4_open *b);
/* Pin the inode page source independently of the descriptor's lifetime. */
int whu_lwext4_mapping_pin(struct whu_lwext4_open *open_file,
                           uint64_t offset, uint64_t length,
                           int shared_writable);
int64_t whu_lwext4_read_at(struct whu_lwext4_open *open_file, uint64_t offset,
                           void *kernel_buffer, size_t length);
/* Query inode metadata through the open identity, including after unlink. */
int whu_lwext4_stat_open(struct whu_lwext4_open *open_file,
                         struct whu_lwext4_stat *stat);
/* Load one file-backed page; returns -ENXIO when the page starts at/after EOF. */
int whu_lwext4_mapping_page_read(struct whu_lwext4_object *object,
                                 uint64_t offset, void *kernel_buffer,
                                 size_t page_size, size_t *valid_bytes);
/* Write a dirty shared page, bounded to the current EOF and pinned shared range. */
int64_t whu_lwext4_mapping_page_writeback(
    struct whu_lwext4_object *object, uint64_t offset,
    const void *kernel_buffer, size_t page_size);
int64_t whu_lwext4_write_at(struct whu_lwext4_open *open_file, uint64_t offset,
                            const void *kernel_buffer, size_t length);
/* Caller owns the volume gate through cache invalidation and publication. */
int64_t whu_lwext4_write_at_locked(struct whu_lwext4_volume *held,
                                   struct whu_lwext4_open *open_file, uint64_t offset,
                                   const void *kernel_buffer, size_t length);
int64_t whu_lwext4_append(struct whu_lwext4_open *open_file,
                          const void *kernel_buffer, size_t length,
                          uint64_t *start_offset);
int whu_lwext4_truncate(struct whu_lwext4_open *open_file, uint64_t size);
int whu_lwext4_data_offset(struct whu_lwext4_open *, uint64_t, int, uint64_t *);
int whu_lwext4_fallocate(struct whu_lwext4_open *open_file, uint64_t offset,
                         uint64_t length, int keep_size);
int whu_lwext4_sync_open(struct whu_lwext4_open *open_file, int data_only);

#endif

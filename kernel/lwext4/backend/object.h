#ifndef WHU_LWEXT4_OBJECT_H
#define WHU_LWEXT4_OBJECT_H

#include <stdint.h>
#include "../../param.h"
#include "volume.h"

/* File descriptions plus detached inode pins and namespace lookups. */
#define WHU_LWEXT4_OBJECT_LIMIT (NFILE + NOFILE)
#define WHU_LWEXT4_MAPPING_LIMIT 16U
#define WHU_LWEXT4_ORPHAN_PATH_MAX 160U
#define WHU_LWEXT4_ORPHAN_RESTORE_PATH_MAX 1024U
#define WHU_LWEXT4_ORPHAN_PREFIX ".whu-orphan-"

struct whu_lwext4_object;

/* Identity for a SHARED futex key. Pair it with the byte offset. generation
 * changes on every successful mount and is never zero, so an unmounted
 * volume or a reused inode cannot collide with a key whose object is still
 * pinned. The caller must hold an object reference for the whole wait. */
struct whu_lwext4_object_key {
  uint64_t mount_generation;
  uint32_t inode;
};

/* The volume sleep lock protects this fixed-capacity identity table. */
int whu_lwext4_object_key(const struct whu_lwext4_object *object,
                          struct whu_lwext4_object_key *key);
/* Drop directory entries left by a crashed open-unlink or rename. Names are
 * only in memory for the restore path, so this deletes the hidden entries;
 * it does not put the old public name back. Call after the volume is mounted
 * and before returning it to callers. Returns a lwext4 errno. */
int whu_lwext4_orphan_recover(struct whu_lwext4_volume *volume);

/* The volume sleep lock protects this fixed-capacity identity table. */
int whu_lwext4_object_get(struct whu_lwext4_volume *volume, uint32_t inode,
                          struct whu_lwext4_object **out);
int whu_lwext4_object_put(struct whu_lwext4_object *object);
int whu_lwext4_object_open_attach(struct whu_lwext4_object *object);
int whu_lwext4_object_open_detach(struct whu_lwext4_object *object);
int whu_lwext4_object_open_attach_mode(struct whu_lwext4_object *object,
                                      int writable);
int whu_lwext4_object_open_detach_mode(struct whu_lwext4_object *object,
                                       int writable);
int whu_lwext4_object_exec_pin(struct whu_lwext4_object *object);
int whu_lwext4_object_exec_unpin(struct whu_lwext4_object *object);
int whu_lwext4_object_mapping_pin(struct whu_lwext4_object *object,
                                  uint64_t offset, uint64_t length,
                                  int shared_writable);
int whu_lwext4_object_mapping_set_source(
    struct whu_lwext4_object *object, const ext4_file *source);
int whu_lwext4_object_mapping_get_source(
    struct whu_lwext4_object *object, ext4_file *source,
    struct whu_lwext4_volume **volume);
int whu_lwext4_object_mapping_unpin(struct whu_lwext4_object *object,
                                    uint64_t offset, uint64_t length,
                                    int shared_writable);
int whu_lwext4_object_mapping_check(struct whu_lwext4_object *object,
                                    uint64_t offset, uint64_t length,
                                    int require_shared_writable);
int whu_lwext4_object_truncate_check(struct whu_lwext4_object *object,
                                     uint64_t new_size);
int whu_lwext4_object_open_count(struct whu_lwext4_object *object);
int whu_lwext4_object_has_other_refs(struct whu_lwext4_object *object);
int whu_lwext4_object_set_orphan(struct whu_lwext4_object *object,
                                 const char *path);
int whu_lwext4_object_set_removed_directory(struct whu_lwext4_object *object,
                                           const char *path);
/* The caller holds a reference and the volume lock. */
int whu_lwext4_object_removed_directory(const struct whu_lwext4_object *object);
int whu_lwext4_object_set_orphan_restore(struct whu_lwext4_object *object,
                                         const char *path);
int whu_lwext4_object_clear_orphan(struct whu_lwext4_object *object);
int whu_lwext4_object_get_orphan(struct whu_lwext4_object *object,
                                 char *buffer, unsigned capacity);
int whu_lwext4_object_reap(struct whu_lwext4_volume *volume);
int whu_lwext4_object_prepare_readonly(struct whu_lwext4_volume *volume);
int whu_lwext4_path_is_internal(const char *path);
uint32_t whu_lwext4_object_inode(const struct whu_lwext4_object *object);
uint64_t whu_lwext4_object_generation(
    const struct whu_lwext4_object *object);
int whu_lwext4_object_same(const struct whu_lwext4_object *a,
                           const struct whu_lwext4_object *b);

#endif

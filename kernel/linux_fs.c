#include "types.h"
#include "param.h"
#include "arch.h"
#include "spinlock.h"
#include "proc.h"
#include "defs.h"
#include "fs.h"
#include "ext4_ro.h"
#include "virtio_ro.h"

// Normalise a Linux path into a bounded absolute path in the virtual namespace.
// Symbolic links are not yet supported by the ext4 reader.
int
linux_abspath_from(const char *cwd, const char *path, char *out)
{
  if (!path || !*path) return -2;
  int n = 0;
  if (*path != '/') {
    n = strlen(cwd);
    if (n >= MAXPATH) return -36;
    memmove(out, cwd, n);
  }
  if (!n) out[n++] = '/';
  while (*path) {
    while (*path == '/') path++;
    if (!*path) break;
    const char *part = path;
    int len = 0;
    while (*path && *path != '/') { path++; len++; }
    if (len == 1 && part[0] == '.') continue;
    if (len == 2 && part[0] == '.' && part[1] == '.') {
      if (n > 1) {
        while (n > 1 && out[n-1] != '/') n--;
        if (n > 1) n--;
      }
      continue;
    }
    if (n + (n > 1) + len >= MAXPATH) return -36;
    if (n > 1) out[n++] = '/';
    memmove(out + n, part, len);
    n += len;
  }
  out[n] = 0;
  return 0;
}

int
linux_abspath(const char *path, char *out)
{
  return linux_abspath_from(myproc()->linux_cwd, path, out);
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
  if (!virtio_ro_available()) return EXT4_RO_IO;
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

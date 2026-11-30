#include "ext4_ro.h"

#if __STDC_HOSTED__
#include <string.h>
#else
#include "types.h"
#include "arch.h"
#include "defs.h"
#endif

#define BLOCK_SIZE 4096U
#define EXTENTS_FLAG 0x80000U
#define INODE_TYPE_MASK 0xf000U
#define INODE_DIRECTORY 0x4000U
#define INODE_REGULAR 0x8000U
#define INODE_SYMLINK 0xa000U
// Compression, encryption, EA inode and inline-data representations.
#define UNSUPPORTED_INODE_FLAGS (0x4U | 0x800U | 0x200000U | 0x10000000U)

static unsigned int
u16(const unsigned char *p)
{
  return (unsigned int)p[0] | ((unsigned int)p[1] << 8);
}

static unsigned int
u32(const unsigned char *p)
{
  return (unsigned int)p[0] | ((unsigned int)p[1] << 8) |
         ((unsigned int)p[2] << 16) | ((unsigned int)p[3] << 24);
}

static unsigned int
crc_number(unsigned int crc, unsigned int value)
{
  unsigned char bytes[4];
  for (unsigned int i = 0; i < 4; i++)
    bytes[i] = value >> (8 * i);
  return ext4_ro_crc32c(crc, bytes, sizeof(bytes));
}

static int
read_bytes(const struct ext4_ro_volume *v, unsigned long long off,
           void *buf, unsigned int size)
{
  if (v->geometry.blocks > v->capacity / BLOCK_SIZE)
    return EXT4_RO_FORMAT;
  unsigned long long fs_size = v->geometry.blocks * BLOCK_SIZE;
  if (off > fs_size || size > fs_size - off)
    return EXT4_RO_FORMAT;
  return v->read(v->ctx, off, buf, size) ? EXT4_RO_IO : 0;
}

static int
read_block(const struct ext4_ro_volume *v, unsigned long long block, void *buf)
{
  if (block >= v->geometry.blocks || block > v->capacity / BLOCK_SIZE)
    return EXT4_RO_FORMAT;
  return read_bytes(v, block * BLOCK_SIZE, buf, BLOCK_SIZE);
}

static int
read_inode(const struct ext4_ro_volume *v, unsigned int number,
           struct ext4_ro_inode *out)
{
  const struct ext4_ro_geometry *g = &v->geometry;
  unsigned char desc[64], raw[128];
  unsigned long long group, index, table, off, table_bytes;
  unsigned int desc_read = g->descriptor_size;
  int rc;

  if (!number || number > g->inodes)
    return EXT4_RO_FORMAT;
  if (desc_read > sizeof(desc))
    return EXT4_RO_UNSUPPORTED;
  group = (number - 1) / g->inodes_per_group;
  index = (number - 1) % g->inodes_per_group;
  if (group > (v->capacity - BLOCK_SIZE) / g->descriptor_size)
    return EXT4_RO_FORMAT;
  off = BLOCK_SIZE + group * g->descriptor_size;
  if ((rc = read_bytes(v, off, desc, desc_read)) != 0)
    return rc;
  // 校验完整组描述符后才能使用 inode table 块号。
  unsigned int expected = u16(desc + 30);
  desc[30] = desc[31] = 0;
  unsigned int crc = ext4_ro_crc32c(0xffffffffU, g->uuid, sizeof(g->uuid));
  crc = crc_number(crc, (unsigned int)group);
  crc = ext4_ro_crc32c(crc, desc, desc_read);
  if ((crc & 0xffffU) != expected)
    return EXT4_RO_CHECKSUM;
  table = u32(desc + 8);
  if (g->incompat & 0x80U)
    table |= (unsigned long long)u32(desc + 40) << 32;
  if (!table || table >= g->blocks)
    return EXT4_RO_FORMAT;
  table_bytes = (unsigned long long)g->inodes_per_group * g->inode_size;
  if (table_bytes > (g->blocks - table) * BLOCK_SIZE)
    return EXT4_RO_FORMAT;
  off = table * BLOCK_SIZE + index * g->inode_size;
  if ((rc = read_bytes(v, off, raw, sizeof(raw))) != 0)
    return rc;
  out->mode = u16(raw);
  out->number = number;
  out->links = u16(raw + 26);
  out->uid = u16(raw + 2) | (u16(raw + 120) << 16);
  out->gid = u16(raw + 24) | (u16(raw + 122) << 16);
  out->atime = u32(raw + 8);
  out->ctime = u32(raw + 12);
  out->mtime = u32(raw + 16);
  out->flags = u32(raw + 32);
  out->size = u32(raw + 4) | ((unsigned long long)u32(raw + 108) << 32);
  out->blocks = u32(raw + 28) | ((unsigned long long)u16(raw + 116) << 32);
  // 加密、压缩、inline data 等不能按普通 extent 文件解释。
  if (out->flags & UNSUPPORTED_INODE_FLAGS)
    return EXT4_RO_UNSUPPORTED;
  int symlink = (out->mode & INODE_TYPE_MASK) == INODE_SYMLINK;
  // External xattr blocks change the interpretation of i_blocks for fast
  // symlinks. This reader supports only links without that representation.
  if (symlink && (u32(raw + 104) || u16(raw + 118)))
    return EXT4_RO_UNSUPPORTED;
  if (!(out->flags & EXTENTS_FLAG) &&
      (!symlink || out->size > sizeof(out->extent_root) || out->blocks))
    return EXT4_RO_UNSUPPORTED;
  for (unsigned int i = 0; i < sizeof(out->extent_root); i++)
    out->extent_root[i] = raw[40 + i];
  return 0;
}

// 查找逻辑块对应的物理块；物理块 0 表示稀疏或尚未写入的零块。
static int
map_extent(const struct ext4_ro_volume *v, const struct ext4_ro_inode *inode,
           unsigned int logical, unsigned char *scratch, unsigned long long *physical)
{
  const unsigned char *node = inode->extent_root;
  unsigned int bytes = sizeof(inode->extent_root), expected_depth = 0xffff;
  for (unsigned int level = 0; level < 6; level++) {
    unsigned int entries, maximum, depth;
    if (u16(node) != 0xf30a)
      return EXT4_RO_FORMAT;
    entries = u16(node + 2);
    maximum = u16(node + 4);
    depth = u16(node + 6);
    if (depth > 5 || entries > maximum ||
        maximum > (bytes - 12) / 12 ||
        (expected_depth != 0xffff && depth != expected_depth))
      return EXT4_RO_FORMAT;
    if (!entries) {
      if (depth) return EXT4_RO_FORMAT;
      *physical = 0;
      return 0;
    }
    unsigned int previous = 0;
    int candidate = -1;
    for (unsigned int i = 0; i < entries; i++) {
      unsigned int key = u32(node + 12 + i * 12);
      if (i && key <= previous)
        return EXT4_RO_FORMAT;
      previous = key;
      if (key <= logical)
        candidate = (int)i;
    }
    if (candidate < 0) {
      *physical = 0;
      return 0;
    }
    const unsigned char *entry = node + 12 + (unsigned int)candidate * 12;
    if (!depth) {
      unsigned int start = u32(entry), length = u16(entry + 4);
      int unwritten = length > 32768;
      if (unwritten) length -= 32768;
      unsigned long long block = u32(entry + 8) |
                                 ((unsigned long long)u16(entry + 6) << 32);
      if (!length)
        return EXT4_RO_FORMAT;
      if ((unsigned long long)start + length > 0x100000000ULL ||
          !block || block >= v->geometry.blocks || length > v->geometry.blocks - block)
        return EXT4_RO_FORMAT;
      if ((unsigned long long)logical >= (unsigned long long)start + length || unwritten)
        *physical = 0;
      else
        *physical = block + (logical - start);
      return 0;
    }
    unsigned long long child = u32(entry + 4) |
                               ((unsigned long long)u16(entry + 8) << 32);
    if (!child)
      return EXT4_RO_FORMAT;
    int rc = read_block(v, child, scratch);
    if (rc)
      return rc;
    node = scratch;
    bytes = BLOCK_SIZE;
    expected_depth = depth - 1;
  }
  return EXT4_RO_FORMAT;
}

static int
lookup(const struct ext4_ro_volume *v, const struct ext4_ro_inode *dir,
       const char *name, unsigned int name_len, unsigned char *scratch,
       unsigned int *found)
{
  if ((dir->mode & INODE_TYPE_MASK) != INODE_DIRECTORY)
    return EXT4_RO_NOT_DIR;
  for (unsigned long long pos = 0; pos < dir->size; pos += BLOCK_SIZE) {
    unsigned long long physical, lblock = pos / BLOCK_SIZE;
    if (lblock > 0xffffffffULL)
      return EXT4_RO_UNSUPPORTED;
    int rc = map_extent(v, dir, (unsigned int)lblock, scratch, &physical);
    if (rc) return rc;
    if (!physical) return EXT4_RO_FORMAT; // directories cannot contain holes
    if ((rc = read_block(v, physical, scratch)) != 0) return rc;
    unsigned int limit = dir->size - pos < BLOCK_SIZE ? (unsigned int)(dir->size - pos) : BLOCK_SIZE;
    for (unsigned int at = 0; at < limit;) {
      if (limit - at < 8)
        return EXT4_RO_FORMAT;
      unsigned int number = u32(scratch + at), rec = u16(scratch + at + 4);
      unsigned int n = scratch[at + 6];
      if (rec < 8 || (rec & 3) || rec > limit - at || n > rec - 8 ||
          number > v->geometry.inodes)
        return EXT4_RO_FORMAT;
      if (number && n == name_len) {
        unsigned int i;
        for (i = 0; i < n && scratch[at + 8 + i] == (unsigned char)name[i]; i++)
          ;
        if (i == n) {
          *found = number;
          return 0;
        }
      }
      at += rec;
    }
  }
  return EXT4_RO_NOT_FOUND;
}

int
ext4_ro_open(const struct ext4_ro_volume *v, const char *path,
             void *scratch, struct ext4_ro_inode *inode)
{
  if (!v || !v->read || !path || path[0] != '/' || !scratch || !inode ||
      v->geometry.block_size != BLOCK_SIZE || !v->geometry.inodes_per_group ||
      v->geometry.inode_size < 128 || v->geometry.inode_size > BLOCK_SIZE ||
      v->geometry.descriptor_size < ((v->geometry.incompat & 0x80U) ? 64U : 32U) ||
      v->geometry.descriptor_size > BLOCK_SIZE || v->capacity < BLOCK_SIZE ||
      v->geometry.blocks > v->capacity / BLOCK_SIZE)
    return EXT4_RO_FORMAT;
  // 未校验或未识别的只读兼容特性不能按普通 extent 解释。
  if (!(v->geometry.ro_compat & 0x400U) ||
      (v->geometry.ro_compat & ~0x46bU))
    return EXT4_RO_UNSUPPORTED;
  int rc = read_inode(v, 2, inode);
  if (rc)
    return rc;
  if ((inode->mode & INODE_TYPE_MASK) != INODE_DIRECTORY)
    return EXT4_RO_FORMAT;
  while (*path == '/') path++;
  while (*path) {
    const char *name = path;
    unsigned int n = 0, number;
    while (*path && *path != '/') {
      if (++n > 255)
        return EXT4_RO_FORMAT;
      path++;
    }
    rc = lookup(v, inode, name, n, scratch, &number);
    if (rc)
      return rc;
    rc = read_inode(v, number, inode);
    if (rc)
      return rc;
    // 即使斜杠后没有更多分量，也要求当前 inode 是目录。
    if (*path == '/' && (inode->mode & INODE_TYPE_MASK) != INODE_DIRECTORY)
      return EXT4_RO_NOT_DIR;
    while (*path == '/') path++;
  }
  return 0;
}

int
ext4_ro_readdir(const struct ext4_ro_volume *v, const struct ext4_ro_inode *dir,
                unsigned long long *offset, void *scratch, struct ext4_ro_dirent *out)
{
  if (!v || !dir || !offset || !scratch || !out ||
      (dir->mode & INODE_TYPE_MASK) != INODE_DIRECTORY)
    return EXT4_RO_FORMAT;
  unsigned char *block = scratch;
  while (*offset < dir->size) {
    unsigned long long logical = *offset / BLOCK_SIZE, physical;
    if (logical > 0xffffffffULL) return EXT4_RO_UNSUPPORTED;
    int rc = map_extent(v, dir, (unsigned int)logical, block, &physical);
    if (rc) return rc;
    if (!physical) return EXT4_RO_FORMAT;
    if ((rc = read_block(v, physical, block)) != 0) return rc;
    unsigned int at = *offset % BLOCK_SIZE;
    unsigned int limit = dir->size - logical * BLOCK_SIZE < BLOCK_SIZE ?
      (unsigned int)(dir->size - logical * BLOCK_SIZE) : BLOCK_SIZE;
    if (at > limit || limit - at < 8) return EXT4_RO_FORMAT;
    unsigned int number = u32(block + at), rec = u16(block + at + 4);
    unsigned int len = block[at + 6];
    if (rec < 8 || (rec & 3) || rec > limit - at || len > rec - 8 ||
        number > v->geometry.inodes) return EXT4_RO_FORMAT;
    *offset += rec;
    if (!number) continue;
    out->inode = number;
    out->type = block[at + 7];
    out->name_len = len;
    for (unsigned int i = 0; i < len; i++) out->name[i] = block[at + 8 + i];
    out->name[len] = 0;
    return 0;
  }
  return 1;
}

static int
read_arguments(const struct ext4_ro_volume *v, const struct ext4_ro_inode *inode,
               void *data, unsigned int length, void *scratch, unsigned int *actual)
{
  if (!v || !v->read || !inode || !scratch || !actual || (!data && length) ||
      v->geometry.block_size != BLOCK_SIZE || v->geometry.blocks > v->capacity / BLOCK_SIZE)
    return EXT4_RO_FORMAT;
  *actual = 0;
  if (inode->flags & UNSUPPORTED_INODE_FLAGS)
    return EXT4_RO_UNSUPPORTED;
  return 0;
}

// Shared byte reader for regular files and extent-backed symlink targets.
static int
read_extent_bytes(const struct ext4_ro_volume *v, const struct ext4_ro_inode *inode,
                  unsigned long long offset, void *data, unsigned int length,
                  void *scratch, unsigned int *actual)
{
  if (offset >= inode->size)
    return 0;
  if (length > inode->size - offset)
    length = (unsigned int)(inode->size - offset);
  unsigned char *out = data, *block = scratch;
  while (length) {
    unsigned long long logical = offset / BLOCK_SIZE, physical;
    unsigned int inside = offset % BLOCK_SIZE, n = BLOCK_SIZE - inside;
    if (logical > 0xffffffffULL)
      return EXT4_RO_UNSUPPORTED;
    if (n > length) n = length;
    int rc = map_extent(v, inode, (unsigned int)logical, block, &physical);
    if (rc) return rc;
    if (physical && (rc = read_block(v, physical, block)) != 0) return rc;
    if (physical)
      memmove(out, block + inside, n);
    else
      memset(out, 0, n);
    out += n;
    offset += n;
    length -= n;
    *actual += n;
  }
  return 0;
}

int
ext4_ro_data_block(const struct ext4_ro_volume *v, const struct ext4_ro_inode *inode,
                   unsigned long long offset, void *scratch,
                   unsigned long long *disk_offset)
{
  unsigned int actual;
  int rc = read_arguments(v, inode, 0, 0, scratch, &actual);
  if (rc) return rc;
  if ((inode->mode & INODE_TYPE_MASK) != INODE_REGULAR ||
      !(inode->flags & EXTENTS_FLAG))
    return EXT4_RO_UNSUPPORTED;
  if (offset % BLOCK_SIZE || offset > inode->size ||
      BLOCK_SIZE > inode->size - offset)
    return 1;
  unsigned long long logical = offset / BLOCK_SIZE, physical;
  if (logical > 0xffffffffULL)
    return EXT4_RO_UNSUPPORTED;
  rc = map_extent(v, inode, (unsigned int)logical, scratch, &physical);
  if (rc) return rc;
  if (!physical) return 1;
  *disk_offset = physical * BLOCK_SIZE;
  return 0;
}

int
ext4_ro_pread(const struct ext4_ro_volume *v, const struct ext4_ro_inode *inode,
              unsigned long long offset, void *data, unsigned int length,
              void *scratch, unsigned int *actual)
{
  int rc = read_arguments(v, inode, data, length, scratch, actual);
  if (rc) return rc;
  if ((inode->mode & INODE_TYPE_MASK) != INODE_REGULAR ||
      !(inode->flags & EXTENTS_FLAG))
    return EXT4_RO_UNSUPPORTED;
  return read_extent_bytes(v, inode, offset, data, length, scratch, actual);
}

int
ext4_ro_readlink(const struct ext4_ro_volume *v, const struct ext4_ro_inode *inode,
                 void *data, unsigned int length, void *scratch, unsigned int *actual)
{
  int rc = read_arguments(v, inode, data, length, scratch, actual);
  if (rc) return rc;
  if ((inode->mode & INODE_TYPE_MASK) != INODE_SYMLINK)
    return EXT4_RO_UNSUPPORTED;
  if (inode->flags & EXTENTS_FLAG)
    return read_extent_bytes(v, inode, 0, data, length, scratch, actual);
  if (inode->size > sizeof(inode->extent_root) || inode->blocks)
    return EXT4_RO_UNSUPPORTED;
  if (length > inode->size) length = (unsigned int)inode->size;
  unsigned char *out = data;
  for (unsigned int i = 0; i < length; i++) out[i] = inode->extent_root[i];
  *actual = length;
  return 0;
}

#include "fat16.h"
#include "linux_system.h"

// This backend is independent of kernel address spaces and device names.
// All disk fields are decoded explicitly: BPBs and directory entries are
// byte records, not naturally aligned C structures.
#define FAT_EOF 0xffffU
#define FAT_BAD 0xfff7U

static void bytes_copy(void *to, const void *from, uint n)
{ uchar *d = to; const uchar *s = from; while (n--) *d++ = *s++; }
static void bytes_zero(void *to, uint n)
{ uchar *d = to; while (n--) *d++ = 0; }
static int bytes_equal(const void *a, const void *b, uint n)
{ const uchar *x = a, *y = b; while (n--) if (*x++ != *y++) return 0; return 1; }
static uint get16(const uchar *p) { return p[0] | ((uint)p[1] << 8); }
static uint get32(const uchar *p) { return get16(p) | (get16(p + 2) << 16); }
static void put16(uchar *p, uint n) { p[0] = n; p[1] = n >> 8; }
static void put32(uchar *p, uint n) { put16(p, n); put16(p + 2, n >> 16); }
static uint smaller(uint a, uint b) { return a < b ? a : b; }

static int read_bytes(struct fat16_volume *v, uint64 off, void *buf, uint n)
{
  if (off > v->io.capacity || n > v->io.capacity - off) return -5;
  int error = v->io.read(v->io.context, off, buf, n);
  return error > 0 ? -5 : error;
}
static int write_bytes(struct fat16_volume *v, uint64 off, const void *buf, uint n)
{
  if (!v->io.write) return -30;
  if (off > v->io.capacity || n > v->io.capacity - off) return -5;
  int error = v->io.write(v->io.context, off, buf, n);
  return error > 0 ? -5 : error;
}
static int volume_ok(struct fat16_volume *v, int writing)
{
  if (!v || !v->mounted) return -22;
  if (v->faulted) return -5;
  return writing && !v->io.write ? -30 : 0;
}
static int cluster_ok(struct fat16_volume *v, uint c)
{ return c >= 2 && c <= v->cluster_count + 1 && c < 0xfff0; }
static uint64 cluster_offset(struct fat16_volume *v, uint c)
{ return v->data_offset + (uint64)(c - 2) * v->cluster_bytes; }

static int fat_get(struct fat16_volume *v, uint c, uint *value)
{
  if (!cluster_ok(v, c)) return -5;
  uchar raw[2];
  int error = read_bytes(v, v->fat_offset + 2UL * c, raw, 2);
  if (!error) *value = get16(raw);
  return error;
}

// Keep both copies in step. A failed metadata write is rolled back, including
// the failing copy (callbacks may have changed a prefix before returning an
// error). A failed rollback poisons this mount rather than serving stale data.
static int fat_set(struct fat16_volume *v, uint c, uint value)
{
  if (!cluster_ok(v, c) || (value && value < 0xfff8 && !cluster_ok(v, value))) return -5;
  uchar old[2][2], replacement[2];
  put16(replacement, value);
  for (uint i = 0; i < v->fat_count; i++) {
    int error = read_bytes(v, v->fat_offset + i * v->fat_bytes + 2UL * c, old[i], 2);
    if (error) return error;
    if (i && !bytes_equal(old[0], old[i], 2)) { v->faulted = 1; return -5; }
  }
  for (uint i = 0; i < v->fat_count; i++) {
    int error = write_bytes(v, v->fat_offset + i * v->fat_bytes + 2UL * c, replacement, 2);
    if (error) {
      for (uint j = 0; j < v->fat_count; j++)
        if (write_bytes(v, v->fat_offset + j * v->fat_bytes + 2UL * c, old[j], 2)) v->faulted = 1;
      return error;
    }
  }
  return 0;
}

// Count the complete chain before mutation or exposure. This bounds every
// walk and rejects cycles, free/reserved entries and out-of-partition links.
static int chain_info(struct fat16_volume *v, uint head, uint *count, uint *tail)
{
  *count = *tail = 0;
  if (!head) return 0;
  uint c = head;
  for (uint i = 0; i < v->cluster_count; i++) {
    uint next;
    int error = fat_get(v, c, &next);
    if (error) return error;
    *count = i + 1; *tail = c;
    if (next >= 0xfff8) return 0;
    if (!cluster_ok(v, next) || next == FAT_BAD) return -5;
    c = next;
  }
  return -5;
}

static int chain_at(struct fat16_volume *v, uint head, uint index, uint *cluster)
{
  if (index >= v->cluster_count || !cluster_ok(v, head)) return -5;
  uint c = head;
  while (index--) {
    uint next;
    int error = fat_get(v, c, &next);
    if (error) return error;
    if (!cluster_ok(v, next)) return -5;
    c = next;
  }
  *cluster = c;
  return 0;
}

static int chain_free(struct fat16_volume *v, uint head)
{
  if (!head) return 0;
  uint c = head;
  for (uint i = 0; i < v->cluster_count; i++) {
    uint next;
    int error = fat_get(v, c, &next);
    if (error) { v->faulted = 1; return error; }
    if (next < 0xfff8 && !cluster_ok(v, next)) { v->faulted = 1; return -5; }
    error = fat_set(v, c, 0);
    if (error) { v->faulted = 1; return error; }
    if (c < v->next_free) v->next_free = c;
    if (next >= 0xfff8) return 0;
    c = next;
  }
  v->faulted = 1;
  return -5;
}

static int zero_cluster(struct fat16_volume *v, uint c)
{
  uchar zero[512]; bytes_zero(zero, sizeof(zero));
  for (uint off = 0; off < v->cluster_bytes; off += sizeof(zero)) {
    int error = write_bytes(v, cluster_offset(v, c) + off, zero, sizeof(zero));
    if (error) return error;
  }
  return 0;
}

static int allocate_cluster(struct fat16_volume *v, uint *allocated)
{
  uint start = cluster_ok(v, v->next_free) ? v->next_free : 2;
  for (uint i = 0; i < v->cluster_count; i++) {
    uint c = 2 + (start - 2 + i) % v->cluster_count, value;
    int error = fat_get(v, c, &value);
    if (error) return error;
    if (value) continue;
    error = fat_set(v, c, FAT_EOF);
    if (error) return error;
    error = zero_cluster(v, c);
    if (error) {
      if (fat_set(v, c, 0)) v->faulted = 1;
      return error;
    }
    v->next_free = c == v->cluster_count + 1 ? 2 : c + 1;
    *allocated = c;
    return 0;
  }
  return -28;
}

static int chain_allocate(struct fat16_volume *v, uint count, uint *head)
{
  *head = 0;
  uint tail = 0;
  for (uint i = 0; i < count; i++) {
    uint c;
    int error = allocate_cluster(v, &c);
    if (!error && tail) {
      error = fat_set(v, tail, c);
      if (error && chain_free(v, c)) v->faulted = 1;
    }
    if (error) {
      if (*head && chain_free(v, *head)) v->faulted = 1;
      *head = 0;
      return error;
    }
    if (!*head) *head = c;
    tail = c;
  }
  return 0;
}

static int leap(uint y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }
static uint month_days(uint y, uint m)
{
  static const uchar days[] = {31,28,31,30,31,30,31,31,30,31,30,31};
  return days[m - 1] + (m == 2 && leap(y));
}
static int dos_seconds(uint date, uint time, uint64 *seconds)
{
  uint y = 1980 + (date >> 9), m = (date >> 5) & 15, d = date & 31;
  uint h = time >> 11, min = (time >> 5) & 63, sec = (time & 31) * 2;
  if (!m || m > 12 || !d || d > month_days(y, m) || h > 23 || min > 59 || sec > 59) return 0;
  uint days = 0;
  for (uint year = 1970; year < y; year++) days += 365 + leap(year);
  for (uint month = 1; month < m; month++) days += month_days(y, month);
  *seconds = ((uint64)(days + d - 1) * 24 + h) * 3600 + min * 60 + sec;
  return 1;
}
static void timestamp(struct fat16_volume *v, uchar entry[32], int creating)
{
  uint date = 0, time = 0, tenth = 0;
  uint64 ns;
  if (v->io.now_ns && !v->io.now_ns(v->io.context, &ns)) {
    uint64 seconds = ns / 1000000000UL, days = seconds / 86400;
    uint y = 1970, m = 1;
    while (y <= 2107 && days >= (uint)(365 + leap(y))) days -= 365 + leap(y++);
    if (y >= 1980 && y <= 2107) {
      while (m < 12 && days >= month_days(y, m)) days -= month_days(y, m++);
      uint sod = seconds % 86400;
      date = ((y - 1980) << 9) | (m << 5) | (uint)(days + 1);
      time = ((sod / 3600) << 11) | (((sod / 60) % 60) << 5) | ((sod % 60) / 2);
      tenth = (sod % 2) * 100 + (ns % 1000000000UL) / 10000000;
    }
  }
  put16(entry + 22, time); put16(entry + 24, date);
  if (creating) {
    entry[13] = tenth;
    put16(entry + 14, time); put16(entry + 16, date); put16(entry + 18, date);
  }
}

void fat16_root(struct fat16_volume *v, struct fat16_node *node)
{
  (void)v;
  bytes_zero(node, sizeof(*node));
  node->entry_offset = FAT16_ROOT_ENTRY;
  node->attr = FAT16_ATTR_DIRECTORY;
}

static int decode_node(struct fat16_volume *v, uint64 off, const uchar entry[32], struct fat16_node *node)
{
  if (get16(entry + 20) || (entry[11] & 0xc0)) return -5;
  bytes_zero(node, sizeof(*node));
  node->entry_offset = off; node->cluster = get16(entry + 26);
  node->size = get32(entry + 28); node->attr = entry[11];
  bytes_copy(node->short_name, entry, 11);
  if ((node->attr & FAT16_ATTR_DIRECTORY) && !node->cluster && !node->size &&
      entry[0] == '.' && entry[1] == '.' && entry[2] == ' ') {
    fat16_root(v, node); return 0;
  }
  if (node->cluster && !cluster_ok(v, node->cluster)) return -5;
  if ((node->attr & FAT16_ATTR_DIRECTORY) && (!node->cluster || node->size)) return -5;
  if (!node->cluster && node->size) return -5;
  if (dos_seconds(get16(entry + 18), 0, &node->atime)) node->time_valid |= FAT16_TIME_ATIME;
  if (dos_seconds(get16(entry + 24), get16(entry + 22), &node->mtime)) node->time_valid |= FAT16_TIME_MTIME;
  if (entry[13] < 200 && dos_seconds(get16(entry + 16), get16(entry + 14), &node->btime)) {
    node->btime += entry[13] / 100;
    node->btime_nsec = (entry[13] % 100) * 10000000U;
    node->time_valid |= FAT16_TIME_BTIME;
  }
  return 0;
}

int fat16_refresh(struct fat16_volume *v, struct fat16_node *node)
{
  int error = volume_ok(v, 0);
  if (error || !node) return error ? error : -22;
  if (node->entry_offset == FAT16_ROOT_ENTRY) { fat16_root(v, node); return 0; }
  uint64 off = node->entry_offset, end = (uint64)v->total_sectors * v->sector_size;
  if (off % 32 || off > end || end - off < 32 ||
      !((off >= v->root_offset && off - v->root_offset < v->root_bytes) || off >= v->data_offset)) return -116;
  uchar entry[32];
  error = read_bytes(v, off, entry, sizeof(entry));
  if (error) return error;
  if (!entry[0] || entry[0] == 0xe5 || (entry[11] & 8) || !bytes_equal(entry, node->short_name, 11)) return -116;
  return decode_node(v, off, entry, node);
}

int fat16_allocated_clusters(struct fat16_volume *v, struct fat16_node *node, uint *clusters)
{
  if (!clusters) return -22;
  *clusters = 0;
  int error = fat16_refresh(v, node);
  if (error || node->entry_offset == FAT16_ROOT_ENTRY) return error;
  uint count, tail;
  error = chain_info(v, node->cluster, &count, &tail);
  if (!error && node->size > (uint64)count * v->cluster_bytes) error = -5;
  if (!error) *clusters = count;
  return error;
}

static int entry_write(struct fat16_volume *v, uint64 off, const uchar entry[32])
{
  uchar old[32];
  int error = read_bytes(v, off, old, sizeof(old));
  if (error) return error;
  error = write_bytes(v, off, entry, 32);
  if (error && write_bytes(v, off, old, 32)) v->faulted = 1;
  return error;
}

static int node_update(struct fat16_volume *v, struct fat16_node *node, uint cluster, uint size)
{
  uchar entry[32];
  int error = read_bytes(v, node->entry_offset, entry, sizeof(entry));
  if (error) return error;
  if (!bytes_equal(entry, node->short_name, 11)) return -116;
  put16(entry + 26, cluster); put32(entry + 28, size);
  if (!(node->attr & FAT16_ATTR_DIRECTORY)) entry[11] |= FAT16_ATTR_ARCHIVE;
  timestamp(v, entry, 0);
  error = entry_write(v, node->entry_offset, entry);
  if (!error) error = decode_node(v, node->entry_offset, entry, node);
  return error;
}

int fat16_mount(struct fat16_volume *v, const struct fat16_io *io)
{
  if (!v || !io || !io->read || io->capacity < 512) return -22;
  struct fat16_io callbacks = *io;
  bytes_zero(v, sizeof(*v)); v->io = callbacks;
  uchar boot[512];
  int error = read_bytes(v, 0, boot, sizeof(boot));
  if (error) return error;
  if (boot[510] != 0x55 || boot[511] != 0xaa) return -22;
  v->sector_size = get16(boot + 11); v->sectors_per_cluster = boot[13];
  v->reserved_sectors = get16(boot + 14); v->fat_count = boot[16];
  v->root_entries = get16(boot + 17); v->fat_sectors = get16(boot + 22);
  v->total_sectors = get16(boot + 19) ? get16(boot + 19) : get32(boot + 32);
  uint bps = v->sector_size, spc = v->sectors_per_cluster;
  if (bps < 512 || bps > 4096 || (bps & (bps - 1)) || !spc || spc > 128 ||
      (spc & (spc - 1)) || (uint64)bps * spc > 65536 || !v->reserved_sectors ||
      !v->fat_count || v->fat_count > 2) return -22;
  if (!v->root_entries || !v->fat_sectors) return -95;
  v->root_bytes = (uint64)v->root_entries * 32;
  if (v->root_bytes % bps) return -22;
  uint64 overhead = v->reserved_sectors + (uint64)v->fat_count * v->fat_sectors + v->root_bytes / bps;
  if (v->total_sectors <= overhead || v->total_sectors > v->io.capacity / bps) return -22;
  v->cluster_bytes = bps * spc;
  v->cluster_count = (v->total_sectors - overhead) / spc;
  // FAT12/32 and data cluster identifiers colliding with reserved FAT16 values
  // are outside this backend's explicit bounded geometry.
  if (v->cluster_count < 4085 || v->cluster_count > 0xffee) return -95;
  v->fat_offset = (uint64)v->reserved_sectors * bps;
  v->fat_bytes = (uint64)v->fat_sectors * bps;
  if ((uint64)(v->cluster_count + 2) * 2 > v->fat_bytes) return -22;
  v->root_offset = v->fat_offset + v->fat_count * v->fat_bytes;
  v->data_offset = overhead * bps;
  uchar a[512], b[512];
  uint64 check = (uint64)(v->cluster_count + 2) * 2;
  for (uint64 off = 0; off < check; off += sizeof(a)) {
    uint n = check - off < sizeof(a) ? check - off : sizeof(a);
    error = read_bytes(v, v->fat_offset + off, a, n);
    if (error) return error;
    if (!off && ((get16(a) & 255) != boot[21] || (get16(a) & 0xff00) != 0xff00 ||
                 (get16(a + 2) & 0x3fff) != 0x3fff)) return -22;
    for (uint i = 1; i < v->fat_count; i++) {
      error = read_bytes(v, v->fat_offset + i * v->fat_bytes + off, b, n);
      if (error) return error;
      if (!bytes_equal(a, b, n)) return -5;
    }
  }
  v->next_free = 2; v->mounted = 1;
  return 0;
}

// Only a single ASCII component is accepted. Do not silently truncate names
// or manufacture long-name aliases; the path walker owns separators and '..'.
static int short_name(const char *name, uchar out[11], int special)
{
  if (!name || !*name) return -22;
  for (uint i = 0; i < 11; i++) out[i] = ' ';
  if (name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2]))) {
    if (!special) return -22;
    out[0] = '.'; if (name[1]) out[1] = '.';
    return 0;
  }
  uint base = 0, ext = 0;
  int dot = 0;
  for (uint i = 0; name[i]; i++) {
    uchar c = name[i];
    if (c == '.') {
      if (dot || !base) return -22;
      dot = 1;
      continue;
    }
    if (c <= ' ' || c >= 127 || c == '/' || c == '\\' || c == ':' ||
        c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
        c == '|' || c == '+' || c == ',' || c == ';' || c == '=' ||
        c == '[' || c == ']') return -22;
    if ((!dot && base == 8) || (dot && ext == 3)) return -36;
    if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    out[dot ? 8 + ext++ : base++] = c;
  }
  if (!base || (dot && !ext)) return -22;
  return 0;
}

static int same_name(const uchar a[11], const uchar b[11])
{
  for (uint i = 0; i < 11; i++) {
    uchar c = a[i];
    if (c >= 'a' && c <= 'z') c -= 'a' - 'A';
    if (c != b[i]) return 0;
  }
  return 1;
}

static void display_name(const uchar raw[11], char name[13])
{
  uint n = 0, end = 8;
  while (end && raw[end - 1] == ' ') end--;
  for (uint i = 0; i < end; i++) name[n++] = raw[i];
  end = 3;
  while (end && raw[8 + end - 1] == ' ') end--;
  if (end) {
    name[n++] = '.';
    for (uint i = 0; i < end; i++) name[n++] = raw[8 + i];
  }
  name[n] = 0;
}

static int directory_info(struct fat16_volume *v, struct fat16_node *dir,
                          uint64 *capacity, uint *tail)
{
  int error = fat16_refresh(v, dir);
  if (error) return error;
  if (!(dir->attr & FAT16_ATTR_DIRECTORY)) return -20;
  if (dir->entry_offset == FAT16_ROOT_ENTRY) {
    *capacity = v->root_bytes; *tail = 0;
    return 0;
  }
  uint count;
  error = chain_info(v, dir->cluster, &count, tail);
  if (!error) *capacity = (uint64)count * v->cluster_bytes;
  return error;
}

static int directory_offset(struct fat16_volume *v, struct fat16_node *dir,
                            uint64 offset, uint64 *disk)
{
  if (dir->entry_offset == FAT16_ROOT_ENTRY) {
    if (offset >= v->root_bytes) return -5;
    *disk = v->root_offset + offset;
    return 0;
  }
  uint c;
  int error = chain_at(v, dir->cluster, offset / v->cluster_bytes, &c);
  if (!error) *disk = cluster_offset(v, c) + offset % v->cluster_bytes;
  return error;
}

// A deleted slot is remembered while checking later live entries for a
// duplicate. The first zero marker ends the visible directory.
static int directory_find(struct fat16_volume *v, struct fat16_node *dir,
                          const uchar name[11], struct fat16_node *found,
                          uint64 *free_slot, uint *tail)
{
  uint64 capacity;
  int error = directory_info(v, dir, &capacity, tail);
  if (error) return error;
  *free_slot = FAT16_ROOT_ENTRY;
  for (uint64 offset = 0; offset < capacity; offset += 32) {
    uint64 disk;
    uchar entry[32];
    error = directory_offset(v, dir, offset, &disk);
    if (!error) error = read_bytes(v, disk, entry, sizeof(entry));
    if (error) return error;
    if (!entry[0] || entry[0] == 0xe5) {
      if (*free_slot == FAT16_ROOT_ENTRY) *free_slot = disk;
      if (!entry[0]) return -2;
    } else if (!(entry[11] & 8) && same_name(entry, name)) {
      return decode_node(v, disk, entry, found);
    }
  }
  return -2;
}

int fat16_lookup(struct fat16_volume *v, struct fat16_node *dir,
                 const char *name, struct fat16_node *found)
{
  if (!dir || !found) return -22;
  uchar raw[11];
  int error = short_name(name, raw, 1);
  if (error) return error;
  if (raw[0] == '.' && raw[1] == ' ') {
    error = fat16_refresh(v, dir);
    if (!error && !(dir->attr & FAT16_ATTR_DIRECTORY)) error = -20;
    if (!error) *found = *dir;
    return error;
  }
  if (raw[0] == '.' && raw[1] == '.' && dir->entry_offset == FAT16_ROOT_ENTRY) {
    error = fat16_refresh(v, dir);
    if (!error) *found = *dir;
    return error;
  }
  uint64 slot; uint tail;
  return directory_find(v, dir, raw, found, &slot, &tail);
}

// Entries after the first zero name are invisible and may contain old bytes.
// When consuming that marker, preserve an end marker in the following slot.
static int preserve_end(struct fat16_volume *v, uint64 slot)
{
  uchar raw[32];
  int error = read_bytes(v, slot, raw, sizeof(raw));
  if (error || raw[0]) return error;
  uint64 next = slot + 32;
  if (slot < v->data_offset) {
    if (next == v->root_offset + v->root_bytes) return 0;
  } else if ((next - v->data_offset) % v->cluster_bytes == 0) {
    uint c = (slot - v->data_offset) / v->cluster_bytes + 2;
    error = fat_get(v, c, &c);
    if (error || c >= 0xfff8) return error;
    if (!cluster_ok(v, c)) return -5;
    next = cluster_offset(v, c);
  }
  error = read_bytes(v, next, raw, sizeof(raw));
  if (error || !raw[0]) return error;
  bytes_zero(raw, sizeof(raw));
  return entry_write(v, next, raw);
}

int fat16_create(struct fat16_volume *v, struct fat16_node *dir,
                 const char *name, int is_dir, struct fat16_node *created)
{
  int error = volume_ok(v, 1);
  if (error || !dir || !created || (is_dir != 0 && is_dir != 1)) return error ? error : -22;
  uchar raw[11];
  error = short_name(name, raw, 0);
  if (error) return error;
  uint64 slot; uint tail;
  struct fat16_node duplicate;
  error = directory_find(v, dir, raw, &duplicate, &slot, &tail);
  if (!error) return -17;
  if (error != -2) return error;
  if (dir->attr & FAT16_ATTR_READONLY) return -13;

  uint extension = 0, head = 0, old_end = FAT_EOF;
  if (slot == FAT16_ROOT_ENTRY) {
    if (dir->entry_offset == FAT16_ROOT_ENTRY) return -28;
    error = allocate_cluster(v, &extension);
    if (error) return error;
    error = fat_get(v, tail, &old_end);
    if (!error) error = fat_set(v, tail, extension);
    if (error) { chain_free(v, extension); return error; }
    slot = cluster_offset(v, extension);
  }
  error = preserve_end(v, slot);
  if (error) goto fail;
  if (is_dir) {
    error = allocate_cluster(v, &head);
    if (error) goto fail;
    uchar dots[64]; bytes_zero(dots, sizeof(dots));
    for (uint i = 0; i < 11; i++) dots[i] = dots[32 + i] = ' ';
    dots[0] = dots[32] = dots[33] = '.';
    dots[11] = dots[43] = FAT16_ATTR_DIRECTORY;
    put16(dots + 26, head); put16(dots + 58, dir->cluster);
    timestamp(v, dots, 1); timestamp(v, dots + 32, 1);
    error = write_bytes(v, cluster_offset(v, head), dots, sizeof(dots));
    if (error) goto fail;
  }
  uchar entry[32]; bytes_zero(entry, sizeof(entry));
  bytes_copy(entry, raw, 11);
  entry[11] = is_dir ? FAT16_ATTR_DIRECTORY : FAT16_ATTR_ARCHIVE;
  put16(entry + 26, head); timestamp(v, entry, 1);
  error = entry_write(v, slot, entry);
  if (error) goto fail;
  return decode_node(v, slot, entry, created);
fail:
  if (head && chain_free(v, head)) v->faulted = 1;
  if (extension) {
    if (fat_set(v, tail, old_end)) v->faulted = 1;
    else if (chain_free(v, extension)) v->faulted = 1;
  }
  return error;
}

static int file_info(struct fat16_volume *v, struct fat16_node *file,
                     int writing, uint *count, uint *tail)
{
  int error = volume_ok(v, writing);
  if (!error) error = fat16_refresh(v, file);
  if (error) return error;
  if (file->attr & FAT16_ATTR_DIRECTORY) return -21;
  if (writing && (file->attr & FAT16_ATTR_READONLY)) return -13;
  error = chain_info(v, file->cluster, count, tail);
  if (!error && file->size > (uint64)*count * v->cluster_bytes) error = -5;
  return error;
}

// The caller has validated the entire chain. A callback failure counts none
// of that callback's bytes, even if the device changed a prefix internally.
static int transfer(struct fat16_volume *v, uint head, uint64 offset, void *buf,
                    uint n, int writing, int zeroing, uint *actual)
{
  *actual = 0;
  if (!n) return 0;
  uint c;
  int error = chain_at(v, head, offset / v->cluster_bytes, &c);
  if (error) return error;
  uchar zero[512];
  if (zeroing) bytes_zero(zero, sizeof(zero));
  uint inside = offset % v->cluster_bytes;
  while (*actual < n) {
    uint amount = smaller(n - *actual, v->cluster_bytes - inside);
    if (zeroing) amount = smaller(amount, sizeof(zero));
    uint64 disk = cluster_offset(v, c) + inside;
    if (writing) error = write_bytes(v, disk, zeroing ? zero : (uchar *)buf + *actual, amount);
    else error = read_bytes(v, disk, (uchar *)buf + *actual, amount);
    if (error) return error;
    *actual += amount; inside += amount;
    if (inside == v->cluster_bytes && *actual < n) {
      error = fat_get(v, c, &c);
      if (error) return error;
      if (!cluster_ok(v, c)) return -5;
      inside = 0;
    }
  }
  return 0;
}

int fat16_pread(struct fat16_volume *v, struct fat16_node *file,
                uint64 offset, void *buf, uint n, uint *actual)
{
  if (!actual || (!buf && n) || !file) return -22;
  *actual = 0;
  uint count, tail;
  int error = file_info(v, file, 0, &count, &tail);
  if (error || offset >= file->size || !n) return error;
  return transfer(v, file->cluster, offset, buf, smaller(n, file->size - offset), 0, 0, actual);
}

// Growth is prepared before publishing the new size. If a write fails, undo
// its added chain and report only the overwritten prefix within the old EOF.
// Existing bytes are not journalled; this is synchronous FAT, not a crash-
// atomic filesystem. Failed cleanup invalidates the mount explicitly.
static int file_write(struct fat16_volume *v, struct fat16_node *file,
                      uint64 offset, const void *buf, uint n, int zeroing, uint *actual)
{
  *actual = 0;
  uint count, tail;
  int error = file_info(v, file, 1, &count, &tail);
  if (error || !n) return error;
  if (offset > 0xffffffffUL || n > 0xffffffffUL - offset) return -27;
  uint64 end = offset + n;
  uint need = (end + v->cluster_bytes - 1) / v->cluster_bytes;
  if (need > v->cluster_count) return -28;
  uint added = 0, old_end = FAT_EOF, head = file->cluster, old_size = file->size;
  if (need > count) {
    error = chain_allocate(v, need - count, &added);
    if (error) return error;
    if (tail) {
      error = fat_get(v, tail, &old_end);
      if (!error) error = fat_set(v, tail, added);
      if (error) { chain_free(v, added); return error; }
    } else head = added;
  }
  if (offset > old_size) {
    uint cleared;
    error = transfer(v, head, old_size, 0, offset - old_size, 1, 1, &cleared);
    if (error) goto fail;
  }
  error = transfer(v, head, offset, (void *)buf, n, 1, zeroing, actual);
  if (error) goto fail;
  error = node_update(v, file, head, end > old_size ? end : old_size);
  if (!error) return 0;
fail:
  if (added) {
    if (tail && fat_set(v, tail, old_end)) v->faulted = 1;
    else if (chain_free(v, added)) v->faulted = 1;
  }
  if (offset >= old_size) *actual = 0;
  else if (*actual > old_size - offset) *actual = old_size - offset;
  if (*actual && !v->faulted) node_update(v, file, file->cluster, old_size);
  return error;
}

int fat16_pwrite(struct fat16_volume *v, struct fat16_node *file,
                 uint64 offset, const void *buf, uint n, uint *actual)
{
  if (!actual || (!buf && n) || !file) return -22;
  return file_write(v, file, offset, buf, n, 0, actual);
}

int
fat16_truncate_limited(struct fat16_volume *v, struct fat16_node *file, uint64 size, uint64 limit)
{
  if (!file) return -22;
  uint count, tail;
  int error = file_info(v, file, 1, &count, &tail);
  if (!error) error = linux_fsize_grow(limit, file->size, size);
  if (error) return error;
  if (size > 0xffffffffUL) return -27;
  if (size == file->size) return 0;
  if (size > file->size) {
    uint actual;
    return file_write(v, file, file->size, 0, size - file->size, 1, &actual);
  }
  uint keep = (size + v->cluster_bytes - 1) / v->cluster_bytes;
  uint last = 0, detached = file->cluster, saved = FAT_EOF;
  if (keep) {
    error = chain_at(v, file->cluster, keep - 1, &last);
    if (!error) error = fat_get(v, last, &saved);
    if (error) return error;
    detached = saved >= 0xfff8 ? 0 : saved;
    if (detached) {
      error = fat_set(v, last, FAT_EOF);
      if (error) return error;
    }
  }
  error = node_update(v, file, keep ? file->cluster : 0, size);
  if (error) {
    if (keep && detached && fat_set(v, last, saved)) v->faulted = 1;
    return error;
  }
  return detached ? chain_free(v, detached) : 0;
}

int
fat16_truncate(struct fat16_volume *v, struct fat16_node *file, uint64 size)
{
  return fat16_truncate_limited(v, file, size, ~0UL);
}

int fat16_readdir(struct fat16_volume *v, struct fat16_node *dir,
                  uint64 *cookie, struct fat16_dirent *entry)
{
  if (!dir || !cookie || !entry || *cookie % 32) return -22;
  uint64 capacity; uint tail;
  int error = directory_info(v, dir, &capacity, &tail);
  if (error) return error;
  while (*cookie < capacity) {
    uint64 disk;
    uchar raw[32];
    error = directory_offset(v, dir, *cookie, &disk);
    if (!error) error = read_bytes(v, disk, raw, sizeof(raw));
    if (error) return error;
    if (!raw[0]) return 1;
    if (raw[0] == 0xe5 || (raw[11] & 8)) { *cookie += 32; continue; }
    error = decode_node(v, disk, raw, &entry->node);
    if (error) return error;
    display_name(raw, entry->name);
    *cookie += 32;
    return 0;
  }
  return 1;
}

static int directory_empty(struct fat16_volume *v, struct fat16_node *dir)
{
  uint64 capacity; uint tail;
  int error = directory_info(v, dir, &capacity, &tail);
  if (error) return error;
  static const uchar dot[11] = {'.',' ',' ',' ',' ',' ',' ',' ',' ',' ',' '};
  static const uchar dotdot[11] = {'.','.',' ',' ',' ',' ',' ',' ',' ',' ',' '};
  for (uint64 offset = 0; offset < capacity; offset += 32) {
    uint64 disk; uchar raw[32];
    error = directory_offset(v, dir, offset, &disk);
    if (!error) error = read_bytes(v, disk, raw, sizeof(raw));
    if (error) return error;
    if (!raw[0]) return 0;
    if (raw[0] == 0xe5) continue;
    if ((bytes_equal(raw, dot, 11) || bytes_equal(raw, dotdot, 11)) &&
        raw[11] == FAT16_ATTR_DIRECTORY) continue;
    // Even unsupported active LFN/label entries make removal conservative.
    return -39;
  }
  return 0;
}

static int entry_has_lfn(struct fat16_volume *v, struct fat16_node *dir, uint64 target)
{
  uint64 capacity; uint tail;
  int error = directory_info(v, dir, &capacity, &tail), previous_lfn = 0;
  if (error) return error;
  for (uint64 offset = 0; offset < capacity; offset += 32) {
    uint64 disk; uchar raw[32];
    error = directory_offset(v, dir, offset, &disk);
    if (error) return error;
    if (disk == target) return previous_lfn;
    error = read_bytes(v, disk, raw, sizeof(raw));
    if (error) return error;
    previous_lfn = raw[0] && raw[0] != 0xe5 && raw[11] == 0x0f;
  }
  return -116;
}

int fat16_unlink(struct fat16_volume *v, struct fat16_node *dir,
                 const char *name, int is_dir)
{
  int error = volume_ok(v, 1);
  if (error || !dir || (is_dir != 0 && is_dir != 1)) return error ? error : -22;
  uchar raw[11];
  error = short_name(name, raw, 0);
  if (error) return error;
  struct fat16_node file;
  uint64 slot; uint tail;
  error = directory_find(v, dir, raw, &file, &slot, &tail);
  if (error) return error;
  if (dir->attr & FAT16_ATTR_READONLY || file.attr & FAT16_ATTR_READONLY) return -13;
  if (is_dir && !(file.attr & FAT16_ATTR_DIRECTORY)) return -20;
  if (!is_dir && (file.attr & FAT16_ATTR_DIRECTORY)) return -21;
  // Reading a real short alias is supported. Removing an LFN-backed record
  // would orphan its preceding entries; leave that unsupported operation
  // untouched until the backend implements LFN lifetime handling as a whole.
  error = entry_has_lfn(v, dir, file.entry_offset);
  if (error) return error < 0 ? error : -95;
  uint count;
  error = chain_info(v, file.cluster, &count, &tail);
  if (error) return error;
  if (is_dir && (error = directory_empty(v, &file))) return error;
  uchar deleted[32];
  error = read_bytes(v, file.entry_offset, deleted, sizeof(deleted));
  if (error) return error;
  deleted[0] = 0xe5;
  error = entry_write(v, file.entry_offset, deleted);
  if (error) return error;
  return chain_free(v, file.cluster);
}

int fat16_statfs(struct fat16_volume *v, struct fat16_space *space)
{
  int error = volume_ok(v, 0);
  if (error || !space) return error ? error : -22;
  uint free = 0;
  uchar raw[512];
  for (uint c = 2; c < v->cluster_count + 2;) {
    uint count = smaller(v->cluster_count + 2 - c, sizeof(raw) / 2);
    error = read_bytes(v, v->fat_offset + 2UL * c, raw, count * 2);
    if (error) return error;
    for (uint i = 0; i < count; i++) if (!get16(raw + i * 2)) free++;
    c += count;
  }
  space->cluster_bytes = v->cluster_bytes;
  space->total_clusters = v->cluster_count;
  space->free_clusters = free;
  return 0;
}

// File system implementation.  Five layers:
//   + Blocks: allocator for raw disk blocks.
//   + Log: crash recovery for multi-step updates.
//   + Files: inode allocator, reading, writing, metadata.
//   + Directories: inode with special contents (list of other inodes!)
//   + Names: paths like /usr/rtm/xv6/fs.c for convenient naming.
//
// This file contains the low-level file system manipulation
// routines.  The (higher-level) system call implementations
// are in sysfile.c.

#include "types.h"
#include "arch.h"
#include "defs.h"
#include "param.h"
#include "stat.h"
#include "spinlock.h"
#include "proc.h"
#include "sleeplock.h"
#include "fs.h"
#include "buf.h"
#include "file.h"
#include "boot/boot.h"

#define min(a, b) ((a) < (b) ? (a) : (b))
// there should be one superblock per disk device, but we run with
// only one device
struct superblock sb;

// Read the super block.
static void
readsb(int dev, struct superblock *sb)
{
  struct buf *bp;

  bp = bread(dev, 1);
  memmove(sb, bp->data, sizeof(*sb));
  brelse(bp);
}

// Init fs
void
fsinit(int dev)
{
  readsb(dev, &sb);
  if (sb.magic == FSMAGIC_V1)
    panic("native fs v1: rebuild separate image");
  if (sb.magic == FSMAGIC_V2)
    panic("native fs v2: rebuild separate image");
  if (sb.magic != FSMAGIC)
    panic("invalid file system");
  initlog(dev, &sb);
  ireclaim(dev);
}

// Zero a block.
static void
bzero(int dev, int bno)
{
  struct buf *bp;

  bp = bread(dev, bno);
  memset(bp->data, 0, BSIZE);
  log_write(bp);
  brelse(bp);
}

// Blocks.

// Allocate a zeroed disk block.
// returns 0 if out of disk space.
static uint
balloc(uint dev)
{
  int b, bi, m;
  struct buf *bp;

  bp = 0;
  for (b = 0; b < sb.size; b += BPB) {
    bp = bread(dev, BBLOCK(b, sb));
    for (bi = 0; bi < BPB && b + bi < sb.size; bi++) {
      m = 1 << (bi % 8);
      if ((bp->data[bi / 8] & m) == 0) { // Is block free?
        bp->data[bi / 8] |= m;           // Mark block in use.
        log_write(bp);
        brelse(bp);
        bzero(dev, b + bi);
        return b + bi;
      }
    }
    brelse(bp);
  }
  printk("balloc: out of blocks\n");
  return 0;
}

// Free a disk block.
static void
bfree(int dev, uint b)
{
  struct buf *bp;
  int bi, m;

  bp = bread(dev, BBLOCK(b, sb));
  bi = b % BPB;
  m = 1 << (bi % 8);
  if ((bp->data[bi / 8] & m) == 0)
    panic("freeing free block");
  bp->data[bi / 8] &= ~m;
  log_write(bp);
  brelse(bp);
}

// Inodes.
//
// An inode describes a single unnamed file.
// The inode disk structure holds metadata: the file's type,
// its size, the number of links referring to it, and the
// list of blocks holding the file's content.
//
// The inodes are laid out sequentially on disk at block
// sb.inodestart. Each inode has a number, indicating its
// position on the disk.
//
// The kernel keeps a table of in-use inodes in memory
// to provide a place for synchronizing access
// to inodes used by multiple processes. The in-memory
// inodes include book-keeping information that is
// not stored on disk: ip->ref and ip->valid.
//
// An inode and its in-memory representation go through a
// sequence of states before they can be used by the
// rest of the file system code.
//
// * Allocation: an inode is allocated if its type (on disk)
//   is non-zero. ialloc() allocates, and iput() frees if
//   the reference and link counts have fallen to zero.
//
// * Referencing in table: an entry in the inode table
//   is free if ip->ref is zero. Otherwise ip->ref tracks
//   the number of in-memory pointers to the entry (open
//   files and current directories). iget() finds or
//   creates a table entry and increments its ref; iput()
//   decrements ref.
//
// * Valid: the information (type, size, &c) in an inode
//   table entry is only correct when ip->valid is 1.
//   ilock() reads the inode from
//   the disk and sets ip->valid, while iput() clears
//   ip->valid if ip->ref has fallen to zero.
//
// * Locked: file system code may only examine and modify
//   the information in an inode and its content if it
//   has first locked the inode.
//
// Thus a typical sequence is:
//   ip = iget(dev, inum)
//   ilock(ip)
//   ... examine and modify ip->xxx ...
//   iunlock(ip)
//   iput(ip)
//
// ilock() is separate from iget() so that system calls can
// get a long-term reference to an inode (as for an open file)
// and only lock it for short periods (e.g., in read()).
// The separation also helps avoid deadlock and races during
// pathname lookup. iget() increments ip->ref so that the inode
// stays in the table and pointers to it remain valid.
//
// Many internal file system functions expect the caller to
// have locked the inodes involved; this lets callers create
// multi-step atomic operations.
//
// The itable.lock spin-lock protects the allocation of itable
// entries. Since ip->ref indicates whether an entry is free,
// and ip->dev and ip->inum indicate which i-node an entry
// holds, one must hold itable.lock while using any of those fields.
//
// An ip->lock sleep-lock protects all ip-> fields other than ref,
// dev, and inum.  One must hold ip->lock in order to
// read or write that inode's ip->valid, ip->size, ip->type, &c.

struct {
  struct spinlock lock;
  struct inode inode[NINODE];
} itable;

void
iinit()
{
  int i = 0;

  initlock(&itable.lock, "itable");
  for (i = 0; i < NINODE; i++) {
    initsleeplock(&itable.inode[i].lock, "inode");
  }
}

static struct inode *iget(uint dev, uint inum);

// A stale hint only changes scan order. The locked disk buffer is the
// authority for allocation, including when two CPUs start at the same inode.
static uint inode_hint = 1;

// Allocate an inode on device dev.
// Mark it as allocated by  giving it type type.
// Returns an unlocked but allocated and referenced inode,
// or NULL if there is no free inode.
struct inode *
ialloc(uint dev, short type)
{
  uint inum = __atomic_load_n(&inode_hint, __ATOMIC_RELAXED);
  if (!inum || inum >= sb.ninodes)
    inum = 1;
  uint left = sb.ninodes > 1 ? sb.ninodes - 1 : 0;
  while (left) {
    struct buf *bp = bread(dev, IBLOCK(inum, sb));
    uint count = min(left, sb.ninodes - inum);
    count = min(count, IPB - inum % IPB);
    for (uint i = 0; i < count; i++) {
      struct dinode *dip = (struct dinode *)bp->data + inum % IPB + i;
      if (dip->type)
        continue;
      memset(dip, 0, sizeof(*dip));
      dip->type = type;
      dip->mode = 0777; // Native callers retain their existing permissions.
      uint64 now;
      if (boot_realtime_ns(&now) == 0) {
        dip->atime = dip->mtime = dip->ctime = now / 1000000000UL;
        dip->atime_ns = dip->mtime_ns = dip->ctime_ns = now % 1000000000UL;
        dip->time_valid = INODE_TIME_ATIME | INODE_TIME_MTIME | INODE_TIME_CTIME;
      }
      log_write(bp); // mark it allocated on the disk
      __atomic_store_n(&inode_hint, inum + i + 1, __ATOMIC_RELAXED);
      brelse(bp);
      return iget(dev, inum + i);
    }
    brelse(bp);
    left -= count;
    inum += count;
    if (inum == sb.ninodes)
      inum = 1;
  }
  printk("ialloc: no inodes\n");
  return 0;
}

// Caller holds ip->lock. Clock failure is represented, not replaced with a
// fabricated wall time. Reads use noatime and never call this helper.
static void
inode_time_now(struct inode *ip, int fields)
{
  uint64 now = 0;
  int valid = boot_realtime_ns(&now) == 0;
  if (fields & INODE_TIME_MTIME) {
    ip->mtime = now / 1000000000UL;
    ip->mtime_ns = now % 1000000000UL;
  }
  if (fields & INODE_TIME_CTIME) {
    ip->ctime = now / 1000000000UL;
    ip->ctime_ns = now % 1000000000UL;
  }
  ip->time_valid = (ip->time_valid & ~fields) | (valid ? fields : 0);
}

// Copy a modified in-memory inode to disk.
// Must be called after every change to an ip->xxx field
// that lives on disk.
// Caller must hold ip->lock.
void
iupdate(struct inode *ip)
{
  struct buf *bp;
  struct dinode *dip;

  bp = bread(ip->dev, IBLOCK(ip->inum, sb));
  dip = (struct dinode *)bp->data + ip->inum % IPB;
  // An explicit metadata update also covers changes outside this inode's
  // fields, such as renaming its directory entry without changing nlink.
  inode_time_now(ip, INODE_TIME_CTIME);
  dip->type = ip->type;
  dip->major = ip->major;
  dip->minor = ip->minor;
  dip->nlink = ip->nlink;
  dip->mode = ip->mode;
  dip->uid = ip->uid;
  dip->gid = ip->gid;
  dip->time_valid = ip->time_valid;
  dip->size = ip->size;
  dip->atime = ip->atime; dip->mtime = ip->mtime; dip->ctime = ip->ctime;
  dip->atime_ns = ip->atime_ns;
  dip->mtime_ns = ip->mtime_ns;
  dip->ctime_ns = ip->ctime_ns;
  memmove(dip->addrs, ip->addrs, sizeof(ip->addrs));
  log_write(bp);
  brelse(bp);
}

// Find the inode with number inum on device dev
// and return the in-memory copy. Does not lock
// the inode and does not read it from disk.
static struct inode *
iget(uint dev, uint inum)
{
  struct inode *ip, *empty;

  acquire(&itable.lock);

  // Is the inode already in the table?
  empty = 0;
  for (ip = &itable.inode[0]; ip < &itable.inode[NINODE]; ip++) {
    if (ip->ref > 0 && ip->dev == dev && ip->inum == inum) {
      ip->ref++;
      release(&itable.lock);
      return ip;
    }
    if (empty == 0 && ip->ref == 0) // Remember empty slot.
      empty = ip;
  }

  // Recycle an inode entry.
  if (empty == 0)
    panic("iget: no inodes");

  ip = empty;
  ip->dev = dev;
  ip->inum = inum;
  ip->ref = 1;
  ip->valid = 0;
  ip->mmap_refs = 0;
  release(&itable.lock);

  return ip;
}

// Increment reference count for ip.
// Returns ip to enable ip = idup(ip1) idiom.
struct inode *
idup(struct inode *ip)
{
  acquire(&itable.lock);
  ip->ref++;
  release(&itable.lock);
  return ip;
}

// Lock the given inode.
// Reads the inode from disk if necessary.
void
ilock(struct inode *ip)
{
  struct buf *bp;
  struct dinode *dip;

  if (ip == 0 || ip->ref < 1)
    panic("ilock");

  acquiresleep(&ip->lock);

  if (ip->valid == 0) {
    bp = bread(ip->dev, IBLOCK(ip->inum, sb));
    dip = (struct dinode *)bp->data + ip->inum % IPB;
    ip->type = dip->type;
    ip->major = dip->major;
    ip->minor = dip->minor;
    ip->nlink = dip->nlink;
    ip->mode = dip->mode;
    ip->uid = dip->uid;
    ip->gid = dip->gid;
    ip->time_valid = dip->time_valid;
    ip->size = dip->size;
    ip->atime = dip->atime; ip->mtime = dip->mtime; ip->ctime = dip->ctime;
    ip->atime_ns = dip->atime_ns;
    ip->mtime_ns = dip->mtime_ns;
    ip->ctime_ns = dip->ctime_ns;
    memmove(ip->addrs, dip->addrs, sizeof(ip->addrs));
    brelse(bp);
    ip->valid = 1;
    if (ip->type == 0)
      panic("ilock: no type");
  }
}

// Unlock the given inode.
void
iunlock(struct inode *ip)
{
  if (ip == 0 || !holdingsleep(&ip->lock) || ip->ref < 1)
    panic("iunlock");

  releasesleep(&ip->lock);
}

// Mark the on-disk inode free.
static void
ifree(uint dev, uint inum)
{
  struct buf *bp = bread(dev, IBLOCK(inum, sb));
  struct dinode *dip = (struct dinode *)bp->data + inum % IPB;
  dip->type = 0;
  log_write(bp);
  __atomic_store_n(&inode_hint, inum, __ATOMIC_RELAXED);
  brelse(bp);
}

// Drop a reference to an in-memory inode.
// If that was the last reference, the inode table entry can
// be recycled.
// If that was the last reference and the inode has no links
// to it, free the inode (and its content) on disk.
// All calls to iput() must be inside a transaction in
// case it has to free the inode.
void
iput(struct inode *ip)
{
  acquire(&itable.lock);

  // Last reference of an unlinked inode?  Capture dev/inum before ref--,
  // since once ref hits 0, ip may be recycled by a concurrent iget()
  // for a different inum.
  int last = (ip->ref == 1 && ip->valid && ip->nlink == 0);
  uint dev = ip->dev, inum = ip->inum;

  if (last) {
    // ip->ref == 1 means no other process can have ip locked.
    acquiresleep(&ip->lock);
    release(&itable.lock);

    itrunc(ip); // free the data blocks (type stays nonzero on disk)
    ip->valid = 0;

    releasesleep(&ip->lock);

    acquire(&itable.lock);
  }

  ip->ref--;
  release(&itable.lock);

  if (last)
    ifree(dev, inum); // now clear type on disk: inum becomes allocatable
}

// Common idiom: unlock, then put.
void
iunlockput(struct inode *ip)
{
  iunlock(ip);
  iput(ip);
}

void
ireclaim(int dev)
{
  for (int inum = 1; inum < sb.ninodes; inum++) {
    struct inode *ip = 0;
    struct buf *bp = bread(dev, IBLOCK(inum, sb));
    struct dinode *dip = (struct dinode *)bp->data + inum % IPB;
    if (dip->type != 0 && dip->nlink == 0) { // is an orphaned inode
      printk("ireclaim: orphaned inode %d\n", inum);
      ip = iget(dev, inum);
    }
    brelse(bp);
    if (ip) {
      begin_op();
      ilock(ip);
      iunlock(ip);
      iput(ip);
      end_op();
    }
  }
}

// Inode content
//
// The content (data) associated with each inode is stored
// in blocks on the disk. The first NDIRECT block numbers
// are listed in ip->addrs[].  The next NINDIRECT blocks are
// listed in block ip->addrs[NDIRECT].

// Return the disk block address of the nth block in inode ip.
// If there is no such block, bmap allocates one.
// returns 0 if out of disk space.
static uint
bmap(struct inode *ip, uint bn)
{
  uint addr, *a;
  struct buf *bp;

  if (bn < NDIRECT) {
    if ((addr = ip->addrs[bn]) == 0) {
      addr = balloc(ip->dev);
      if (addr == 0)
        return 0;
      ip->addrs[bn] = addr;
    }
    return addr;
  }
  bn -= NDIRECT;

  if (bn < NINDIRECT) {
    // Load indirect block, allocating if necessary.
    if ((addr = ip->addrs[NDIRECT]) == 0) {
      addr = balloc(ip->dev);
      if (addr == 0)
        return 0;
      ip->addrs[NDIRECT] = addr;
    }
    bp = bread(ip->dev, addr);
    a = (uint *)bp->data;
    if ((addr = a[bn]) == 0) {
      addr = balloc(ip->dev);
      if (addr) {
        a[bn] = addr;
        log_write(bp);
      }
    }
    brelse(bp);
    return addr;
  }

  panic("bmap: out of range");
}

// Look up an existing block without allocating either data or indirect blocks.
// Caller holds ip->lock. A zero result also covers a missing indirect block.
static uint
bmap_existing(struct inode *ip, uint bn)
{
  if (bn < NDIRECT)
    return ip->addrs[bn];
  bn -= NDIRECT;
  if (bn >= NINDIRECT || !ip->addrs[NDIRECT])
    return 0;
  struct buf *bp = bread(ip->dev, ip->addrs[NDIRECT]);
  uint addr = ((uint *)bp->data)[bn];
  brelse(bp);
  return addr;
}

// Exec prepares an overwrite while it can still return an error. The caller
// holds ip->lock and a native mmap reference until the final overwrite. Mapped
// truncation is forbidden. Exec first flushes mapped sparse ranges through
// normal allocating writei, then checks every block here before commit. Blocks
// found here cannot disappear while the mapping reference remains held.
int
inode_overwrite_prepare(struct inode *ip, uint off, uint n)
{
  if (!holdingsleep(&ip->lock)) panic("overwrite prepare lock");
  if (ip->type != T_FILE || !ip->mmap_refs || off > ip->size ||
      n > ip->size - off || off > MAXFILE * BSIZE || n > MAXFILE * BSIZE - off)
    return -5;
  while (n) {
    uint count = min(n, BSIZE - off % BSIZE);
    if (!bmap_existing(ip, off / BSIZE)) return -5;
    off += count;
    n -= count;
  }
  return 0;
}

// Caller has begun one transaction and holds ip->lock. Copy at most one
// existing block from a stable kernel buffer: no allocation, user access, size
// growth or OFD offset change is possible here. Current native I/O and buffer
// exhaustion already use panic rather than a recoverable errno. These checks
// assert the prepared lifetime/range contract; they do not convert an ordinary
// allocating writei short write into an unconditional-success operation.
void
inode_overwrite_commit(struct inode *ip, const void *src, uint off, uint n)
{
  if (!holdingsleep(&ip->lock)) panic("overwrite commit lock");
  if (ip->type != T_FILE || !ip->mmap_refs || off > ip->size ||
      n > ip->size - off || off > MAXFILE * BSIZE ||
      n > MAXFILE * BSIZE - off || n > BSIZE - off % BSIZE)
    panic("overwrite commit range");
  if (!n) return;
  uint addr = bmap_existing(ip, off / BSIZE);
  if (!addr) panic("overwrite prepared block");
  struct buf *bp = bread(ip->dev, addr);
  memmove(bp->data + off % BSIZE, src, n);
  // Preserve the cache-source identity so an older buffer snapshot never
  // overwrites a concurrent store to the original SHARED cache page.
  linux_mmap_cached_write(ip, (const char *)bp->data + off % BSIZE,
                         off, n, (uint64)src);
  log_write(bp);
  brelse(bp);
  inode_time_now(ip, INODE_TIME_MTIME);
  iupdate(ip);
}

// Truncate inode (discard contents).
// Caller must hold ip->lock.
void
itrunc(struct inode *ip)
{
  if (ip->type == T_DIR) linux_native_dir_changed();
  int i, j;
  struct buf *bp;
  uint *a;

  for (i = 0; i < NDIRECT; i++) {
    if (ip->addrs[i]) {
      bfree(ip->dev, ip->addrs[i]);
      ip->addrs[i] = 0;
    }
  }

  if (ip->addrs[NDIRECT]) {
    bp = bread(ip->dev, ip->addrs[NDIRECT]);
    a = (uint *)bp->data;
    for (j = 0; j < NINDIRECT; j++) {
      if (a[j])
        bfree(ip->dev, a[j]);
    }
    brelse(bp);
    bfree(ip->dev, ip->addrs[NDIRECT]);
    ip->addrs[NDIRECT] = 0;
  }

  ip->size = 0;
  inode_time_now(ip, INODE_TIME_MTIME);
  iupdate(ip);
}

// Set a regular inode's size while inside a log operation and with ip->lock
// held. Extension stays sparse. Shrinking releases blocks past EOF and clears
// the retained block tail so a later extension cannot reveal old bytes.
int
itrunc_size(struct inode *ip, uint size)
{
  if (size > MAXFILE * BSIZE) return -27;
  if (size == ip->size) return 0;
  if (size < ip->size && size % BSIZE) {
    uint addr = bmap_existing(ip, size / BSIZE);
    if (addr) {
      struct buf *bp = bread(ip->dev, addr);
      memset(bp->data + size % BSIZE, 0, BSIZE - size % BSIZE);
      log_write(bp);
      brelse(bp);
    }
  }

  if (size < ip->size) {
    uint keep = (size + BSIZE - 1) / BSIZE;
    for (uint i = keep; i < NDIRECT; i++) {
      if (ip->addrs[i]) {
        bfree(ip->dev, ip->addrs[i]);
        ip->addrs[i] = 0;
      }
    }
    if (ip->addrs[NDIRECT]) {
      struct buf *bp = bread(ip->dev, ip->addrs[NDIRECT]);
      uint *addresses = (uint *)bp->data;
      uint first_keep = keep > NDIRECT ? keep - NDIRECT : 0;
      int changed = 0, any = 0;
      for (uint i = 0; i < NINDIRECT; i++) {
        if (i >= first_keep && addresses[i]) {
          bfree(ip->dev, addresses[i]);
          addresses[i] = 0;
          changed = 1;
        }
        if (addresses[i]) any = 1;
      }
      if (any) {
        if (changed) log_write(bp);
        brelse(bp);
      } else {
        brelse(bp);
        bfree(ip->dev, ip->addrs[NDIRECT]);
        ip->addrs[NDIRECT] = 0;
      }
    }
  }

  ip->size = size;
  inode_time_now(ip, INODE_TIME_MTIME);
  iupdate(ip);
  return 0;
}

// Actual allocation in stat's 512-byte units, including the indirect block.
// Caller holds ip->lock; neither file size nor an access allocates blocks here.
uint
iblocks(struct inode *ip)
{
  uint blocks = 0;
  for (uint i = 0; i < NDIRECT; i++)
    if (ip->addrs[i]) blocks++;
  if (ip->addrs[NDIRECT]) {
    struct buf *bp = bread(ip->dev, ip->addrs[NDIRECT]);
    uint *addresses = (uint *)bp->data;
    blocks++;
    for (uint i = 0; i < NINDIRECT; i++)
      if (addresses[i]) blocks++;
    brelse(bp);
  }
  return blocks * (BSIZE / 512);
}

// Copy stat information from inode.
// Caller must hold ip->lock.
void
stati(struct inode *ip, struct stat *st)
{
  st->dev = ip->dev;
  st->ino = ip->inum;
  st->type = ip->type;
  st->nlink = ip->nlink;
  st->size = ip->size;
}

// Read data from inode.
// Caller must hold ip->lock.
// If user_dst==1, then dst is a user virtual address;
// otherwise, dst is a kernel address.
int
readi(struct inode *ip, int user_dst, uint64 dst, uint off, uint n)
{
  uint tot, m;
  struct buf *bp;

  if (off > ip->size || off + n < off)
    return 0;
  if (off + n > ip->size)
    n = ip->size - off;

  for (tot = 0; tot < n; tot += m, off += m, dst += m) {
    m = min(n - tot, BSIZE - off % BSIZE);
    int cached = linux_mmap_cached_read(ip, user_dst, dst, off, m);
    if (cached < 0) { tot = -1; break; }
    if (cached) continue;
    uint addr = bmap_existing(ip, off / BSIZE);
    if (addr == 0) {
      static const char zero[BSIZE];
      if (either_copyout(user_dst, dst, (char *)zero, m) < 0) {
        tot = -1;
        break;
      }
      continue;
    }
    bp = bread(ip->dev, addr);
    m = min(n - tot, BSIZE - off % BSIZE);
    if (either_copyout(user_dst, dst, bp->data + (off % BSIZE), m) == -1) {
      brelse(bp);
      tot = -1;
      break;
    }
    brelse(bp);
  }
  return tot;
}

// Write data to inode.
// Caller must hold ip->lock.
// If user_src==1, then src is a user virtual address;
// otherwise, src is a kernel address.
// Returns the number of bytes successfully written.
// If the return value is less than the requested n,
// there was an error of some kind.
static int
writei_internal(struct inode *ip, int user_src, uint64 src, uint off, uint n,
                int skip_unchanged)
{
  uint tot, m;
  struct buf *bp;
  uint original_size = ip->size, original_addrs[NDIRECT + 1];

  if (off > ip->size || off + n < off)
    return -1;
  if (off + n > MAXFILE * BSIZE)
    return -1;
  memmove(original_addrs, ip->addrs, sizeof(original_addrs));

  for (tot = 0; tot < n; tot += m, off += m, src += m) {
    m = min(n - tot, BSIZE - off % BSIZE);
    if (user_src) m = min(m, PGSIZE - src % PGSIZE);
    uint addr = bmap(ip, off / BSIZE);
    if (addr == 0)
      break;
    bp = bread(ip->dev, addr);
    char *dst = (char *)bp->data + off % BSIZE;
    // bmap has already journaled the zeroing of newly allocated blocks.
    int changed = !skip_unchanged || memcmp(dst, (const void *)src, m);
    // Each source fragment stays in one user page. copyin validates that page
    // before copying, so failure has changed neither buffer nor shared cache.
    // This relies on the current process having no CLONE_VM peer.
    if (changed && either_copyin(dst, user_src, src, m) < 0) {
      brelse(bp);
      break;
    }
    linux_mmap_cached_write(ip, dst, off, m, user_src ? 0 : src);
    if (changed) log_write(bp);
    brelse(bp);
  }

  if (off > ip->size)
    ip->size = off;

  // An overwrite updates mtime/ctime; newly allocated block pointers must be
  // persisted even after a data fault. A no-op write changes no timestamps.
  if (tot || ip->size != original_size ||
      memcmp(original_addrs, ip->addrs, sizeof(original_addrs))) {
    if (tot) inode_time_now(ip, INODE_TIME_MTIME);
    iupdate(ip);
  }

  return tot;
}

int
writei(struct inode *ip, int user_src, uint64 src, uint off, uint n)
{
  if (ip->type == T_DIR) linux_native_dir_changed();
  return writei_internal(ip, user_src, src, off, n, 0);
}

// src points into the pinned native shared page at off. Passing its identity
// through to the cache prevents writeback from overwriting concurrent stores.
int
writei_mmap(struct inode *ip, const char *src, uint off, uint n)
{
  return writei_internal(ip, 0, (uint64)src, off, n, 1);
}

// Directories

int
namecmp(const char *s, const char *t)
{
  return strncmp(s, t, DIRSIZ);
}

_Static_assert(BSIZE % sizeof(struct dirent) == 0, "whole directory entries per block");

// Caller holds the directory inode lock. Directories cannot be mmap'ed, so
// their current entries live in the same disk buffers that writei updates.
static uint
dirscan(struct inode *dp, const char *name, uint *found, uint *vacant)
{
  if (dp->type != T_DIR || dp->size % sizeof(struct dirent))
    panic("dirscan invalid directory");
  if (vacant)
    *vacant = dp->size;

  for (uint base = 0; base < dp->size; base += BSIZE) {
    uint block = bmap_existing(dp, base / BSIZE);
    if (!block) {
      if (vacant && *vacant == dp->size)
        *vacant = base;
      continue;
    }

    struct buf *bp = bread(dp->dev, block);
    uint used = min(BSIZE, dp->size - base);
    for (uint pos = 0; pos < used; pos += sizeof(struct dirent)) {
      const struct dirent *entry = (const struct dirent *)(bp->data + pos);
      if (!entry->inum) {
        if (vacant && *vacant == dp->size)
          *vacant = base + pos;
      } else if (!namecmp(name, entry->name)) {
        uint inum = entry->inum;
        if (found)
          *found = base + pos;
        brelse(bp);
        return inum;
      }
    }
    brelse(bp);
  }
  return 0;
}

// Look for a directory entry and optionally return its byte offset.
struct inode *
dirlookup(struct inode *dp, char *name, uint *poff)
{
  uint inum = dirscan(dp, name, poff, 0);
  return inum ? iget(dp->dev, inum) : 0;
}

// Write a new directory entry (name, inum) into the directory dp.
// Returns 0 on success, -1 on failure (e.g. out of disk blocks).
int
dirlink(struct inode *dp, char *name, uint inum)
{
  uint off;
  struct dirent de;

  if (dirscan(dp, name, 0, &off))
    return -1;

  strncpy(de.name, name, DIRSIZ);
  de.inum = inum;
  if (writei(dp, 0, (uint64)&de, off, sizeof(de)) != sizeof(de))
    return -1;

  return 0;
}

// Paths

// Copy the next path element from path into name.
// Return a pointer to the element following the copied one.
// The returned path has no leading slashes,
// so the caller can check *path=='\0' to see if the name is the last one.
// If no name to remove, return 0.
//
// Examples:
//   skipelem("a/bb/c", name) = "bb/c", setting name = "a"
//   skipelem("///a//bb", name) = "bb", setting name = "a"
//   skipelem("a", name) = "", setting name = "a"
//   skipelem("", name) = skipelem("////", name) = 0
//
static char *
skipelem(char *path, char *name)
{
  char *s;
  int len;

  while (*path == '/')
    path++;
  if (*path == 0)
    return 0;
  s = path;
  while (*path != '/' && *path != 0)
    path++;
  len = path - s;
  if (len >= DIRSIZ)
    memmove(name, s, DIRSIZ);
  else {
    memmove(name, s, len);
    name[len] = 0;
  }
  while (*path == '/')
    path++;
  return path;
}

// Look up and return the inode for a path name.
// If parent != 0, return the inode for the parent and copy the final
// path element into name, which must have room for DIRSIZ bytes.
// Must be called inside a transaction since it calls iput().
static struct inode *
namex(char *path, int nameiparent, char *name)
{
  struct inode *ip, *next;

  // Reject an overlong component before looking up any truncated prefix.
  // Exact DIRSIZ-byte names remain valid non-NUL-terminated disk fields.
  int len = 0;
  for (char *s = path; *s; s++) {
    if (*s == '/') len = 0;
    else if (++len > DIRSIZ) return 0;
  }

  if (*path == '/')
    ip = iget(ROOTDEV, ROOTINO);
  else {
    struct proc *p = myproc();
    acquire(&p->fs->lock);
    ip = idup(p->fs->cwd);
    release(&p->fs->lock);
  }

  while ((path = skipelem(path, name)) != 0) {
    ilock(ip);
    if (ip->type != T_DIR) {
      iunlockput(ip);
      return 0;
    }
    if (ip->nlink == 0) {
      iunlockput(ip);
      return 0;
    }
    if (nameiparent && *path == '\0') {
      // Stop one level early.
      iunlock(ip);
      return ip;
    }
    if ((next = dirlookup(ip, name, 0)) == 0) {
      iunlockput(ip);
      return 0;
    }
    iunlockput(ip);
    ip = next;
  }
  if (nameiparent) {
    iput(ip);
    return 0;
  }
  return ip;
}

struct inode *
namei(char *path)
{
  char name[DIRSIZ];
  return namex(path, 0, name);
}

struct inode *
nameiparent(char *path, char *name)
{
  return namex(path, 1, name);
}

int
native_statfs(struct native_space *space)
{
  memset(space,0,sizeof(*space));
  space->blocks=sb.nblocks;
  space->inodes=sb.ninodes-1;
  // Counts are coherent per buffer, like other live filesystem statistics;
  // another operation may allocate after a buffer is sampled.
  for(uint block=0;block<sb.size;) {
    struct buf *bp=bread(ROOTDEV,BBLOCK(block,sb));
    uint end=block+BPB;if(end>sb.size)end=sb.size;
    for(;block<end;block++)if(!(bp->data[(block%BPB)/8]&(1U<<(block%8))))space->free_blocks++;
    brelse(bp);
  }
  for(uint inum=1;inum<sb.ninodes;) {
    struct buf *bp=bread(ROOTDEV,IBLOCK(inum,sb));
    struct dinode *entries=(struct dinode *)bp->data;
    uint end=(inum/IPB+1)*IPB;if(end>sb.ninodes)end=sb.ninodes;
    for(;inum<end;inum++)if(!entries[inum%IPB].type)space->free_inodes++;
    brelse(bp);
  }
  return 0;
}

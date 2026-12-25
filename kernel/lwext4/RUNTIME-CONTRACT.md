# lwext4 B0 runtime contract

Status: implementation contract, pending A review. A superblock admission
helper and a callback based 512-byte block adapter now exist under `backend/`.
They are standalone, not linked into the kernel or registered as a filesystem.
No writable mount or guest block path has been implemented.

## Admission policy

Admission must inspect the on-disk superblock before calling the upstream mount
path. The upstream feature checker is not the admission policy: in particular,
it ignores `RECOVER` and `MMP`, and treats unknown read-only-compatible bits as
a request to force read-only. WHU-OS requires a clean, explicitly approved
feature set for writable use.

| On-disk property | Initial policy | Reason / condition to change |
| --- | --- | --- |
| Revision 0, no feature bits outside the table below | Reject for writable use pending fixture coverage | Legacy format not yet exercised by the backend suite. |
| `FILETYPE`, `EXTENTS` incompat bits | Allowed by the helper and exercised by the private image | Typed directory traversal/mutation and multi-megabyte extent-backed files pass; this remains a backend profile, not a product mount policy. |
| `META_BG`, `FLEX_BG`, `64BIT` incompat bits | Reject | Not needed by the first 160 MiB private fixture; no backend operation evidence. |
| `RECOVER` incompat bit or any journal `HAS_JOURNAL` compat bit | Reject | Journal replay and crash recovery are not implemented or promised. A clean journaled filesystem is also rejected. |
| `MMP`, compression, journal device, EA inode, dirdata, metadata checksum seed, largedir, inline data, or any unknown incompat bit | Reject | No WHU-OS runtime evidence. Do not rely on lwext4's ignored-feature behavior. |
| `SPARSE_SUPER`, `LARGE_FILE`, `EXTRA_ISIZE` ro-compat bits | Allowed by the helper and exercised by the private image | Private image validates large files and inode extra-time read/write after unmount/remount; xattr behavior remains disabled independently. |
| `GDT_CSUM`, `DIR_NLINK`, `HUGE_FILE` ro-compat bits | Reject | Not needed by the first private fixture; no backend operation evidence. |
| `METADATA_CSUM`, quota, bigalloc, btree-dir, or any unknown ro-compat bit | Reject | No complete read/write validation. Never silently downgrade to writable. |
| `DIR_INDEX` compat bit | Reject; the admission test verifies the bit cannot reach writable mount | The private image does not need indexed directories; ordinary directory mutation does not establish indexed-directory correctness. |
| `EXT_ATTR`, resize inode, dir preallocation, imagic inode compat bits | Reject; `EXT_ATTR` rejection is covered by admission test | Xattr code being compiled is not equivalent to xattr semantics being supported. |
| `ERROR_FS` state, `RECOVER` state, non-clean state, or inconsistent geometry | Reject | No repair, replay, or dirty-image recovery guarantee. |

The current helper allows revision 1, no compatible bits, incompat bits limited
to `FILETYPE|EXTENTS`, and ro-compat bits limited to
`SPARSE_SUPER|LARGE_FILE|EXTRA_ISIZE`.
This is an admission ceiling, not yet an enabled production profile: the B1
private image exercises the admitted profile and reopens it after clean unmount,
but A has not linked the helper into a writable mount caller. Every unknown bit rejects. Compiling journal, xattr, and extent sources
does not change this policy. The helper also checks clean state, orphan/error
counters, basic block geometry, and that the declared volume fits the device.
It requires the ext4 inode size to fit the pinned `struct ext4_inode` copy
performed by `ext4_raw_inode_fill()`; smaller or non-four-byte-aligned inode
sizes are rejected before mount.

## Resource contract

- All lwext4 dynamic allocations must use the WHU allocator in `backend/alloc.c`.
  It owns one 512 KiB global arena and permits one active writable mount until
  a per-mount ownership model exists. A single request is capped at 128 KiB;
  exceeding either bound returns null. The allocator must
  reject `size == 0` consistently, reject `calloc(n, size)` when multiplication
  overflows `size_t`, zero all successful calloc bytes, return null on OOM, and
  release only adapter-owned allocations. No allocation or free may panic.
  `whu_lwext4_allocator_init()` returns `0` once and `-1` on a repeated call;
  a repeated call must leave every live allocation and free-list link intact.
- Allocator metadata and dynamic lwext4 cache allocations consume this arena.
  The fixed limits are conservative initial resource bounds, not measured
  workload requirements. Increase them only with fixture and memory evidence.
- Current upstream block cache configuration is eight logical blocks. Its byte
  cost is `8 * ext4_block_size`, plus eight cache descriptors and the physical
  bounce buffer (`ph_bsize`). This is a configuration fact, not a whole-mount
  memory bound. Reject unsupported block sizes before allocating the cache.
- Failed mount/open must unwind in reverse acquisition order. No partial mount,
  device registration, object pin, cache buffer, or allocator charge may leak.

## Block, error, and sync contract

- WHU-OS device requests are in 512-byte sectors. The standalone adapter in
  `backend/blockdev.c` enforces that physical sector size, request range,
  nonzero count, and exact-completion callback contract. It maps any device
  callback failure to lwext4 `EIO`; the device-specific callback remains
  responsible for detecting short transfers. lwext4 physical block IDs and
  counts use `bdif->ph_bsize`; validate nonzero block size/count, sector
  alignment, `id + count` overflow, device capacity, and byte multiplication
  before conversion. For the initial adapter require `ph_bsize == 512`; supporting
  another size needs an explicitly tested conversion path. A failed callback
  is retried once with the same buffer and sector range, but the adapter still
  returns `EIO` and records it. If that retry fails, up to one 4 KiB sector
  group (the maximum admitted ext4 block) is retained for sync retry. Sync
  retries the retained group before flushing lwext4's cache; a recovered write
  error is reported once, and a later complete cache/device flush may succeed.
- Block `bread`/`bwrite` callbacks return lwext4's status code, never a byte
  count. Success means every requested block completed. A short device transfer
  is an I/O error; a write may have changed a prefix and must report failure.
- File ReadAt/WriteAt interfaces use kernel buffers, 64-bit offsets, and a
  documented maximum request. Return a byte count (including valid short I/O)
  or a negative Linux errno. Zero length succeeds with zero; offset/length
  overflow is rejected; EOF reads return zero. They never mutate an OFD offset
  or access a user pointer. For a nonempty write, if lwext4 reports success but
  completes zero bytes, return `-ENOSPC`; a positive partial write remains a
  short byte count.
- All path operations use `whu_lwext4_path_validate`: paths stay beneath the
  configured mount root, reject `..` and internal orphan names, and limit each
  component to 254 bytes. The pinned `ext4_path_check` scans at most 255 bytes
  including the component terminator; longer names fail with
  `-ENAMETOOLONG` before entering the library. Public VFS resolves symlink
  components with lookup/readlink; `ext4_fopen2` does not follow them itself.
- Current `fileops.c` caps one request at 256 KiB and each file's end position
  at the smaller of the volume byte size and `UINT32_MAX * block_size`, matching
  the pinned library's 32-bit logical block index. Sparse gaps and truncate
  growth are materialized as zero writes in 4 KiB chunks because the pinned
  `ext4_ftruncate()` silently leaves a larger requested size unchanged.
- `append()` refreshes inode size and writes at EOF while holding the same
  volume sleep lock, so append calls through separate open handles on this
  initial single-volume backend are serialized. `WriteAt()` remains positional.
  No per-inode parallel append or fairness guarantee exists until the B2 shared
  object lock is implemented.
- Translate each upstream positive error using a reviewed explicit mapping
  table. Unknown library errors become `-EIO`; do not negate an arbitrary value
  or leak lwext4's error namespace to Linux callers.
- `namespace.statfs()` returns ext4 block counts in filesystem-block units;
  `block_size` is bytes per filesystem block. File and free-file counts are
  inode counts. The public layer computes byte totals with checked arithmetic
  and maps these backend fields to its own statfs ABI.
- `namespace.chown_inode()` takes the inode number from the locked namespace
  lookup or the pinned open object. It writes 32-bit Linux UID/GID, mode and
  ctime through one dirty inode reference under the volume lock. Each
  `UINT32_MAX` ID preserves the corresponding field. On non-directories the
  operation clears SUID and clears SGID when group execute is set. Inodes with
  no extra ctime field retain whole-second precision through 2038.
- `namespace.chmod_inode()` uses the same locked inode and ctime update, accepts
  mode bits 00000–07777, and preserves the inode type, UID, and GID. Mode bits
  outside this mask return `EINVAL` before touching the inode.
- A real open directory handle still prevents `rmdir` with `EBUSY`. A cwd by
  itself allows removal of an empty directory. The public namespace records the
  removed inode in all affected cwd contexts, including a directory displaced by
  rename. Relative lookup and getcwd return `ENOENT` until an absolute chdir.
  The detached cwd keeps the mount busy. A replaced directory descriptor
  still enumerates its open inode and rejects relative lookup of the replacement.
- `namespace.stat_path()` and `stat_open()` decode ext4 `*_time_extra` fields when the inode's
  `extra_isize` covers each field. `namespace.set_times()` uses the local
  `ext4_times_set_full()` extension, which validates all six values before
  acquiring an inode reference. It writes signed low seconds and a little-endian
  extra word `(nsec << 2) | epoch` under the mount lock and inode transaction, and
  returns `ENOTSUP` if the inode does not reserve all three extra words.
  Supported Unix seconds range from −2,147,483,648 to 15,032,385,535
  inclusive. Out-of-range seconds or nanoseconds at or above 1,000,000,000
  return `EINVAL` before the write. The original private time fixtures used
  the reverse bit layout. Those images have no format marker distinguishing
  that layout from valid ext4 data. This change performs no disk migration.
- The WHU sector adapter exposes a device flush callback. lwext4's upstream
  block-device interface has no flush hook, so the backend must call
  `ext4_cache_flush(mount_path)` first and then the WHU flush callback. `fsync`
  may succeed only after dirty file data and required metadata have been written,
  both calls succeeded, and the device has completed them. A writable adapter
  or sector slice without a flush callback is rejected during initialization.
  No power-loss atomicity is promised.

## Upstream behavior that the adapter must account for

- `ext4_fs_check_features()` can force an unsupported ro-compat filesystem to
  read-only and explicitly ignores `RECOVER`/`MMP`; the WHU admission helper
  must run before `ext4_mount()` and reject those bits itself.
- Writable `ext4_fs_init()` changes the superblock state to error/dirty and
  increments the mount count; `ext4_fs_fini()` writes the clean state. A failed
  or interrupted session can therefore leave a dirty image. WHU-OS rejects it
  on the next mount; it does not replay the journal or repair the image.
- `ext4_file` stores mount pointer, inode number, flags, cached size and file
  position. `ext4_fclose()` clears those fields; it does not keep an inode alive
  or maintain an open count. `ext4_fremove()` can free an inode after its last
  directory link is removed. `namespace.c` preserves an open inode by renaming
  the unlinked name to a reserved orphan path; the public readdir wrapper hides
  that path and final object put removes it. The next successful mount deletes
  leftover `.whu-orphan-*` directory entries, because the in-memory object
  table did not survive the crash. The public name that a rename was going to
  restore lived only in that table, so recovery removes the hidden entry and
  does not put the old name back. A dirty superblock is still rejected; this
  sweep is not journal replay.
- `ext4_fseek()` refuses positions beyond the handle's current EOF. B3
  positional I/O must serialize a save/set/call/restore sequence and must not
  use `ext4_fseek()` to represent a sparse write position.
- `ext4_ftruncate()` only changes size when shrinking; when asked to grow it
  returns success without growing. B3 must implement extension by writing
  zeroes from old EOF to requested EOF in bounded chunks and report the first
  actual error; it must never report a larger size than lwext4 persisted.
- Under a full private image, the pinned `ext4_fwrite()` can return `EOK` with
  zero bytes written. WHU must treat that as `ENOSPC`; the host image confirms
  the error after exhausting free blocks and confirms allocation resumes after
  unlinking the filler file.
- The library block cache has eight logical entries in this configuration and
  can be switched into write-back mode inside operations. A successful file
  write is therefore not by itself proof of media persistence.
- The pinned `ext4_bcache_free()` immediate-write path calls
  `ext4_block_flush_buf()` without checking its return value. A device error can
  therefore disappear from `ext4_fwrite()` and normal cache flush. WHU latches
  each error in the sector adapter and retries the same idempotent write once
  while the source buffer remains live. If that retry also fails, one 4 KiB
  sector group is copied to bounded adapter storage. Volume sync retries it
  before flushing the lwext4 cache, reports the recovered write error once,
  and requires a later cache/device flush before succeeding. A second
  retained group that still cannot be written when another block-write request
  arrives cannot safely be replaced by a second group; the adapter latches a
  fatal error and sync fails until reinitialization.

## Lock and callback contract

- lwext4's mount lock is a sleep lock. It may be held across block I/O because
  device completion can sleep. Never hold a spinlock while invoking lwext4,
  allocating/freeing memory, waiting for device I/O, or dropping a final object
  reference.
- Initial serialization order is mount operation lock, lwext4 mount lock, then
  block-device I/O lock. Code must not acquire an earlier lock while holding a
  later one. The lwext4 mount-lock callback must be recursive for the same
  task/PCB: nested acquisition increments depth and only the outermost release
  unlocks the underlying sleep lock. A sleeping owner is identified by task/PCB,
  never CPU number. The short owner/depth bookkeeping critical section may use a
  spinlock, but it must release that spinlock before it waits for the sleep lock.
  The block callback must not re-enter lwext4 or acquire the mount operation
  lock.
- Current `backend/object.c` uses 128 pointer slots protected by the single
  volume sleep lock. Its key is `(volume generation, inode number)`; multiple
  open handles to a hard-link alias or renamed path share one object record.
  The table returns `-EMFILE` when all slots are used and `-ENOMEM` on record
  allocation failure. Orphan-path lifetime is implemented for unlink with
  active object refs. `namespace.c` currently exposes real nlink and blocks in
  stat. `object.c` also counts writable opens, exec pins and up to 16 distinct
  mapping ranges; executable pins reject writable opens and shared-writable
  mappings, and shrinking truncate rejects a mapped range that would be cut.
  These host-tested rules are not yet connected to exec or VMA consumers. The final put
  removes the record and frees its adapter allocation after dropping its
  volume-lock level, but may still run under an outer recursively held volume
  lock.
- Each current file handle has its own reference count and contributes one to
  `volume.open_handles`; each distinct object contributes one to
  `volume.live_objects`. `volume_unmount()` returns `-EBUSY` until both counts
  are zero. Handles share the object record, and namespace unlink preserves
  their inode until final put.
- `whu_lwext4_dir_open()` holds the directory's object reference and one
  `volume.open_handles` slot. Its cursor continues against the same inode after
  the directory path is renamed. `rmdir()` returns `-EBUSY` while this directory
  handle remains open; close releases both references.
- Never hold backend locks across user copies. Consumers copy user data into or
  out of kernel buffers before/after backend I/O.
- The adapter cannot invoke a sleeping lock from interrupt context. All
  lwext4 operations and callbacks are process-context only.

## B0 evidence and open items

Pinned-source hashes, license records, and the offline RV/LA build remain as
documented in [README.md](README.md). Admission and block callback boundary
tests are available through `scripts/test-lwext4-admission.sh`. This contract
still requires A review. Host private-image fileops/object identity/metadata/
mapping-reference and rename replacement/flag tests plus read-only
`e2fsck -fn` are recorded in the README. Kernel lock initialization/wiring,
real guest block tests, symlink path-follow behavior, rename compensation
failure injection, and actual exec/VMA/page-cache integration remain open.
The backend page-source API zeroes the final partial page, returns `-ENXIO`
when a requested page starts at/after EOF, and permits writeback only through
a pinned shared-writable range and writable handle. It does not own dirty bits,
COW, page locks, PTEs, or SIGBUS dispatch.
Host-image results and real guest block results remain separate gates.

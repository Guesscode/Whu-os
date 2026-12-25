// Long-term locks for processes
struct sleeplock {
  uint locked;        // Is the lock held?
  ushort wake_pending; // At least one registration since the last broadcast.
  ushort waiters;       // Prepared waiters, protected by lk (including runnable).
  struct spinlock lk; // spinlock protecting this sleep lock

  // For debugging:
  char *name; // Name of lock.
  uint64 owner_cookie; // Stable task identity, independent of visible TID.
};

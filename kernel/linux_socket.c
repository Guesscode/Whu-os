// IPv4 loopback transport. Ports and endpoint queues belong to this guest.
#include "types.h"
#include "arch.h"
#include "param.h"
#include "defs.h"
#include "spinlock.h"
#include "sleeplock.h"
#include "proc.h"
#include "fs.h"
#include "file.h"
#include "linux_mmap.h"
#include "linux_poll.h"
#include "linux_signal.h"
#include "linux_socket.h"
#include "boot/boot.h"
#include "page.h"

enum {
  AF_UNSPEC = 0, AF_UNIX = 1, AF_INET = 2, AF_MAX = 46,
  SOCK_STREAM = 1, SOCK_DGRAM = 2, SOCK_RAW = 3,
  SOCK_MAX = 11, SOCK_TYPE_MASK = 15,
  IPPROTO_IP = 0, IPPROTO_TCP = 6, IPPROTO_UDP = 17, IPPROTO_UDPLITE = 136,
  IPPROTO_MAX = 263,
  SOCK_NONBLOCK = 0x800, SOCK_CLOEXEC = 0x80000,
  MSG_PEEK = 2, MSG_TRUNC = 0x20, MSG_DONTWAIT = 0x40,
  MSG_WAITALL = 0x100, MSG_NOSIGNAL = 0x4000,
  MSG_OOB = 1, MSG_ERRQUEUE = 0x2000,
  MSG_WAITFORONE = 0x10000, MSG_CMSG_CLOEXEC = 0x40000000,
  SOCKET_BATCH_EXPIRED = -62,
  SOL_SOCKET = 1, SO_REUSEADDR = 2, SO_TYPE = 3, SO_ERROR = 4,
  SO_SNDBUF = 7, SO_RCVBUF = 8, SO_OOBINLINE = 10,
  TCP_NODELAY = 1, TCP_MAXSEG = 2, TCP_INFO = 11, TCP_CONGESTION = 13,
  SO_PEERCRED = 17, SO_RCVTIMEO_OLD = 20, SO_SNDTIMEO_OLD = 21,
  SO_PROTOCOL = 38, SO_DOMAIN = 39, SO_RCVTIMEO_NEW = 66, SO_SNDTIMEO_NEW = 67,
  UNIX_DGRAM_QUEUE_LIMIT = 32, UDP_QUEUE_LIMIT = 64, UDP_BYTES_LIMIT = 256 * 1024,
  UDP_DEFAULT_RCVBUF = 2 * 1024 * 1024,
  UNIX_DGRAM_OVERHEAD = 32,
  STREAM_LIMIT = 64 * 1024, IPV4_TCP_DEFAULT_WINDOW = 1024 * 1024,
  STREAM_INLINE = 256,
  STREAM_ORDER = 2, STREAM_PAGES = 1 << STREAM_ORDER,
  STREAM_BLOCK = STREAM_PAGES * PGSIZE,
  LOOPBACK_MSS = 32768,
  BACKLOG_LIMIT = 32, EPHEMERAL_FIRST = 32768, EPHEMERAL_LAST = 60999,
  UNIX_PATH_MAX = 108, SOCKADDR_STORAGE_SIZE = 128,
};
#define LOCAL_ADDRESS 0x7f000001U
#define READ_EVENTS (LINUX_POLLIN | LINUX_POLLRDNORM)
#define WRITE_EVENTS (LINUX_POLLOUT | LINUX_POLLWRNORM)

struct inet_address {
  uint ip;
  ushort port;
};

struct sockaddr_in {
  ushort family;
  uchar port[2], ip[4], zero[8];
};

struct socket_time {
  long seconds, micros;
};

struct unix_address {
  ushort family;
  // A pathname occupying all of sun_path still gains a final NUL on output.
  char path[UNIX_PATH_MAX + 1];
};

struct unix_credentials {
  int pid;
  uint uid, gid;
};

static struct unix_credentials
unix_current_credentials(void)
{
  struct proc *p = myproc();
  return (struct unix_credentials){proc_tgid(p), p->uids.effective, p->gids.effective};
}

struct udp_packet {
  struct udp_packet *next;
  struct inet_address from;
  uint len, page_count;
  // The owner's header and tail page references live until the last queued
  // packet using them is released. Each packet owns its own first page.
  struct udp_packet *tail_owner;
  uint tail_users;
  // Small datagrams store bytes inline; larger ones store pointers to full pages.
  void *payload[];
};

#define UDP_INLINE_BYTES (PGSIZE - sizeof(struct udp_packet))

struct udp_pack_page {
  uint live_slots;
  _Alignas(uint64) char slots[];
};

enum {
  UDP_PACK_SLOTS = 2,
  UDP_PACK_MASK = (1U << UDP_PACK_SLOTS) - 1,
  UDP_PACK_STRIDE = ((PGSIZE - sizeof(struct udp_pack_page)) / UDP_PACK_SLOTS)
                    & ~(sizeof(uint64) - 1),
  UDP_PACK_PAYLOAD = UDP_PACK_STRIDE - sizeof(struct udp_packet),
};

struct linux_socket {
  struct linux_socket *next;
  struct inet_address local, remote;
  uint64 inode;
  int domain, type, owns_port, connected, listening, read_closed, write_closed, error;
  int reuse_address, nodelay, oob_inline;
  uint send_buffer, receive_buffer;
  struct socket_time receive_time, send_time;
  struct udp_packet *head, *tail;
  uint packets, bytes;
  uint udp_retry_after;
  struct linux_socket *peer, *pending_head, *pending_tail, *pending_next;
  struct linux_socket *connect_head, *connect_tail, *connect_next, *connecting_to;
  struct file *unix_pin;
  struct unix_address unix_local, unix_remote;
  struct unix_credentials unix_peer;
  uint pending_count, backlog;
  // Bit i owns all four pages in ring block i as a single allocation.
  uint64 stream_blocks;
  // One independent order-0 reference per snapshot slot. Never write
  // through a shared reference, even when the ring wraps mid-page.
  uint64 stream_shared[IPV4_TCP_DEFAULT_WINDOW / PGSIZE / 64];
  char *stream[STREAM_LIMIT / PGSIZE];
  uint stream_start, stream_count;
  uint stream_extra_slots;
  char *stream_extra[];
};

struct socket_sleeper {
  struct proc *proc;
  struct linux_socket *channel;
  struct socket_sleeper *next;
};

// Holds the registry, queues, peer pointers and blocking waiters. User copying
// uses the same non-sleeping copy path as pipes.
static struct {
  struct spinlock lock;
  struct linux_socket *sockets;
  struct socket_sleeper *sleepers[64];
  // One partially occupied page may serve the next short datagram.
  struct udp_pack_page *pack_page;
  uint next_port;
  uint64 next_inode;
} loopback;

_Static_assert(sizeof(struct sockaddr_in) == 16, "Linux sockaddr_in");
_Static_assert(sizeof(struct socket_time) == 16, "Linux socket timeout");
_Static_assert(2 * ((UDP_BYTES_LIMIT + PGSIZE - 1) / PGSIZE) <=
               UDP_INLINE_BYTES / sizeof(void *), "UDP page table and retired pages fit in header");
_Static_assert(__builtin_offsetof(struct udp_packet, payload) ==
               sizeof(struct udp_packet), "aligned UDP payload layout");
_Static_assert(__builtin_offsetof(struct udp_pack_page, slots) ==
               sizeof(struct udp_pack_page), "UDP packed slot alignment");
_Static_assert(sizeof(struct udp_pack_page) + UDP_PACK_STRIDE * UDP_PACK_SLOTS <= PGSIZE &&
               UDP_PACK_PAYLOAD > 0 && UDP_PACK_PAYLOAD < UDP_INLINE_BYTES,
               "two short UDP packets fit in one page");
_Static_assert(sizeof(struct unix_credentials) == 12, "Linux socket peer credentials");
_Static_assert(IPV4_TCP_DEFAULT_WINDOW >= STREAM_LIMIT, "IPv4 stream capacity");
_Static_assert(!(IPV4_TCP_DEFAULT_WINDOW & (IPV4_TCP_DEFAULT_WINDOW - 1)) &&
               !(STREAM_LIMIT & (STREAM_LIMIT - 1)), "stream rings need power-of-two capacity");
_Static_assert(STREAM_LIMIT % STREAM_BLOCK == 0 &&
               IPV4_TCP_DEFAULT_WINDOW % STREAM_BLOCK == 0 &&
               IPV4_TCP_DEFAULT_WINDOW / STREAM_BLOCK <= 64, "stream block bitmap");
_Static_assert(sizeof(struct linux_socket) +
               (IPV4_TCP_DEFAULT_WINDOW - STREAM_LIMIT) / PGSIZE * sizeof(char *) +
               STREAM_INLINE <= PGSIZE,
               "socket allocation");

static uint
stream_capacity(const struct linux_socket *s)
{
  return s->domain == AF_INET ? IPV4_TCP_DEFAULT_WINDOW : STREAM_LIMIT;
}

static char **
stream_slot(struct linux_socket *s, uint offset)
{
  uint index = offset / PGSIZE;
  if (index < NELEM(s->stream)) return &s->stream[index];
  index -= NELEM(s->stream);
  while (s->stream_extra_slots <= index)
    s->stream_extra[s->stream_extra_slots++] = 0;
  return &s->stream_extra[index];
}

// Leave the two first-page allocations out of connect for short exchanges.
// The last bytes of this endpoint's page never overlap a lazy slot pointer.
// Before promotion the queue is linear. Draining it resets stream_start.
static char *
stream_inline(struct linux_socket *s)
{
  return (char *)s + PGSIZE - STREAM_INLINE;
}

// Called with the endpoint lock held and the current slot still empty.
// Never replace a populated slot. A block may start at the first slot.
// Each aligned block lies entirely in stream[] or entirely in stream_extra[].
static char *
stream_grow(struct linux_socket *s, uint end, uint count, char **slot)
{
  if (s->domain == AF_INET && count >= STREAM_BLOCK && end % STREAM_BLOCK == 0) {
    // Initialize the lazy tail before inspecting any later page pointers.
    stream_slot(s, end + STREAM_BLOCK - PGSIZE);
    uint i = 1;
    while (i < STREAM_PAGES && !slot[i]) i++;
    void *base;
    if (i == STREAM_PAGES && page_alloc(STREAM_ORDER, 0, &base) == 0) {
      for (i = 0; i < STREAM_PAGES; i++)
        slot[i] = (char *)base + i * PGSIZE;
      s->stream_blocks |= 1UL << (end / STREAM_BLOCK);
      return slot[0];
    }
  }
  *slot = kalloc();
  return *slot;
}

void
linux_socket_init(void)
{
  initlock(&loopback.lock, "IPv4 loopback");
  loopback.next_port = EPHEMERAL_FIRST;
}

// IPv4 packets are routed only to the always-present loopback interface.
enum {
  LOOPBACK_INDEX = 1, IF_NAME_SIZE = 16,
  SIOCGIFNAME = 0x8910, SIOCGIFCONF = 0x8912, SIOCGIFFLAGS = 0x8913,
  SIOCGIFADDR = 0x8915, SIOCGIFNETMASK = 0x891b, SIOCGIFINDEX = 0x8933,
};
struct interface_request {
  char name[IF_NAME_SIZE];
  union { int index; short flags; struct sockaddr_in address; char storage[24]; } value;
};
struct interface_list { int bytes, pad; uint64 buffer; };
_Static_assert(sizeof(struct interface_request) == 40 && sizeof(struct interface_list) == 16,
               "Linux LP64 ifreq and ifconf");

int
linux_socket_ioctl(uint request, uint64 address)
{
  struct proc *p = myproc();
  struct interface_request row = {.name = "lo"};
  struct sockaddr_in loop = {.family = AF_INET, .ip = {127, 0, 0, 1}};
  if (request == SIOCGIFCONF) {
    struct interface_list list;
    if (copyin(p->mm->root, p->mm->sz, (char *)&list, address, sizeof(list)) < 0) return -14;
    int bytes = sizeof(row);
    if (list.buffer) {
      if (list.bytes < bytes) bytes = 0;
      row.value.address = loop;
      if (bytes && copyout(p->mm->root, p->mm->sz, list.buffer, (char *)&row, bytes) < 0) return -14;
    }
    return copyout(p->mm->root, p->mm->sz, address, (char *)&bytes, sizeof(bytes)) < 0 ? -14 : 0;
  }
  if (request != SIOCGIFNAME && request != SIOCGIFINDEX && request != SIOCGIFFLAGS &&
      request != SIOCGIFADDR && request != SIOCGIFNETMASK) return -25;
  if (copyin(p->mm->root, p->mm->sz, (char *)&row, address, sizeof(row)) < 0) return -14;
  if (request == SIOCGIFNAME) {
    if (row.value.index != LOOPBACK_INDEX) return -19;
    safestrcpy(row.name, "lo", sizeof(row.name));
  } else {
    if (strncmp(row.name, "lo", IF_NAME_SIZE)) return -19;
    switch (request) {
    case SIOCGIFINDEX: row.value.index = LOOPBACK_INDEX; break;
    case SIOCGIFFLAGS: row.value.flags = 0x1 | 0x8 | 0x40; break; // UP, LOOPBACK, RUNNING
    case SIOCGIFADDR: row.value.address = loop; break;
    case SIOCGIFNETMASK: row.value.address = (struct sockaddr_in){.family = AF_INET, .ip = {255}}; break;
    }
  }
  return copyout(p->mm->root, p->mm->sz, address, (char *)&row, sizeof(row)) < 0 ? -14 : 0;
}

static int
local_ip(uint ip)
{
  return (ip >> 24) == 127;
}

static int
port_matches(struct linux_socket *s, int type, struct inet_address addr)
{
  return s->type == type && s->owns_port && s->local.port == addr.port &&
         (!addr.ip || !s->local.ip || s->local.ip == addr.ip);
}

static int
port_busy(struct linux_socket *s, struct inet_address addr, int reuse)
{
  for (struct linux_socket *other = loopback.sockets; other; other = other->next) {
    if (other == s || !port_matches(other, s->type, addr)) continue;
    if (!reuse || !other->reuse_address || s->type == SOCK_STREAM)
      return 1;
  }
  return 0;
}

static struct linux_socket *
tcp_listener(struct inet_address addr)
{
  for (struct linux_socket *s = loopback.sockets; s; s = s->next)
    if (s->listening && port_matches(s, SOCK_STREAM, addr)) return s;
  return 0;
}

static struct linux_socket *
udp_destination(struct inet_address addr, struct inet_address from)
{
  struct linux_socket *fallback = 0;
  for (struct linux_socket *s = loopback.sockets; s; s = s->next) {
    if (!port_matches(s, SOCK_DGRAM, addr)) continue;
    if (s->connected) {
      if (s->remote.ip == from.ip && s->remote.port == from.port) return s;
    } else if (!fallback || (!fallback->local.ip && s->local.ip)) {
      fallback = s;
    }
  }
  return fallback;
}

static int
bind_port(struct linux_socket *s, struct inet_address addr)
{
  if (s->owns_port || s->listening || s->connected) return -22;
  if (addr.ip && !local_ip(addr.ip)) return -99;
  if (addr.port) {
    if (port_busy(s, addr, s->reuse_address)) return -98;
  } else {
    for (uint attempts = 0; attempts <= EPHEMERAL_LAST - EPHEMERAL_FIRST; attempts++) {
      addr.port = loopback.next_port++;
      if (loopback.next_port > EPHEMERAL_LAST) loopback.next_port = EPHEMERAL_FIRST;
      if (!port_busy(s, addr, 0)) goto available;
    }
    return -98;
  }
available:
  s->local = addr;
  s->owns_port = 1;
  return 0;
}

static int
read_address(uint64 address, uint len, struct inet_address *result, int *family)
{
  struct proc *p = myproc();
  struct sockaddr_in input;
  ushort kind;
  if (len < sizeof(kind)) return -22;
  if (copyin(p->mm->root, p->mm->sz, (char *)&kind, address, sizeof(kind)) < 0)
    return -14;
  *family = kind;
  if (kind == AF_UNSPEC) return 0;
  if (kind != AF_INET) return -97;
  if (len < sizeof(input)) return -22;
  if (copyin(p->mm->root, p->mm->sz, (char *)&input, address, sizeof(input)) < 0)
    return -14;
  result->port = ((uint)input.port[0] << 8) | input.port[1];
  result->ip = ((uint)input.ip[0] << 24) | ((uint)input.ip[1] << 16) |
               ((uint)input.ip[2] << 8) | input.ip[3];
  return 0;
}

static int
copy_socket_value(uint64 address, uint64 length, const void *value,
                  int size, int report_full_size)
{
  struct proc *p = myproc();
  int offered;
  if (copyin(p->mm->root, p->mm->sz, (char *)&offered, length, sizeof(offered)) < 0)
    return -14;
  if (offered < 0) return -22;
  int count = offered < size ? offered : size;
  int actual = report_full_size ? size : count;
  if (copyout(p->mm->root, p->mm->sz, address, (char *)value, count) < 0 ||
      copyout(p->mm->root, p->mm->sz, length, (char *)&actual, sizeof(actual)) < 0)
    return -14;
  return 0;
}

static int
write_address(uint64 address, uint64 length, struct inet_address value)
{
  if (!address) return 0;
  struct sockaddr_in output = { .family = AF_INET,
    .port = {value.port >> 8, value.port},
    .ip = {value.ip >> 24, value.ip >> 16, value.ip >> 8, value.ip} };
  return copy_socket_value(address, length, &output, sizeof(output), 1);
}

static struct udp_packet *
alloc_packet(uint len)
{
  if (len > UDP_PACK_PAYLOAD) return (void *)kalloc();
  struct udp_pack_page *page = loopback.pack_page;
  if (!page) {
    page = kalloc();
    if (!page) return 0;
    page->live_slots = 0;
  }
  uint slot = (page->live_slots & 1U) != 0;
  page->live_slots |= 1U << slot;
  loopback.pack_page = page->live_slots == UDP_PACK_MASK ? 0 : page;
  return (void *)(page->slots + slot * UDP_PACK_STRIDE);
}

static int
read_unix_address(uint64 address, int length, struct unix_address *name)
{
  if (length < (int)sizeof(name->family) || length > (int)sizeof(name->family) + UNIX_PATH_MAX)
    return -22;
  struct proc *p = myproc();
  memset(name, 0, sizeof(*name));
  linux_mmap_prepare_user(p, address, length, 1);
  return copyin(p->mm->root, p->mm->sz, (char *)name, address, length) < 0 ? -14 : 0;
}

static int
write_unix_address(uint64 address, uint64 length, const struct unix_address *name)
{
  if (!address) return 0;
  struct unix_address value = *name;
  value.family = AF_UNIX;
  int size = sizeof(value.family);
  if (value.path[0]) size += strlen(value.path) + 1;
  return copy_socket_value(address, length, &value, size, 1);
}

static void
free_packet(struct udp_packet *packet)
{
  struct udp_packet *owner = packet->tail_owner;
  if (owner) {
    kfree(packet->payload[0]);
    if (packet != owner) kfree(packet);
    if (!owner->tail_users) panic("UDP snapshot reference");
    if (--owner->tail_users == 0) {
      for (uint i = 1; i < owner->page_count; i++) kfree(owner->payload[i]);
      kfree(owner);
    }
    return;
  }
  if (packet->page_count) {
    page_batch_free(packet->payload, packet->page_count);
  }
  uint64 address = (uint64)packet;
  uint64 base = PGROUNDDOWN(address);
  if (address == base) {
    kfree(packet);
    return;
  }
  // A whole-page packet starts at its page base. A packed packet starts at
  // one of the two used slots after the page header.
  struct udp_pack_page *page = (void *)base;
  uint slot = ((char *)packet - page->slots) / UDP_PACK_STRIDE;
  uint bit = 1U << slot;
  if (!(page->live_slots & bit)) panic("free UDP slot");
  page->live_slots &= ~bit;
  if (!page->live_slots) {
    if (loopback.pack_page == page) loopback.pack_page = 0;
    kfree(page);
  } else if (!loopback.pack_page) {
    loopback.pack_page = page;
  }
}

// A datagram socket never uses the reserved stream storage. Only
// its first queued packet can live here, until consumption or close.
_Static_assert(STREAM_INLINE >= sizeof(struct udp_packet) &&
               (PGSIZE - STREAM_INLINE) % _Alignof(struct udp_packet) == 0,
               "inline datagram alignment");
static struct udp_packet *
endpoint_packet(struct linux_socket *s)
{
  return (void *)stream_inline(s);
}

static void
release_queued_packet(struct linux_socket *s, struct udp_packet *packet)
{
  if (packet != endpoint_packet(s)) free_packet(packet);
}

static void
discard_packets(struct linux_socket *s)
{
  while (s->head) {
    struct udp_packet *packet = s->head;
    s->head = packet->next;
    release_queued_packet(s, packet);
  }
  s->tail = 0;
  s->packets = s->bytes = 0;
}

static struct linux_socket *
new_socket(int domain, int type)
{
  struct linux_socket *s = (void *)kalloc();
  if (!s) return 0;
  memset(s, 0, sizeof(*s));
  s->domain = domain;
  s->type = type;
  uint buffer = UDP_BYTES_LIMIT;
  if (type == SOCK_STREAM)
    buffer = domain == AF_INET ? IPV4_TCP_DEFAULT_WINDOW : PGSIZE;
  s->send_buffer = buffer;
  s->receive_buffer = domain == AF_INET && type == SOCK_DGRAM ?
                      UDP_DEFAULT_RCVBUF : buffer;
  s->inode = ++loopback.next_inode;
  s->next = loopback.sockets;
  loopback.sockets = s;
  return s;
}

static void
unlink_connect_waiter(struct linux_socket *s)
{
  struct linux_socket *listener = s->connecting_to;
  struct linux_socket *previous = 0, *scan = listener->connect_head;
  while (scan && scan != s) {
    previous = scan;
    scan = scan->connect_next;
  }
  if (!scan) panic("unknown connecting socket");
  if (previous) previous->connect_next = s->connect_next;
  else listener->connect_head = s->connect_next;
  if (listener->connect_tail == s) listener->connect_tail = previous;
  s->connect_next = s->connecting_to = 0;
}

// Channels are page-allocated socket addresses. A waiter borrows the
// address, never the lifetime of the object. Keep the lists in the
// registry, not in endpoints which can disappear before cancellation.
static struct socket_sleeper **
socket_wait_bucket(struct linux_socket *channel)
{
  return &loopback.sleepers[((uint64)channel / PGSIZE) % NELEM(loopback.sleepers)];
}

static void
socket_notify(struct linux_socket *s)
{
  for (struct socket_sleeper *waiter = *socket_wait_bucket(s); waiter; waiter = waiter->next)
    if (waiter->channel == s) proc_wake_on(waiter->proc, s);
  linux_poll_notify();
}

static void
close_endpoint(struct linux_socket *s)
{
  if (s->unix_pin) panic("closing pinned UNIX socket under spinlock");
  struct linux_socket **link = &loopback.sockets;
  while (*link && *link != s) link = &(*link)->next;
  if (!*link) panic("unknown socket");
  *link = s->next;
  if (s->connecting_to) unlink_connect_waiter(s);
  while (s->connect_head) {
    struct linux_socket *client = s->connect_head;
    unlink_connect_waiter(client);
    client->error = 111;
    socket_notify(client);
  }
  if (s->peer) {
    s->peer->peer = 0;
    if (s->stream_count) s->peer->error = 104;
    socket_notify(s->peer);
  }
  while (s->pending_head) {
    struct linux_socket *pending = s->pending_head;
    s->pending_head = pending->pending_next;
    if (pending->peer) pending->peer->error = 104;
    close_endpoint(pending);
  }
  discard_packets(s);
  uint slots = NELEM(s->stream) + s->stream_extra_slots;
  for (uint index = 0; index < slots; ) {
    char *page = *stream_slot(s, index * PGSIZE);
    if (s->stream_blocks & (1UL << (index / STREAM_PAGES))) {
      if (page_free(page, STREAM_ORDER)) panic("socket stream block");
      index += STREAM_PAGES;
    } else {
      if (page) kfree(page);
      index++;
    }
  }
  socket_notify(s);
  kfree(s);
}

void
linux_socket_close(struct linux_socket *s)
{
  acquire(&loopback.lock);
  struct file *pin = s->unix_pin;
  s->unix_pin = 0;
  close_endpoint(s);
  release(&loopback.lock);
  if (pin) linux_unix_socket_put(pin);
}

uint64
linux_socket_inode(struct linux_socket *s)
{
  return s->inode;
}

static uint
stream_window(struct linux_socket *s)
{
  uint receive = s->peer ? s->peer->receive_buffer : s->receive_buffer;
  return s->send_buffer < receive ? s->send_buffer : receive;
}

// Anonymous UNIX pairs charge queued messages to their sender. The queue
// limit also bounds storage for empty messages.
static int
unix_datagram_room(struct linux_socket *sender, struct linux_socket *receiver, uint len)
{
  return receiver->packets < UNIX_DGRAM_QUEUE_LIMIT &&
    receiver->bytes + (receiver->packets + 1) * UNIX_DGRAM_OVERHEAD + len <= sender->send_buffer;
}

static int
socket_poll_events(struct linux_socket *s)
{
  int events = s->error ? LINUX_POLLERR : 0;
  if (s->type == SOCK_DGRAM) {
    if (s->head || s->read_closed) events |= READ_EVENTS;
    if (s->domain == AF_UNIX) {
      if (s->read_closed) events |= LINUX_POLLRDHUP;
      if (s->read_closed && s->write_closed) events |= LINUX_POLLHUP;
      if (s->write_closed || !s->peer || s->peer->read_closed ||
          unix_datagram_room(s, s->peer, 1)) events |= WRITE_EVENTS;
    } else if (!s->write_closed) {
      events |= WRITE_EVENTS;
    }
  } else if (s->listening) {
    if (s->pending_head) events |= READ_EVENTS;
  } else if (s->connected) {
    int eof = s->read_closed || !s->peer || s->peer->write_closed;
    if (s->stream_count || eof) events |= READ_EVENTS;
    if (eof) events |= LINUX_POLLRDHUP;
    if (!s->peer || (eof && s->write_closed)) events |= LINUX_POLLHUP;
    if (!s->peer || s->peer->stream_count < stream_window(s)) events |= WRITE_EVENTS;
  } else if (!s->connecting_to) {
    events |= WRITE_EVENTS | LINUX_POLLHUP;
  }
  return events;
}

int
linux_socket_poll(struct linux_socket *s)
{
  acquire(&loopback.lock);
  int events = socket_poll_events(s);
  release(&loopback.lock);
  return events;
}

// On one CPU neither close nor a socket state change can run during this
// bounded, nonblocking sample. All other file types use their pinned probes.
int
linux_socket_fd_events_irqoff(struct proc *p, int fd)
{
  if ((uint)fd >= NOFILE) return -1;
  struct file *f = p->files->ofile[fd];
  return f && f->type == FD_SOCKET && !f->path_only ? socket_poll_events(f->socket) : -1;
}

int
linux_socket_fd_events(struct proc *p, int fd)
{
  if (boot_info.cpu_count != 1) return -1;
  int enabled = arch_irq_save();
  int events = linux_socket_fd_events_irqoff(p, fd);
  if (enabled) intr_on();
  return events;
}

static struct file *
get_socket(int fd, int *error)
{
  struct file *file = proc_fdget(myproc(), fd);
  if (!file) {
    *error = -9;
    return 0;
  }
  if (file->type != FD_SOCKET) {
    fileclose(file);
    *error = -88;
    return 0;
  }
  return file;
}

static void advance_connections(struct linux_socket *listener);

static void
init_socket_file(struct file *file, struct linux_socket *s, int flags)
{
  file->type = FD_SOCKET;
  file->socket = s;
  file->synthetic_gid = myproc()->gids.filesystem;
  file->readable = file->writable = 1;
  file->status_flags = 2 | (flags & SOCK_NONBLOCK);
}

static int
attach_socket(struct file *file, struct linux_socket *s, int flags)
{
  init_socket_file(file, s, flags);
  int fd = fdalloc_from(file, 0, !!(flags & SOCK_CLOEXEC));
  if (fd < 0) file->type = FD_NONE;
  return fd < 0 ? -24 : fd;
}

uint64
sys_linux_socket(void)
{
  int family, flags, protocol;
  argint(0, &family); argint(1, &flags); argint(2, &protocol);
  int type = flags & SOCK_TYPE_MASK;
  if (family != AF_INET && family != AF_UNIX) return -97;
  if (flags & ~(SOCK_TYPE_MASK | SOCK_NONBLOCK | SOCK_CLOEXEC)) return -22;
  if (family == AF_INET && type == SOCK_RAW && !protocol) return -93;
  if (type != SOCK_DGRAM && type != SOCK_STREAM) return -94;
  int transport = type == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP;
  if (family == AF_UNIX) transport = AF_UNIX;
  if (protocol && protocol != transport) return -93;
  struct file *file = filealloc();
  if (!file) return -23;
  acquire(&loopback.lock);
  struct linux_socket *s = new_socket(family, type);
  int fd = s ? attach_socket(file, s, flags) : -12;
  if (s && fd < 0) close_endpoint(s);
  release(&loopback.lock);
  if (fd < 0) fileclose(file);
  return fd;
}

static int
socketpair_type_check(int family, int type, int protocol)
{
  if ((uint)family >= AF_MAX) return -97;
  if (type >= SOCK_MAX) return -22;
  if (family != AF_UNIX && family != AF_INET) return -97;
  if (family == AF_UNIX) {
    if (protocol && protocol != AF_UNIX) return -93;
    return (type == SOCK_STREAM || type == SOCK_DGRAM) ? 0 : -94;
  }
  if ((uint)protocol >= IPPROTO_MAX) return -22;
  if (type == SOCK_RAW && !protocol) return -93;
  if (type != SOCK_STREAM && type != SOCK_DGRAM) return -94;
  int transport = type == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP;
  return protocol && protocol != transport ? -93 : -95;
}

uint64
sys_linux_socketpair(void)
{
  int family, flags, protocol;
  uint64 address;
  argint(0, &family); argint(1, &flags); argint(2, &protocol);
  argaddr(3, &address);
  if (flags & ~(SOCK_TYPE_MASK | SOCK_NONBLOCK | SOCK_CLOEXEC)) return -22;

  // Linux reserves and copies the descriptor numbers before endpoint creation.
  struct proc *p = myproc();
  int fd[2];
  int error = proc_fdreserve_pair(p, fd);
  if (error) return error;
  if (copyout(p->mm->root, p->mm->sz, address, (char *)fd, sizeof(fd)) < 0) {
    error = -14;
    goto release_pair;
  }
  int type = flags & SOCK_TYPE_MASK;
  error = socketpair_type_check(family, type, protocol);
  if (error) goto release_pair;
  struct file *a = filealloc(), *b = a ? filealloc() : 0;
  if (!b) {
    if (a) fileclose(a);
    error = -23;
    goto release_pair;
  }
  acquire(&loopback.lock);
  struct linux_socket *first = new_socket(AF_UNIX, type);
  struct linux_socket *second = first ? new_socket(AF_UNIX, type) : 0;
  if (second) {
    first->peer = second;
    second->peer = first;
    first->connected = second->connected = 1;
    first->unix_peer = second->unix_peer = unix_current_credentials();
    init_socket_file(a, first, flags);
    init_socket_file(b, second, flags);
  } else {
    if (first) close_endpoint(first);
    error = -12;
  }
  release(&loopback.lock);
  if (error) {
    fileclose(a);
    fileclose(b);
    goto release_pair;
  }
  proc_fdpublish_pair(p, fd, a, b, !!(flags & SOCK_CLOEXEC));
  return 0;

release_pair:
  proc_fdrelease_pair(p, fd);
  return error;
}

static int
bind_unix_stream(struct linux_socket *s, uint64 address, int length)
{
  struct unix_address name;
  int result = read_unix_address(address, length, &name);
  if (result) return result;
  if (name.family != AF_UNIX || length == sizeof(name.family)) return -22;
  if (!name.path[0]) return -95;

  linux_namespace_lock();
  acquire(&loopback.lock);
  int bound = s->unix_pin != 0;
  release(&loopback.lock);
  if (bound) {
    linux_namespace_unlock();
    return -22;
  }

  struct file *pin = (void *)kalloc();
  if (!pin) {
    linux_namespace_unlock();
    return -12;
  }
  memset(pin, 0, sizeof(*pin));
  result = linux_unix_socket_create(name.path, pin);
  if (!result) {
    acquire(&loopback.lock);
    s->unix_pin = pin;
    s->unix_local = name;
    release(&loopback.lock);
  }
  linux_namespace_unlock();
  if (result) linux_unix_socket_put(pin);
  return result == -17 ? -98 : result;
}

uint64
sys_linux_bind(void)
{
  int fd, len, family, result;
  uint64 address;
  argint(0, &fd); argaddr(1, &address); argint(2, &len);
  struct file *file = get_socket(fd, &result);
  if (!file) return result;
  if (file->socket->domain != AF_INET) {
    result = file->socket->type == SOCK_STREAM ? bind_unix_stream(file->socket, address, len) : -95;
    fileclose(file);
    return result;
  }
  struct inet_address local;
  result = len < 0 ? -22 : read_address(address, len, &local, &family);
  if (!result && family != AF_INET) result = -97;
  if (!result && local.port && local.port < 1024 &&
      !(myproc()->caps.effective & LINUX_CAP_NET_BIND_SERVICE)) result = -13;
  if (!result) {
    acquire(&loopback.lock);
    result = bind_port(file->socket, local);
    release(&loopback.lock);
  }
  fileclose(file);
  return result;
}

static uint64
socket_deadline(uint64 now, uint64 seconds, uint64 nanoseconds)
{
  uint64 hz = clock_frequency();
  if (seconds > (~0UL - now) / hz) return ~0UL;
  uint64 whole = now + seconds * hz;
  uint64 fraction = clock_ns_to_ticks(nanoseconds);
  return fraction > ~0UL - whole ? ~0UL : whole + fraction;
}

// Preserve an SO_*TIMEO deadline across the kernel's exec checkpoint.
static int
socket_wait(struct linux_socket *channel, int nonblock, struct socket_time time,
             uint64 batch_end)
{
  if (nonblock) return -11;
  struct proc *p = myproc();
  struct linux_wait_restart *saved = &p->wait_restart;
  if (!saved->active) {
    saved->active = 1;
    saved->timed = time.seconds || time.micros;
    saved->nr = p->trapframe->a7;
    saved->start = saved->timed ? r_time() : 0;
    saved->sec = time.seconds;
    saved->nsec = time.micros * 1000;
  }
  if (saved->nr != p->trapframe->a7) panic("socket restart owner");

  uint64 deadline = batch_end;
  int expired = SOCKET_BATCH_EXPIRED;
  if (saved->timed) {
    uint64 option_end = socket_deadline(saved->start, saved->sec, saved->nsec);
    if (!deadline || option_end < deadline) {
      deadline = option_end;
      expired = -11;
    }
  }
  struct clock_waiter clock;
  int error = deadline ? boot_clock_wait_prepare(&clock, deadline, channel) : 0;
  if (error > 0) return expired;
  if (error < 0) return error;
  struct socket_sleeper **bucket = socket_wait_bucket(channel);
  struct socket_sleeper waiter = {.proc = p, .channel = channel, .next = *bucket};
  *bucket = &waiter;
  if (deadline) {
    release(&loopback.lock);
    boot_clock_rearm();
    sleep();
    boot_clock_wait_cancel(&clock);
    acquire(&loopback.lock);
  } else {
    error = sleep_interruptible_on(channel, &loopback.lock);
  }

  // The registration owns no endpoint reference. Its channel is only
  // compared as an address, so listener teardown can finish before we do.
  struct socket_sleeper **link = bucket;
  while (*link != &waiter) link = &(*link)->next;
  *link = waiter.next;
  return error == -4 ? -LINUX_ERESTARTSYS : error;
}

uint64
sys_linux_listen(void)
{
  int fd, backlog, result;
  argint(0, &fd); argint(1, &backlog);
  struct file *file = get_socket(fd, &result);
  if (!file) return result;
  acquire(&loopback.lock);
  struct linux_socket *s = file->socket;
  result = s->type != SOCK_STREAM ? -95 : (s->connected || s->connecting_to) ? -22 : 0;
  if (!result && s->domain == AF_UNIX && !s->unix_pin) result = -22;
  if (!result && s->domain == AF_INET && !s->owns_port) result = bind_port(s, (struct inet_address){0});
  if (!result) {
    if (s->domain == AF_UNIX) s->unix_peer = unix_current_credentials();
    s->listening = 1;
    s->backlog = (uint)backlog >= BACKLOG_LIMIT ? BACKLOG_LIMIT : (uint)backlog + 1;
    advance_connections(s);
    socket_notify(s);
  }
  release(&loopback.lock);
  fileclose(file);
  return result;
}

static int
establish_stream(struct linux_socket *s, struct linux_socket *listener,
                 struct inet_address remote, const struct unix_credentials *connector)
{
  struct linux_socket *peer = new_socket(s->domain, SOCK_STREAM);
  if (!peer) return -12;
  if (connector) {
    s->unix_remote = peer->unix_local = listener->unix_local;
    peer->unix_remote = s->unix_local;
    s->unix_peer = listener->unix_peer;
    peer->unix_peer = *connector;
  } else {
    if (!s->local.ip) s->local.ip = LOCAL_ADDRESS;
    s->remote = peer->local = remote;
    peer->remote = s->local;
  }
  peer->peer = s;
  s->peer = peer;
  s->connected = peer->connected = 1;
  s->error = 0;
  peer->receive_time = listener->receive_time;
  peer->send_time = listener->send_time;
  peer->send_buffer = listener->send_buffer;
  peer->receive_buffer = listener->receive_buffer;
  peer->nodelay = listener->nodelay;
  peer->oob_inline = listener->oob_inline;
  if (listener->pending_tail) listener->pending_tail->pending_next = peer;
  else listener->pending_head = peer;
  listener->pending_tail = peer;
  listener->pending_count++;
  socket_notify(listener);
  socket_notify(s);
  return 0;
}

static void
advance_connections(struct linux_socket *listener)
{
  while (listener->connect_head && listener->pending_count < listener->backlog) {
    struct linux_socket *client = listener->connect_head;
    unlink_connect_waiter(client);
    int result = establish_stream(client, listener, client->remote, 0);
    if (result) {
      client->error = -result;
      socket_notify(client);
    }
  }
}

static int
connect_stream(struct linux_socket *s, struct inet_address remote, int nonblock)
{
  for (;;) {
    if (s->connected) return -106;
    if (s->connecting_to) return -114;
    if (s->listening) return -22;
    struct linux_socket *listener = tcp_listener(remote);
    if (!listener) return -111;
    if (listener->pending_count < listener->backlog)
      return establish_stream(s, listener, remote, 0);
    if (nonblock) {
      s->remote = remote;
      s->error = 0;
      s->connecting_to = listener;
      if (listener->connect_tail) listener->connect_tail->connect_next = s;
      else listener->connect_head = s;
      listener->connect_tail = s;
      return -115;
    }
    int error = socket_wait(listener, 0, s->send_time, 0);
    if (error) return error;
  }
}

static struct linux_socket *
unix_bound_socket(const struct file *pin)
{
  for (struct linux_socket *s = loopback.sockets; s; s = s->next) {
    const struct file *bound = s->unix_pin;
    if (!bound || pin->type != bound->type) continue;
    if (pin->type == FD_INODE && pin->ip == bound->ip) return s;
    if (pin->type == FD_EXT4_RW && pin->rw_mount == bound->rw_mount &&
        pin->rw_stat.ino == bound->rw_stat.ino) return s;
  }
  return 0;
}

static int
connect_unix_stream(struct linux_socket *s, const struct file *pin, int nonblock)
{
  struct unix_credentials connector = unix_current_credentials();
  for (;;) {
    if (s->connected) return -106;
    if (s->listening) return -22;
    struct linux_socket *listener = unix_bound_socket(pin);
    if (!listener || !listener->listening) return -111;
    if (listener->pending_count < listener->backlog)
      return establish_stream(s, listener, (struct inet_address){0}, &connector);
    int error = socket_wait(listener, nonblock, s->send_time, 0);
    if (error) return error;
  }
}

static int
connect_unix(struct file *file, uint64 address, int length)
{
  struct unix_address name;
  int result = read_unix_address(address, length, &name);
  if (result) return result;

  struct linux_socket *s = file->socket;
  acquire(&loopback.lock);
  int connected = s->connected;
  release(&loopback.lock);
  if (name.family == AF_UNSPEC && s->type == SOCK_DGRAM)
    return connected ? -95 : 0;
  if (name.family != AF_UNIX || length == sizeof(name.family)) return -22;
  if (connected && s->type == SOCK_STREAM) return -106;

  if (!name.path[0]) return -111;
  if (s->type != SOCK_STREAM) {
    result = linux_unix_path_write_access(name.path);
    return result ? result : -111;
  }

  struct file *pin = (void *)kalloc();
  if (!pin) return -12;
  memset(pin, 0, sizeof(*pin));
  result = linux_unix_socket_lookup(name.path, pin);
  if (!result) {
    int nonblock = filegetflags(file) & SOCK_NONBLOCK;
    acquire(&loopback.lock);
    result = connect_unix_stream(s, pin, nonblock);
    release(&loopback.lock);
  }
  linux_unix_socket_put(pin);
  return result;
}

uint64
sys_linux_connect(void)
{
  int fd, len, family, result;
  uint64 address;
  argint(0, &fd); argaddr(1, &address); argint(2, &len);
  struct file *file = get_socket(fd, &result);
  if (!file) return result;
  if (file->socket->domain == AF_UNIX) {
    result = connect_unix(file, address, len);
    fileclose(file);
    return result;
  }
  struct inet_address remote = {0};
  result = len < 0 ? -22 : read_address(address, len, &remote, &family);
  int nonblock = filegetflags(file) & SOCK_NONBLOCK;
  struct linux_socket *s = file->socket;
  if (result) goto out;
  acquire(&loopback.lock);
  if (family == AF_UNSPEC) {
    if (s->type != SOCK_DGRAM) result = -97;
    else {
      s->connected = 0;
      s->remote = (struct inet_address){0};
      s->error = 0;
    }
  } else {
    if (!remote.ip) remote.ip = LOCAL_ADDRESS;
    if (!local_ip(remote.ip)) result = -101;
    if (!result && !s->owns_port && !s->connected)
      result = bind_port(s, (struct inet_address){0});
    if (!result && s->type == SOCK_STREAM) result = connect_stream(s, remote, nonblock);
    else if (!result) {
      s->remote = remote;
      s->connected = 1;
      s->error = 0;
    }
  }
  release(&loopback.lock);
out:
  fileclose(file);
  return result;
}

static int
accept_socket(int flags)
{
  int fd, result;
  uint64 address, length;
  argint(0, &fd); argaddr(1, &address); argaddr(2, &length);
  if (flags & ~(SOCK_NONBLOCK | SOCK_CLOEXEC)) return -22;
  struct file *file = get_socket(fd, &result);
  if (!file) return result;
  struct linux_socket *s = file->socket;
  if (s->type != SOCK_STREAM) {
    fileclose(file);
    return -95;
  }
  struct file *accepted = filealloc();
  if (!accepted) {
    fileclose(file);
    return -23;
  }
  int nonblock = filegetflags(file) & SOCK_NONBLOCK;
  acquire(&loopback.lock);
  result = !s->listening ? -22 : 0;
  while (!result && !s->pending_head)
    result = socket_wait(s, nonblock, s->receive_time, 0);
  if (!result) {
    struct linux_socket *peer = s->pending_head;
    result = s->domain == AF_UNIX ? write_unix_address(address, length, &peer->unix_remote) :
                                    write_address(address, length, peer->remote);
    if (!result) result = attach_socket(accepted, peer, flags);
    if (result >= 0) {
      s->pending_head = peer->pending_next;
      if (!s->pending_head) s->pending_tail = 0;
      peer->pending_next = 0;
      s->pending_count--;
      advance_connections(s);
      socket_notify(s);
    }
  }
  release(&loopback.lock);
  if (result < 0) fileclose(accepted);
  fileclose(file);
  return result;
}

uint64 sys_linux_accept(void) { return accept_socket(0); }
uint64 sys_linux_accept4(void) { int flags; argint(3, &flags); return accept_socket(flags); }

static int
socket_name(int peer)
{
  int fd, result;
  uint64 address, length;
  argint(0, &fd); argaddr(1, &address); argaddr(2, &length);
  struct file *file = get_socket(fd, &result);
  if (!file) return result;
  acquire(&loopback.lock);
  struct linux_socket *s = file->socket;
  struct inet_address value = peer ? s->remote : s->local;
  struct unix_address unix_name = peer ? s->unix_remote : s->unix_local;
  result = peer && !s->connected ? -107 : 0;
  if (!peer && s->connected && !value.ip) value.ip = LOCAL_ADDRESS;
  release(&loopback.lock);
  if (!result) {
    if (!address) result = -14;
    else if (s->domain == AF_UNIX) result = write_unix_address(address, length, &unix_name);
    else result = write_address(address, length, value);
  }
  fileclose(file);
  return result;
}

uint64 sys_linux_getsockname(void) { return socket_name(0); }
uint64 sys_linux_getpeername(void) { return socket_name(1); }

struct socket_iov {
  struct file_iovec **pages;
  int count, next, same_only;
  uint64 used;
  int kernel_source;
  uint *message_flags;
  uint64 batch_end;
};

static int
socket_copy(struct socket_iov *iov, char *kaddr, uint count, int to_user)
{
  struct proc *p = myproc();
  while (count) {
    if (iov->next >= iov->count) panic("short socket iov");
    struct file_iovec *v = file_iov_at(iov->pages, iov->next);
    uint64 available = v->len - iov->used;
    uint chunk = available < count ? available : count;
    if (chunk) {
      uint64 addr = v->base + iov->used;
      if (addr < v->base || addr > ~0UL - chunk) return -14;
      if (iov->kernel_source)
        memmove(kaddr, (const char *)addr, chunk);
      else {
        int error = to_user ? copyout(p->mm->root, p->mm->sz, addr, kaddr, chunk) :
                              copyin(p->mm->root, p->mm->sz, kaddr, addr, chunk);
        if (error < 0) return -14;
      }
      iov->used += chunk;
      kaddr += chunk;
      count -= chunk;
    }
    if (iov->used == v->len) {
      iov->next++;
      iov->used = 0;
    }
  }
  return 0;
}

static int
udp_queue_full(struct linux_socket *dest, uint length)
{
  return dest->packets >= UDP_QUEUE_LIMIT ||
    dest->bytes + length > dest->receive_buffer;
}

// Readiness can wake a receiver through either a socket read or poll.
// On saturation, give the reader a turn. Retry once per queue of dropped
// packets until it drains, so a slow or absent reader cannot stall send().
static int
udp_yield_to_receiver(struct linux_socket *dest)
{
  if (boot_info.cpu_count != 1) return 0;
  if (dest->udp_retry_after) {
    dest->udp_retry_after--;
    return 0;
  }
  dest->udp_retry_after = UDP_QUEUE_LIMIT - 1;
  release(&loopback.lock);
  proc_sched_rotate();
  acquire(&loopback.lock);
  return 1;
}

// A contiguous, aligned send can snapshot resident full pages under one PT
// lock. Stop at the first fault or partial page and let socket_copy handle it.
static uint
copy_resident_datagram_pages(struct socket_iov *iov, void **pages, uint len)
{
  if (iov->kernel_source || iov->count != 1 || len < PGSIZE) return 0;
  struct file_iovec *v = file_iov_at(iov->pages, 0);
  if ((v->base & (PGSIZE - 1)) || v->base >= MAXVA ||
      len > MAXVA - v->base) return 0;
  struct mm_context *mm = myproc()->mm;
  uint copied = 0;
  mm_pt_lock(mm);
  while (len - copied >= PGSIZE) {
    uint64 source = walkaddr(mm->root, v->base + copied);
    if (!source) break;
    memmove(pages[copied / PGSIZE], (const void *)source, PGSIZE);
    copied += PGSIZE;
  }
  mm_pt_unlock(mm);
  if (copied == v->len) iov->next++;
  else iov->used = copied;
  return copied;
}

static int
copy_datagram(struct socket_iov *iov, uint len, struct inet_address from,
              struct udp_packet *last, struct udp_packet **out)
{
  // Validate and copy the datagram before publishing it or reporting a drop.
  if (len > UDP_BYTES_LIMIT) return -90;
  struct udp_packet *packet = alloc_packet(len);
  if (!packet) return -12;
  *packet = (struct udp_packet){.from = from, .len = len};
  if (len <= UDP_INLINE_BYTES) {
    int error = socket_copy(iov, (char *)packet->payload, len, 0);
    if (error) { free_packet(packet); return error; }
  } else {
    uint count = (len + PGSIZE - 1) / PGSIZE;
    if (!iov->kernel_source && iov->count == 1 && len >= 2 * PGSIZE && !(len % PGSIZE)) {
      struct file_iovec *v = file_iov_at(iov->pages, 0);
      if (!(v->base % PGSIZE)) {
        struct udp_packet *owner = last && last->page_count == count ? last->tail_owner : 0;
        int shared = linux_mmap_snapshot_pages(myproc(), v->base, packet->payload, len,
                                               owner ? owner->payload : 0, iov->same_only);
        if (shared < 0) { free_packet(packet); return shared; }
        if (shared) {
          if (shared == SNAPSHOT_NEW) owner = packet;
          packet->tail_owner = owner;
          owner->tail_users++;
          packet->page_count = count;
          *out = packet;
          return 0;
        }
      }
    }
    if (iov->same_only) { free_packet(packet); return -11; }
    packet->page_count = page_batch_alloc(packet->payload, count, 0);
    if (packet->page_count != count) { free_packet(packet); return -12; }
    uint copied = copy_resident_datagram_pages(iov, packet->payload, len);
    uint left = len - copied;
    for (uint i = copied / PGSIZE; i < count; i++) {
      uint n = left < PGSIZE ? left : PGSIZE;
      int error = socket_copy(iov, packet->payload[i], n, 0);
      if (error) { free_packet(packet); return error; }
      left -= n;
    }
  }
  *out = packet;
  return 0;
}

static void
enqueue_datagram(struct linux_socket *dest, struct udp_packet *packet)
{
  int was_empty = !dest->head;
  if (dest->tail) dest->tail->next = packet;
  else dest->head = packet;
  dest->tail = packet;
  dest->packets++;
  dest->bytes += packet->len;
  if (was_empty) socket_notify(dest);
}

static long
send_unix_datagram(struct linux_socket *s, struct socket_iov *iov, uint len, int nonblock)
{
  struct linux_socket *dest;
  for (;;) {
    if (len > s->send_buffer - UNIX_DGRAM_OVERHEAD) return -90;
    if (s->write_closed) return -32;
    dest = s->peer;
    if (!dest) {
      if (!s->connected) return -107;
      s->connected = 0;
      return -111;
    }
    if (dest->read_closed) return -32;
    if (unix_datagram_room(s, dest, len)) break;
    int error = socket_wait(s, nonblock, s->send_time, 0);
    if (error) return error;
  }
  struct udp_packet *packet;
  int error = copy_datagram(iov, len, (struct inet_address){0}, dest->tail, &packet);
  if (error) return error;
  enqueue_datagram(dest, packet);
  return len;
}

static long
send_datagram(struct linux_socket *s, struct socket_iov *iov, uint len,
              const struct inet_address *address, int nonblock)
{
  if (s->domain == AF_UNIX) return address ? -95 : send_unix_datagram(s, iov, len, nonblock);
  if (!address && !s->connected) return -89;
  if (len > LINUX_IPV4_DGRAM_PAYLOAD_MAX || len > s->send_buffer) return -90;
  if (s->write_closed) return -32;
  if (s->error) {
    int error = s->error;
    s->error = 0;
    return -error;
  }
  struct inet_address remote = address ? *address : s->remote;
  if (!remote.ip) remote.ip = LOCAL_ADDRESS;
  if (!local_ip(remote.ip)) return -101;
  if (!remote.port) return -22;
  if (!s->owns_port) {
    int error = bind_port(s, (struct inet_address){0});
    if (error) return error;
  }
  struct inet_address from = s->local;
  if (!from.ip) from.ip = LOCAL_ADDRESS;
  struct linux_socket *dest = udp_destination(remote, from);
  // A nonempty queue has no receiver to wake. Saturation goes through the
  // ordinary entry, which can yield before retrying delivery.
  if (iov->same_only && (!dest || !dest->tail || !dest->tail->tail_owner ||
                         dest->read_closed || udp_queue_full(dest, len))) return -11;
  // Keep the endpoint pinned by the loopback lock through the copy
  // and publication. No inline packet may cross an unlocked retry.
  if (dest && !dest->head && !dest->read_closed && !udp_queue_full(dest, len) &&
      len <= STREAM_INLINE - sizeof(struct udp_packet)) {
    struct udp_packet *packet = endpoint_packet(dest);
    *packet = (struct udp_packet){.from = from, .len = len};
    int error = socket_copy(iov, (char *)packet->payload, len, 0);
    if (error) return error;
    enqueue_datagram(dest, packet);
    return len;
  }
  struct udp_packet *packet;
  int error = copy_datagram(iov, len, from, dest ? dest->tail : 0, &packet);
  if (error) return error;
  if (dest && dest != s && !dest->read_closed && !nonblock && len <= dest->receive_buffer &&
      udp_queue_full(dest, len) && proc_sched_policy(0) == SCHED_OTHER && udp_yield_to_receiver(dest)) {
    if (s->write_closed) {
      free_packet(packet);
      return -32;
    }
    dest = udp_destination(remote, from);
  }
  if (!dest || dest->read_closed || udp_queue_full(dest, len)) {
    if (!dest && s->connected &&
        remote.ip == s->remote.ip && remote.port == s->remote.port) {
      s->error = 111;
      socket_notify(s);
    }
    free_packet(packet);
    return len;
  }
  enqueue_datagram(dest, packet);
  return len;
}

static long
receive_datagram(struct linux_socket *s, struct socket_iov *iov, uint len,
                 int flags, int nonblock, uint64 address, uint64 length)
{
  while (!s->head) {
    if (s->error) {
      int error = s->error;
      s->error = 0;
      return -error;
    }
    if (s->read_closed) return s->domain == AF_UNIX && nonblock ? -11 : 0;
    int error = socket_wait(s, nonblock, s->receive_time, iov->batch_end);
    if (error) return error;
  }
  struct udp_packet *packet = s->head;
  uint n = len < packet->len ? len : packet->len;
  int error;
  if (packet->page_count) {
    uint left = n;
    // A peek or a later sockaddr fault must leave the queued payload intact.
    if (!address && !(flags & MSG_PEEK) && iov->count == 1) {
      uint64 base = file_iov_at(iov->pages, 0)->base;
      struct udp_packet *owner = packet->tail_owner;
      void **retired = owner && (owner != packet || owner->tail_users > 1) ?
                       packet->payload + packet->page_count : 0;
      int delivered = owner ?
        linux_mmap_deliver_snapshot(myproc(), base, packet->payload[0], owner->payload, n, retired, iov->same_only) :
        linux_mmap_exchange_pages(myproc(), base, packet->payload, n);
      if (delivered) left = 0;
    }
    if (iov->same_only && left) return -11;
    for (uint i = 0; left; i++) {
      uint part = left < PGSIZE ? left : PGSIZE;
      struct udp_packet *source = i && packet->tail_owner ? packet->tail_owner : packet;
      error = socket_copy(iov, source->payload[i], part, 1);
      if (error) return error;
      left -= part;
    }
  } else {
    error = socket_copy(iov, (char *)packet->payload, n, 1);
    if (error) return error;
  }
  error = !address ? 0 : s->domain == AF_UNIX ?
    copy_socket_value(address, length, 0, 0, 1) : write_address(address, length, packet->from);
  if (error) return error;
  if (iov->message_flags && n < packet->len) *iov->message_flags |= MSG_TRUNC;
  long result = flags & MSG_TRUNC ? packet->len : n;
  if (!(flags & MSG_PEEK)) {
    s->head = packet->next;
    if (!s->head) s->tail = 0;
    s->packets--;
    s->bytes -= packet->len;
    s->udp_retry_after = 0;
    release_queued_packet(s, packet);
    if (s->domain == AF_UNIX && s->peer) socket_notify(s->peer);
  }
  return result;
}

// A scalar read/write from the single-hart trap entry may finish against an
// already resident datagram. Interrupts stay masked and every miss precedes
// queue publication or copyout, so ordinary entry can retry the whole call.
int
linux_socket_user_ready(struct proc *p, int writing)
{
  struct trapframe *tf = p->trapframe;
  int fd = (int)tf->a0;
  uint64 addr = tf->a1, len = tf->a2;
  if ((uint)fd >= NOFILE || len < 2 * PGSIZE || len > LINUX_IPV4_DGRAM_PAYLOAD_MAX ||
      ((addr | len) & (PGSIZE - 1)) || p->wait_restart.active || p->wait_restart.buffer)
    return -1;
  struct file *f = p->files->ofile[fd];
  if (!f || f->type != FD_SOCKET || f->path_only || (writing ? !f->writable : !f->readable))
    return -1;
  struct linux_socket *s = f->socket;
  if (s->domain != AF_INET || s->type != SOCK_DGRAM || s->connecting_to) return -1;

  struct file_iovec v = {addr, len}, *pages[] = {&v};
  struct socket_iov iov = {.pages = pages, .count = 1, .same_only = 1};
  int result = -1;
  acquire(&loopback.lock);
  if (writing) {
    if (s->connected && s->owns_port && !s->error && !s->write_closed)
      result = send_datagram(s, &iov, len, 0, 1);
  } else if (s->head && s->head->tail_owner && s->head->len == len) {
    result = receive_datagram(s, &iov, len, 0, 1, 0, 0);
  }
  release(&loopback.lock);
  return result;
}

// Under the loopback lock on one CPU, resident aliases remain stable until
// interrupts resume. Validate the complete range before changing user memory
// or the iov cursor. On any miss the caller keeps its original page boundary.
static int
stream_copy(struct linux_socket *s, uint pos, struct socket_iov *iov,
            char *buffer, uint *length, int to_user)
{
  uint n = *length;
  uint room = PGSIZE - pos % PGSIZE;
  if (room > n) room = n;
  *length = room;
  if (boot_info.cpu_count != 1 || iov->kernel_source || s->domain != AF_INET)
    return socket_copy(iov, buffer, room, to_user);
  if (n > room) {
    uint rest = (s->stream_blocks & (1UL << (pos / STREAM_BLOCK)))
                  ? STREAM_BLOCK - pos % STREAM_BLOCK : room;
    if (n > rest) n = rest;
  }

  if (iov->next >= iov->count) panic("short socket iov");
  struct file_iovec *v = file_iov_at(iov->pages, iov->next);
  uint64 addr = v->base + iov->used;
  if (v->len - iov->used < n || addr < v->base || addr >= MAXVA || n > MAXVA - addr)
    return socket_copy(iov, buffer, room, to_user);

  struct mm_context *mm = myproc()->mm;
  uint first = PGSIZE - addr % PGSIZE;
  if (n <= first) {
    char *user = vm_resident_span_irqoff(mm->root, addr, n, to_user);
    if (!user) return socket_copy(iov, buffer, room, to_user);
    if (to_user) {
      memmove(user, buffer, n);
      mm->copy_seq++;
    } else {
      memmove(buffer, user, n);
    }
    goto copied;
  }
  char *span[STREAM_PAGES + 1];
  uint parts = 0;
  if (n == STREAM_BLOCK && first == PGSIZE &&
      PX(0, addr) <= PXMASK + 1 - STREAM_PAGES) {
    if (!vm_resident_pages_irqoff(mm->root, addr, STREAM_PAGES, to_user, span))
      return socket_copy(iov, buffer, room, to_user);
    parts = STREAM_PAGES;
  } else {
    for (uint done = 0; done < n; ) {
      uint chunk = done ? PGSIZE : first;
      if (chunk > n - done) chunk = n - done;
      char *user = vm_resident_span_irqoff(mm->root, addr + done, chunk, to_user);
      if (!user) return socket_copy(iov, buffer, room, to_user);
      span[parts++] = user;
      done += chunk;
    }
  }
  uint done = 0;
  for (uint i = 0; i < parts; i++) {
    uint chunk = i ? PGSIZE : first;
    if (chunk > n - done) chunk = n - done;
    if (to_user) memmove(span[i], buffer + done, chunk);
    else memmove(buffer + done, span[i], chunk);
    done += chunk;
  }
  if (to_user) mm->copy_seq += parts;
copied:
  iov->used += n;
  if (iov->used == v->len) {
    iov->next++;
    iov->used = 0;
  }
  *length = n;
  return 0;
}

static int
stream_shared(struct linux_socket *s, uint pos)
{
  uint page = pos / PGSIZE;
  return (s->stream_shared[page / 64] >> (page % 64)) & 1;
}

// The loopback lock owns the ring. Limit each transaction to resident,
// private, page-aligned buffers on a single CPU. The first page is
// copied and the rest use the same COW contract as datagrams.
static uint
stream_snapshot(struct linux_socket *s, uint pos, struct socket_iov *iov,
                uint n, int receiving)
{
  enum { LIMIT = 32 };
  if (s->domain != AF_INET || boot_info.cpu_count != 1 || iov->kernel_source ||
      iov->count != 1 || n <= STREAM_BLOCK || pos % PGSIZE) return 0;
  struct file_iovec *v = file_iov_at(iov->pages, 0);
  uint64 address = v->base + iov->used;
  if (address < v->base || address % PGSIZE || iov->used > v->len ||
      n > v->len - iov->used) return 0;
  if (n > IPV4_TCP_DEFAULT_WINDOW - pos) n = IPV4_TCP_DEFAULT_WINDOW - pos;
  uint count = n / PGSIZE;
  if (count > LIMIT) count = LIMIT;
  if (count <= STREAM_PAGES) return 0;

  void *pages[LIMIT], *retired[LIMIT];
  for (uint i = 0; i < count; ++i) {
    uint at = pos + i * PGSIZE;
    if (s->stream_blocks & (1UL << (at / STREAM_BLOCK))) return 0;
    if (receiving) {
      if (!stream_shared(s, at)) return 0;
      pages[i] = *stream_slot(s, at);
    }
  }
  uint bytes = count * PGSIZE;
  if (receiving) {
    // Keep the queue's refs for partial drains and MSG_PEEK.
    if (!linux_mmap_deliver_snapshot(myproc(), address, pages[0], pages,
                                     bytes, retired, 0)) return 0;
  } else {
    if (linux_mmap_snapshot_pages(myproc(), address, pages, bytes, 0, 0)
        != SNAPSHOT_NEW) return 0;
    uint old = 0;
    for (uint i = 0; i < count; ++i) {
      uint index = pos / PGSIZE + i;
      char **slot = stream_slot(s, pos + i * PGSIZE);
      if (*slot) retired[old++] = *slot;
      *slot = pages[i];
      s->stream_shared[index / 64] |= 1UL << (index % 64);
    }
    page_put_batch(retired, old);
  }
  iov->used += bytes;
  if (iov->used == v->len) {
    iov->next++;
    iov->used = 0;
  }
  return bytes;
}

static long
send_stream(struct linux_socket *s, struct socket_iov *iov, uint len, int nonblock)
{
  if (!s->connected) return -32;
  uint done = 0;
  while (done < len) {
    struct linux_socket *peer = s->peer;
    if (s->error) {
      if (done) break;
      int error = s->error;
      s->error = 0;
      return -error;
    }
    if (s->write_closed || !peer || peer->read_closed)
      return done ? (long)done : -32;
    uint window = stream_window(s);
    if (peer->stream_count >= window) {
      if (nonblock && done) break;
      int error = socket_wait(s, nonblock, s->send_time, 0);
      if (error) return done ? (long)done : error;
      continue;
    }
    uint end = (peer->stream_start + peer->stream_count) & (stream_capacity(peer) - 1);
    uint offset = end % PGSIZE;
    char **page = stream_slot(peer, end);
    uint n = window - peer->stream_count;
    if (n > len - done) n = len - done;
    uint sent = stream_snapshot(peer, end, iov, n, 0);
    if (sent) {
      int empty = !peer->stream_count;
      peer->stream_count += sent;
      done += sent;
      if (empty) socket_notify(peer);
      continue;
    }
    char *data = *page;
    if (stream_shared(peer, end)) {
      // A short write may wrap into the consumed prefix of a page
      // whose suffix is still queued. Preserve it before detaching.
      char *private = kalloc();
      if (!private) return done ? (long)done : -12;
      memmove(private, data, PGSIZE);
      kfree(data);
      data = *page = private;
      uint index = end / PGSIZE;
      peer->stream_shared[index / 64] &= ~(1UL << (index % 64));
    }
    if (!data) {
      // An empty first slot means the IPv4 queue is still linear and
      // stream_start + stream_count fits in the inline area.
      int small = peer->domain == AF_INET && end < PGSIZE;
      if (small && n <= STREAM_INLINE - peer->stream_count) {
        data = stream_inline(peer);
        if (end + n > STREAM_INLINE) {
          memmove(data, data + peer->stream_start, peer->stream_count);
          peer->stream_start = 0;
          offset = end = peer->stream_count;
        }
      } else {
        data = stream_grow(peer, end, n, page);
        if (!data) return done ? (long)done : -12;
        if (small && peer->stream_count) {
          uint start = peer->stream_start;
          memmove(data + start, stream_inline(peer) + start, peer->stream_count);
        }
      }
    }
    int error = stream_copy(peer, end, iov, data + offset, &n, 0);
    if (error) return done ? (long)done : error;
    int was_empty = !peer->stream_count;
    peer->stream_count += n;
    done += n;
    if (was_empty) socket_notify(peer);
  }
  return done;
}

static long
receive_stream(struct linux_socket *s, struct socket_iov *iov, uint len,
               int flags, int nonblock, uint64 address, uint64 length)
{
  if (!s->connected) return s->domain == AF_UNIX ? -22 : -107;
  if (!len) return 0;
  uint done = 0;
  for (;;) {
    uint skipped = flags & MSG_PEEK ? done : 0;
    uint ready = s->stream_count - skipped;
    if (!ready) {
      if (done && (!(flags & MSG_WAITALL) || nonblock || (flags & MSG_PEEK))) break;
      if (s->error) {
        if (done) break;
        int error = s->error;
        s->error = 0;
        return -error;
      }
      if (s->read_closed || !s->peer || s->peer->write_closed) break;
      int error = socket_wait(s, nonblock, s->receive_time, iov->batch_end);
      if (error) return done ? (long)done : error;
      continue;
    }
    if (!done) {
      int error = !address ? 0 : s->domain == AF_UNIX ?
        copy_socket_value(address, length, 0, 0, 1) :
        write_address(address, length, s->remote);
      if (error) return error;
    }
    uint capacity = stream_capacity(s);
    uint start = (s->stream_start + skipped) & (capacity - 1);
    uint offset = start % PGSIZE;
    uint n = ready < len - done ? ready : len - done;
    char *data = *stream_slot(s, start);
    if (!data) {
      if (s->domain != AF_INET || start >= STREAM_INLINE || n > STREAM_INLINE - start)
        panic("stream: missing data");
      data = stream_inline(s);
    }
    uint received = stream_snapshot(s, start, iov, n, 1);
    if (received) n = received;
    else {
      int error = stream_copy(s, start, iov, data + offset, &n, 1);
      if (error) return done ? (long)done : error;
    }
    if (!(flags & MSG_PEEK)) {
      uint previous_count = s->stream_count;
      s->stream_start = (s->stream_start + n) & (capacity - 1);
      s->stream_count -= n;
      if (!s->stream_count) s->stream_start = 0;
      if (s->peer) {
        uint window = stream_window(s->peer);
        if (previous_count >= window && s->stream_count < window)
          socket_notify(s->peer);
      }
    }
    done += n;
    if (done == len) break;
  }
  return done;
}

static long
socket_io(struct file *file, struct socket_iov *iov, uint len, int writing,
          int flags, const struct inet_address *remote, uint64 address, uint64 length)
{
  struct linux_socket *s = file->socket;
  int nonblock = (filegetflags(file) & SOCK_NONBLOCK) || (flags & MSG_DONTWAIT);
  acquire(&loopback.lock);
  long result;
  if (s->domain == AF_UNIX && writing && !s->connected) {
    result = -107;
    goto out;
  }
  while (s->connecting_to) {
    result = socket_wait(s, nonblock, writing ? s->send_time : s->receive_time, iov->batch_end);
    if (result) goto out;
  }
  if (s->type == SOCK_STREAM && !s->connected && s->error) {
    result = -s->error;
    s->error = 0;
    goto out;
  }
  if (writing) {
    result = s->type == SOCK_DGRAM ? send_datagram(s, iov, len, remote, nonblock) :
                                     send_stream(s, iov, len, nonblock);
  } else {
    result = s->type == SOCK_DGRAM ?
      receive_datagram(s, iov, len, flags, nonblock, address, length) :
      receive_stream(s, iov, len, flags, nonblock, address, length);
  }
out:
  release(&loopback.lock);
  if (result == -32 && !(flags & MSG_NOSIGNAL) &&
      (s->domain != AF_UNIX || s->type != SOCK_DGRAM)) {
    struct proc *p = myproc();
    proc_signal_lock();
    acquire(&p->lock);
    linux_signal_queue_locked(p, LINUX_SIGPIPE, proc_tgid(p), 0, 0);
    release(&p->lock);
    proc_signal_unlock();
  }
  return result;
}

long
linux_socket_vector(struct file *file, struct file_iovec **pages, int count,
                    int total, int writing)
{
  if (!total && !writing) return 0;
  struct socket_iov iov = { .pages = pages, .count = count };
  return socket_io(file, &iov, total, writing, 0, 0, 0, 0);
}

long
linux_socket_file_vector(struct file *file, struct file_iovec **pages, int count, int total)
{
  struct socket_iov iov = { .pages = pages, .count = count, .kernel_source = 1 };
  return socket_io(file, &iov, total, 1, 0, 0, 0, 0);
}

// As in linux_scalar_io, a sole table owner cannot close or share a
// slot while blocked in this syscall. Shared tables and SMP need a pin.
static struct file *
io_socket(int fd, int *error, int *pinned)
{
  struct proc *p = myproc();
  if (boot_info.cpu_count == 1 && (uint)fd < NOFILE &&
      __atomic_load_n(&p->files->ref, __ATOMIC_ACQUIRE) == 1) {
    struct file *f = p->files->ofile[fd];
    if (f && !f->path_only && f->type == FD_SOCKET) {
      *pinned = 0;
      return f;
    }
  }
  *pinned = 1;
  return get_socket(fd, error);
}

uint64
sys_linux_sendto(void)
{
  int fd, flags, addrlen, family, result;
  uint64 buffer, len, address;
  argint(0, &fd); argaddr(1, &buffer); argaddr(2, &len);
  argint(3, &flags); argaddr(4, &address); argint(5, &addrlen);
  if (flags & ~(MSG_DONTWAIT | MSG_NOSIGNAL)) return -95;
  int pinned;
  struct file *file = io_socket(fd, &result, &pinned);
  if (!file) return result;
  struct inet_address remote, *dest = 0;
  if (address && file->socket->type == SOCK_DGRAM) {
    if (file->socket->domain == AF_UNIX) result = -95;
    else {
      result = addrlen < 0 ? -22 : read_address(address, addrlen, &remote, &family);
      if (!result && family != AF_INET) result = -97;
    }
    if (result) {
      if (pinned) fileclose(file);
      return result;
    }
    dest = &remote;
  }
  if (len > 0x7ffff000UL) len = 0x7ffff000UL;
  struct file_iovec vector = {buffer, len}, *pages[] = {&vector};
  struct socket_iov iov = {.pages = pages, .count = 1};
  long n = socket_io(file, &iov, len, 1, flags, dest, 0, 0);
  if (pinned) fileclose(file);
  return n;
}

uint64
sys_linux_recvfrom(void)
{
  int fd, flags, result;
  uint64 buffer, len, address, addrlen;
  argint(0, &fd); argaddr(1, &buffer); argaddr(2, &len);
  argint(3, &flags); argaddr(4, &address); argaddr(5, &addrlen);
  if (flags & ~(MSG_PEEK | MSG_TRUNC | MSG_DONTWAIT | MSG_WAITALL)) return -95;
  int pinned;
  struct file *file = io_socket(fd, &result, &pinned);
  if (!file) return result;
  if (len > 0x7ffff000UL) len = 0x7ffff000UL;
  struct file_iovec vector = {buffer, len}, *pages[] = {&vector};
  struct socket_iov iov = {.pages = pages, .count = 1};
  long n = socket_io(file, &iov, len, 0, flags, 0, address, addrlen);
  if (pinned) fileclose(file);
  return n;
}

// Native 64-bit Linux wire layout on both contest architectures.
struct linux_msghdr {
  uint64 name;
  int name_length;
  uint name_pad;
  uint64 iov, iov_count, control, control_length;
  uint flags, end_pad;
};

struct linux_mmsghdr {
  struct linux_msghdr message;
  uint length, pad;
};

_Static_assert(sizeof(struct linux_msghdr) == 56 &&
               __builtin_offsetof(struct linux_msghdr, iov) == 16 &&
               __builtin_offsetof(struct linux_msghdr, flags) == 48 &&
               sizeof(struct linux_mmsghdr) == 64, "Linux socket message ABI");

static int
socket_message_vectors(struct proc *p, struct file_iovec **pages,
                        struct file_iovec *small, uint64 base, uint count,
                        int writing, uint *total)
{
  unsigned at = 0;
  uint64 sum = 0;
  if (base > ~0UL - (uint64)count * sizeof(*small)) return -14;
  while (at < count) {
    uint amount = count - at;
    if (amount > FILE_IOV_PER_PAGE) amount = FILE_IOV_PER_PAGE;
    struct file_iovec *page = count <= 8 ? small : kalloc();
    if (!page) return -12;
    pages[at / FILE_IOV_PER_PAGE] = page;
    if (copyin(p->mm->root, p->mm->sz, (char *)page, base + at * sizeof(*page),
               amount * sizeof(*page)) < 0)
      return -14;
    for (uint j = 0; j < amount; j++) {
      if (page[j].len > 0x7fffffffffffffffUL - sum) return -22;
      sum += page[j].len;
    }
    at += amount;
  }
  if (sum > 0x7ffff000UL) sum = 0x7ffff000UL;
  *total = sum;
  for (uint i = 0; i < count && sum; i++) {
    struct file_iovec *vec = file_iov_at(pages, i);
    uint64 chunk = vec->len < sum ? vec->len : sum;
    linux_mmap_prepare_user(p, vec->base, chunk, writing ? 1 : 2);
    sum -= chunk;
  }
  return 0;
}

static long
socket_message(struct file *file, uint64 address, int flags, int writing,
                uint64 batch_end, int *short_stream)
{
  struct proc *p = myproc();
  struct linux_msghdr header;
  if (address > ~0UL - sizeof(header) ||
      copyin(p->mm->root, p->mm->sz, (char *)&header, address, sizeof(header)) < 0)
    return -14;
  if (header.iov_count > FILE_IOV_MAX) return -90;
  if (header.name && header.name_length < 0) return -22;
  if (writing && header.control_length) return -95;

  uint supported = writing ? MSG_DONTWAIT | MSG_NOSIGNAL :
    MSG_PEEK | MSG_TRUNC | MSG_DONTWAIT | MSG_WAITALL | MSG_CMSG_CLOEXEC;
  if (!writing && file->socket->domain == AF_INET) {
    supported |= MSG_ERRQUEUE;
    if (file->socket->type == SOCK_STREAM) supported |= MSG_OOB;
  }
  if ((uint)flags & ~supported) return -95;

  struct inet_address remote, *dest = 0;
  if (writing && header.name && file->socket->type == SOCK_DGRAM) {
    if (file->socket->domain == AF_UNIX) return -95;
    int family;
    int rc = read_address(header.name, header.name_length, &remote, &family);
    if (rc) return rc;
    if (family != AF_INET) return -97;
    dest = &remote;
  }

  struct file_iovec small[8], *pages[FILE_IOV_MAX / FILE_IOV_PER_PAGE] = {0};
  uint message_flags = flags & MSG_CMSG_CLOEXEC;
  uint total = 0;
  long result = socket_message_vectors(p, pages, small, header.iov, header.iov_count,
                                       writing, &total);
  // Extended IP errors are disabled on these endpoints. Reading that queue
  // must not consume ordinary data or the synchronous SO_ERROR value.
  if (!result && !writing && (flags & MSG_ERRQUEUE)) result = -11;
  // No supported send operation enqueues an out-of-band TCP byte.
  if (!result && !writing && (flags & MSG_OOB)) result = -22;
  if (!result) {
    struct socket_iov vectors = {.pages = pages, .count = header.iov_count,
                                 .message_flags = writing ? 0 : &message_flags,
                                 .batch_end = batch_end};
    uint64 source = !writing && file->socket->type == SOCK_DGRAM ? header.name : 0;
    uint64 name_length = address + __builtin_offsetof(struct linux_msghdr, name_length);
    result = socket_io(file, &vectors, total, writing, flags, dest, source, name_length);
    if (result >= 0 && !writing) {
      int zero = 0;
      uint64 control_length = 0;
      if ((!source && copyout(p->mm->root, p->mm->sz, name_length,
                               (char *)&zero, sizeof(zero)) < 0) ||
          copyout(p->mm->root, p->mm->sz, address + __builtin_offsetof(struct linux_msghdr, control_length),
                  (char *)&control_length, sizeof(control_length)) < 0 ||
          copyout(p->mm->root, p->mm->sz, address + __builtin_offsetof(struct linux_msghdr, flags),
                  (char *)&message_flags, sizeof(message_flags)) < 0)
        result = -14;
    }
    if (short_stream)
      *short_stream = result >= 0 && (uint64)result < total && file->socket->type == SOCK_STREAM;
  }
  for (uint i = 0; i < NELEM(pages) && pages[i]; i++)
    if (pages[i] != small) kfree(pages[i]);
  return result;
}

static uint64
sys_linux_single_message(int writing)
{
  int fd, flags, error;
  uint64 address;
  argint(0, &fd);
  argaddr(1, &address);
  argint(2, &flags);
  struct file *file = get_socket(fd, &error);
  if (!file) return error;
  long result = socket_message(file, address, flags, writing, 0, 0);
  fileclose(file);
  return result;
}

uint64 sys_linux_sendmsg(void) { return sys_linux_single_message(1); }
uint64 sys_linux_recvmsg(void) { return sys_linux_single_message(0); }

struct linux_socket_timespec {
  long seconds, nanoseconds;
};

static uint64
sys_linux_message_batch(int writing)
{
  int fd, length, flags, error;
  uint64 address, timeout = 0;
  argint(0, &fd);
  argaddr(1, &address);
  argint(2, &length);
  argint(3, &flags);
  if (!writing) argaddr(4, &timeout);
  int wait_for_one = !writing && (flags & MSG_WAITFORONE);
  if (wait_for_one) flags &= ~MSG_WAITFORONE;

  struct proc *p = myproc();
  struct linux_socket_timespec requested;
  uint64 deadline = 0;
  if (timeout) {
    if (timeout > ~0UL - sizeof(requested) ||
        copyin(p->mm->root, p->mm->sz, (char *)&requested, timeout, sizeof(requested)) < 0)
      return -14;
    if (requested.seconds < 0 || requested.nanoseconds < 0 || requested.nanoseconds >= 1000000000L)
      return -22;
    struct linux_wait_restart *saved = &p->wait_restart;
    deadline = saved->active ? saved->wanted :
      socket_deadline(r_time(), requested.seconds, requested.nanoseconds);
    saved->wanted = deadline;
  }

  struct file *file = get_socket(fd, &error);
  if (!file) return error;
  uint count = (uint)length < FILE_IOV_MAX ? (uint)length : FILE_IOV_MAX;
  uint completed = 0;
  long result = 0;
  while (completed < count) {
    if (address > ~0UL - sizeof(struct linux_mmsghdr)) { result = -14; break; }
    int short_stream = 0;
    result = socket_message(file, address, flags, writing, deadline,
                            writing ? &short_stream : 0);
    if (result < 0) break;
    uint transferred = result;
    uint64 output = address + __builtin_offsetof(struct linux_mmsghdr, length);
    if (copyout(p->mm->root, p->mm->sz, output, (char *)&transferred,
                sizeof(transferred)) < 0) { result = -14; break; }
    completed++;
    if (short_stream || (deadline && r_time() >= deadline)) break;
    if (wait_for_one) flags |= MSG_DONTWAIT;
    p->wait_restart.active = 0;  // Rebase a per-message SO_*TIMEO.
    address += sizeof(struct linux_mmsghdr);
  }
  fileclose(file);
  if (timeout && (completed || result == SOCKET_BATCH_EXPIRED)) {
    uint64 now = r_time();
    uint64 remaining = deadline > now ? deadline - now : 0;
    uint64 hz = clock_frequency();
    struct linux_socket_timespec left = {remaining / hz, clock_ticks_to_ns(remaining % hz)};
    if (copyout(p->mm->root, p->mm->sz, timeout, (char *)&left, sizeof(left)) < 0)
      return -14;
  }
  if (completed) return completed;
  return result == SOCKET_BATCH_EXPIRED ? 0 : result;
}

uint64 sys_linux_sendmmsg(void) { return sys_linux_message_batch(1); }
uint64 sys_linux_recvmmsg(void) { return sys_linux_message_batch(0); }

static struct socket_time *
socket_timeout(struct linux_socket *s, int option)
{
  if (option == SO_RCVTIMEO_OLD || option == SO_RCVTIMEO_NEW) return &s->receive_time;
  if (option == SO_SNDTIMEO_OLD || option == SO_SNDTIMEO_NEW) return &s->send_time;
  return 0;
}

static int
socket_int_supported(const struct linux_socket *s, int level, int option)
{
  if (level == IPPROTO_TCP)
    return s->domain == AF_INET && s->type == SOCK_STREAM && option == TCP_NODELAY;
  return level == SOL_SOCKET &&
         (option == SO_REUSEADDR || option == SO_SNDBUF || option == SO_RCVBUF ||
          option == SO_OOBINLINE);
}

static void
set_socket_int(struct linux_socket *s, int level, int option, int value)
{
  if (level == IPPROTO_TCP) {
    s->nodelay = !!value;
    return;
  }
  if (option == SO_REUSEADDR) {
    s->reuse_address = !!value;
    return;
  }
  if (option == SO_OOBINLINE) {
    s->oob_inline = !!value;
    return;
  }
  uint limit = UDP_BYTES_LIMIT;
  if (s->type == SOCK_STREAM)
    limit = stream_capacity(s);
  else if (s->domain == AF_INET && option == SO_RCVBUF)
    limit = UDP_DEFAULT_RCVBUF;
  uint size = value < 0 ? 0 : (uint)value;
  size = size > limit / 2 ? limit : size * 2;
  if (size < PGSIZE) size = PGSIZE;
  if (option == SO_SNDBUF) {
    s->send_buffer = size;
    socket_notify(s);
  } else {
    s->receive_buffer = size;
    if (s->peer) socket_notify(s->peer);
  }
}

uint64
sys_linux_setsockopt(void)
{
  int fd, level, option, len, result;
  uint64 address;
  argint(0, &fd); argint(1, &level); argint(2, &option);
  argaddr(3, &address); argint(4, &len);
  struct file *file = get_socket(fd, &result);
  if (!file) return result;
  struct linux_socket *s = file->socket;
  struct proc *p = myproc();
  struct socket_time *timeout = level == SOL_SOCKET ? socket_timeout(s, option) : 0;
  if (timeout) {
    struct socket_time value;
    if (len < (int)sizeof(value)) result = -22;
    else if (copyin(p->mm->root, p->mm->sz, (char *)&value, address, sizeof(value)) < 0)
      result = -14;
    else if (value.seconds < 0 || value.micros < 0 || value.micros >= 1000000)
      result = -33;
    else {
      acquire(&loopback.lock);
      *timeout = value;
      release(&loopback.lock);
      result = 0;
    }
  } else {
    int value;
    if (!socket_int_supported(s, level, option)) result = -92;
    else if (len < (int)sizeof(value)) result = -22;
    else if (copyin(p->mm->root, p->mm->sz, (char *)&value, address, sizeof(value)) < 0)
      result = -14;
    else {
      acquire(&loopback.lock);
      set_socket_int(s, level, option, value);
      result = 0;
      release(&loopback.lock);
    }
  }
  fileclose(file);
  return result;
}

static int
get_tcp_option(struct linux_socket *s, int option, uint64 address, uint64 length)
{
  int value;
  switch (option) {
  case TCP_NODELAY:
    value = s->nodelay;
    break;
  case TCP_MAXSEG:
    value = LOOPBACK_MSS;
    break;
  case TCP_INFO: {
    // Linux tcp_info through tcpi_total_retrans. This byte stream has no
    // network packets, congestion window, RTT samples or retransmissions.
    struct {
      uchar state, header[7];
      uint timing[2], send_mss, receive_mss, stats[14];
      uint send_cwnd, advmss, reordering, receive_rtt, receive_space, total_retrans;
    } info = {0};
    _Static_assert(sizeof(info) == 104, "tcp_info prefix");
    info.state = s->listening ? 10 : s->connecting_to ? 2 :
                 !s->connected || !s->peer ? 7 : s->write_closed ? 4 :
                 s->peer->write_closed ? 8 : 1;
    info.send_mss = info.receive_mss = LOOPBACK_MSS;
    info.advmss = LOOPBACK_MSS;
    info.receive_space = s->receive_buffer;
    return copy_socket_value(address, length, &info, sizeof(info), 0);
  }
  case TCP_CONGESTION:
    return copy_socket_value(address, length, "none", 5, 0);
  default:
    return -92;
  }
  return copy_socket_value(address, length, &value, sizeof(value), 0);
}

uint64
sys_linux_getsockopt(void)
{
  int fd, level, option, result;
  uint64 address, length;
  argint(0, &fd); argint(1, &level); argint(2, &option);
  argaddr(3, &address); argaddr(4, &length);
  struct file *file = get_socket(fd, &result);
  if (!file) return result;
  struct linux_socket *s = file->socket;
  acquire(&loopback.lock);
  struct socket_time *timeout = level == SOL_SOCKET ? socket_timeout(s, option) : 0;
  if (timeout) result = copy_socket_value(address, length, timeout, sizeof(*timeout), 0);
  else if (level == IPPROTO_TCP && s->domain == AF_INET && s->type == SOCK_STREAM)
    result = get_tcp_option(s, option, address, length);
  else if (level == SOL_SOCKET && option == SO_PEERCRED && s->domain == AF_UNIX) {
    struct unix_credentials peer = s->unix_peer;
    if (!peer.pid) peer.uid = peer.gid = (uint)-1;
    result = copy_socket_value(address, length, &peer, sizeof(peer), 0);
  }
  else if (level == SOL_SOCKET) {
    int value;
    switch (option) {
    case SO_TYPE: value = s->type; break;
    case SO_ERROR: value = s->error; break;
    case SO_DOMAIN: value = s->domain; break;
    case SO_PROTOCOL:
      value = s->domain == AF_UNIX ? 0 : s->type == SOCK_DGRAM ? IPPROTO_UDP : IPPROTO_TCP;
      break;
    case SO_REUSEADDR: value = s->reuse_address; break;
    case SO_SNDBUF: value = s->send_buffer; break;
    case SO_RCVBUF: value = s->receive_buffer; break;
    case SO_OOBINLINE: value = s->oob_inline; break;
    default: result = -92; goto out;
    }
    result = copy_socket_value(address, length, &value, sizeof(value), 0);
    if (!result && option == SO_ERROR) s->error = 0;
  } else if (s->domain == AF_INET &&
             (level == IPPROTO_IP || (s->type == SOCK_DGRAM &&
              (level == IPPROTO_UDP || level == IPPROTO_UDPLITE)))) {
    result = -92;
  } else {
    result = -95;
  }
out:
  release(&loopback.lock);
  fileclose(file);
  return result;
}

uint64
sys_linux_shutdown(void)
{
  int fd, how, result;
  argint(0, &fd); argint(1, &how);
  struct file *file = get_socket(fd, &result);
  if (!file) return result;
  struct linux_socket *s = file->socket;
  acquire(&loopback.lock);
  result = how < 0 || how > 2 ? -22 : !s->connected ? -107 : 0;
  if (!result) {
    if (how != 1) {
      s->read_closed = 1;
      s->stream_count = 0;
      if (s->domain != AF_UNIX || s->type != SOCK_DGRAM) discard_packets(s);
    }
    if (how != 0) s->write_closed = 1;
    socket_notify(s);
    if (s->peer) socket_notify(s->peer);
  }
  release(&loopback.lock);
  fileclose(file);
  return result;
}

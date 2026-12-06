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

enum {
  AF_UNSPEC = 0, AF_UNIX = 1, AF_INET = 2, AF_MAX = 46,
  SOCK_STREAM = 1, SOCK_DGRAM = 2, SOCK_RAW = 3,
  SOCK_MAX = 11, SOCK_TYPE_MASK = 15,
  IPPROTO_IP = 0, IPPROTO_TCP = 6, IPPROTO_UDP = 17, IPPROTO_UDPLITE = 136,
  IPPROTO_MAX = 263,
  SOCK_NONBLOCK = 0x800, SOCK_CLOEXEC = 0x80000,
  MSG_PEEK = 2, MSG_TRUNC = 0x20, MSG_DONTWAIT = 0x40,
  MSG_WAITALL = 0x100, MSG_NOSIGNAL = 0x4000,
  SOL_SOCKET = 1, SO_REUSEADDR = 2, SO_TYPE = 3, SO_ERROR = 4,
  SO_SNDBUF = 7, SO_RCVBUF = 8, SO_OOBINLINE = 10,
  TCP_NODELAY = 1, TCP_MAXSEG = 2, TCP_INFO = 11, TCP_CONGESTION = 13,
  SO_PEERCRED = 17, SO_RCVTIMEO_OLD = 20, SO_SNDTIMEO_OLD = 21,
  SO_PROTOCOL = 38, SO_DOMAIN = 39, SO_RCVTIMEO_NEW = 66, SO_SNDTIMEO_NEW = 67,
  UNIX_DGRAM_QUEUE_LIMIT = 32, UDP_QUEUE_LIMIT = 64, UDP_BYTES_LIMIT = 256 * 1024,
  UDP_DEFAULT_RCVBUF = 2 * 1024 * 1024,
  UNIX_DGRAM_OVERHEAD = 32,
  STREAM_LIMIT = 64 * 1024, IPV4_TCP_DEFAULT_WINDOW = 256 * 1024,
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

struct udp_chunk {
  struct udp_chunk *next;
  char data[PGSIZE - sizeof(void *)];
};

struct udp_packet {
  struct udp_packet *next;
  struct udp_chunk *data;
  struct inet_address from;
  uint len;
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
  struct linux_socket *peer, *pending_head, *pending_tail, *pending_next;
  struct linux_socket *connect_head, *connect_tail, *connect_next, *connecting_to;
  struct file *unix_pin;
  struct unix_address unix_local, unix_remote;
  struct unix_credentials unix_peer;
  struct linux_socket_poll_watch *poll_watches;
  uint pending_count, backlog;
  char *stream[STREAM_LIMIT / PGSIZE];
  uint stream_start, stream_count;
  int stream_extended;
  uint stream_extra_slots;
  char *stream_extra[];
};

// Holds the registry, queue links, and all peer pointers. User copying here
// uses the same non-sleeping copy path as pipes.
static struct {
  struct spinlock lock;
  struct linux_socket *sockets;
  uint next_port;
  uint64 next_inode;
} loopback;

_Static_assert(sizeof(struct sockaddr_in) == 16, "Linux sockaddr_in");
_Static_assert(sizeof(struct socket_time) == 16, "Linux socket timeout");
_Static_assert(sizeof(struct unix_credentials) == 12, "Linux socket peer credentials");
_Static_assert(sizeof(struct udp_chunk) == PGSIZE, "UDP chunk layout");
_Static_assert(IPV4_TCP_DEFAULT_WINDOW >= STREAM_LIMIT, "IPv4 stream capacity");
_Static_assert(!(IPV4_TCP_DEFAULT_WINDOW & (IPV4_TCP_DEFAULT_WINDOW - 1)) &&
               !(STREAM_LIMIT & (STREAM_LIMIT - 1)), "stream rings need power-of-two capacity");
_Static_assert(sizeof(struct linux_socket) +
               (IPV4_TCP_DEFAULT_WINDOW - STREAM_LIMIT) / PGSIZE * sizeof(char *) <= PGSIZE,
               "socket allocation");

static uint
stream_capacity(const struct linux_socket *s)
{
  return s->stream_extended ? IPV4_TCP_DEFAULT_WINDOW : STREAM_LIMIT;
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

static void
stream_extend_empty(struct linux_socket *s, uint window)
{
  // Explicit SO_*BUF requests are capped at STREAM_LIMIT. Only an IPv4
  // connection retaining both default buffers can need this tail storage.
  if (s->stream_count || s->stream_extended || window <= STREAM_LIMIT) return;
  s->stream_extended = 1;
}

void
linux_socket_init(void)
{
  initlock(&loopback.lock, "IPv4 loopback");
  loopback.next_port = EPHEMERAL_FIRST;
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
  for (struct udp_chunk *chunk = packet->data; chunk;) {
    struct udp_chunk *next = chunk->next;
    kfree(chunk);
    chunk = next;
  }
  kfree(packet);
}

static void
discard_packets(struct linux_socket *s)
{
  while (s->head) {
    struct udp_packet *packet = s->head;
    s->head = packet->next;
    free_packet(packet);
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

static void
socket_poll_notify(struct linux_socket *s, int events)
{
  for (struct linux_socket_poll_watch *watch = s->poll_watches; watch; watch = watch->next)
    if (watch->events & events) proc_wake_on(watch->task, &ticks);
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
    socket_poll_notify(client, LINUX_POLLERR | LINUX_POLLHUP | WRITE_EVENTS);
    wakeup(client);
  }
  if (s->peer) {
    s->peer->peer = 0;
    if (s->stream_count) s->peer->error = 104;
    socket_poll_notify(s->peer, READ_EVENTS | WRITE_EVENTS | LINUX_POLLHUP | LINUX_POLLERR);
    wakeup(s->peer);
  }
  while (s->pending_head) {
    struct linux_socket *pending = s->pending_head;
    s->pending_head = pending->pending_next;
    if (pending->peer) pending->peer->error = 104;
    close_endpoint(pending);
  }
  discard_packets(s);
  uint slots = NELEM(s->stream) + s->stream_extra_slots;
  for (uint index = 0; index < slots; index++) {
    char *page = *stream_slot(s, index * PGSIZE);
    if (page) kfree(page);
  }
  while (s->poll_watches) {
    struct linux_socket_poll_watch *watch = s->poll_watches;
    s->poll_watches = watch->next;
    watch->socket = 0;
    proc_wake_on(watch->task, &ticks);
  }
  wakeup(s);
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

int
linux_socket_poll_watchable(struct file *file)
{
  return file->type == FD_SOCKET && file->socket->domain == AF_INET;
}

// Each entry arrives with a socket file reference. The caller has already
// registered on &ticks on the blocking path. Recheck under the producer lock
// to close the race with the last readiness scan, then drop the file pins.
void
linux_socket_poll_wait(struct linux_socket_poll_watch *watches, uint count, int block)
{
  if (block) {
    struct proc *task = myproc();
    acquire(&loopback.lock);
    for (uint i = 0; i < count; i++) {
      struct linux_socket_poll_watch *watch = &watches[i];
      struct linux_socket *socket = watch->file->socket;
      if (socket_poll_events(socket) & watch->events) {
        proc_wake_on(task, &ticks);
        break;
      }
      watch->task = task;
      watch->socket = socket;
      watch->next = socket->poll_watches;
      socket->poll_watches = watch;
    }
    release(&loopback.lock);
  }

  for (uint i = 0; i < count; i++) fileclose(watches[i].file);
  if (!block) return;
  sleep();

  acquire(&loopback.lock);
  for (uint i = 0; i < count; i++) {
    struct linux_socket_poll_watch *watch = &watches[i];
    if (!watch->socket) continue; // Final close may have detached this watch.
    struct linux_socket_poll_watch **link = &watch->socket->poll_watches;
    while (*link && *link != watch) link = &(*link)->next;
    if (!*link) panic("socket poll watch missing");
    *link = watch->next;
    watch->socket = 0;
  }
  release(&loopback.lock);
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
    return type == SOCK_STREAM || type == SOCK_DGRAM ? 0 : -94;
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
  error = socketpair_type_check(family, flags & SOCK_TYPE_MASK, protocol);
  if (error) goto release_pair;
  struct file *a = filealloc(), *b = a ? filealloc() : 0;
  if (!b) {
    if (a) fileclose(a);
    error = -23;
    goto release_pair;
  }
  acquire(&loopback.lock);
  int type = flags & SOCK_TYPE_MASK;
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

// Preserve an SO_*TIMEO deadline across the kernel's internal exec checkpoint.
static int
socket_wait(struct linux_socket *channel, int nonblock, struct socket_time time)
{
  if (nonblock) return -11;
  struct proc *p = myproc();
  struct linux_wait_restart *saved = &p->wait_restart;
  if (!saved->active) {
    saved->active = 1;
    saved->timed = time.seconds || time.micros;
    saved->nr = p->trapframe->a7;
    saved->start = r_time();
    saved->sec = time.seconds;
    saved->nsec = time.micros * 1000;
  }
  if (saved->nr != p->trapframe->a7) panic("socket restart owner");
  if (saved->timed) {
    uint64 ticks_elapsed = r_time() - saved->start;
    uint64 hz = clock_frequency();
    uint64 sec = ticks_elapsed / hz;
    if (sec > (uint64)saved->sec ||
        (sec == (uint64)saved->sec &&
         clock_ticks_to_ns(ticks_elapsed % hz) >= (uint64)saved->nsec)) return -11;
    // Recheck timeout and socket readiness each tick.
    acquire(&tickslock);
    int error = sleep_prepare_interruptible(&ticks);
    release(&tickslock);
    if (error) return error;
  } else {
    int error = sleep_prepare_interruptible(channel);
    if (error) return error == -4 ? -LINUX_ERESTARTSYS : error;
  }
  release(&loopback.lock);
  sleep();
  acquire(&loopback.lock);
  return 0;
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
    wakeup(s);
  }
  release(&loopback.lock);
  fileclose(file);
  return result;
}

static int
establish_stream(struct linux_socket *s, struct linux_socket *listener,
                 struct inet_address remote, const struct unix_credentials *connector)
{
  char *incoming = 0, *outgoing = 0;
  if (s->domain == AF_INET) {
    incoming = kalloc();
    outgoing = incoming ? kalloc() : 0;
    if (!outgoing) {
      if (incoming) kfree(incoming);
      return -12;
    }
  }
  struct linux_socket *peer = new_socket(s->domain, SOCK_STREAM);
  if (!peer) {
    if (incoming) kfree(incoming);
    if (outgoing) kfree(outgoing);
    return -12;
  }
  if (connector) {
    s->unix_remote = peer->unix_local = listener->unix_local;
    peer->unix_remote = s->unix_local;
    s->unix_peer = listener->unix_peer;
    peer->unix_peer = *connector;
  } else {
    if (!s->local.ip) s->local.ip = LOCAL_ADDRESS;
    s->stream[0] = incoming;
    peer->stream[0] = outgoing;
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
  if (listener->pending_count == 1) socket_poll_notify(listener, READ_EVENTS);
  socket_poll_notify(s, WRITE_EVENTS);
  wakeup(listener);
  wakeup(s);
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
      socket_poll_notify(client, LINUX_POLLERR | LINUX_POLLHUP | WRITE_EVENTS);
      wakeup(client);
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
    int error = socket_wait(listener, 0, s->send_time);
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
    int error = socket_wait(listener, nonblock, s->send_time);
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
  struct file *accepted = filealloc();
  if (!accepted) {
    fileclose(file);
    return -23;
  }
  int nonblock = filegetflags(file) & SOCK_NONBLOCK;
  struct linux_socket *s = file->socket;
  acquire(&loopback.lock);
  if (s->type == SOCK_DGRAM) result = -95;
  else result = !s->listening ? -22 : 0;
  while (!result && !s->pending_head)
    result = socket_wait(s, nonblock, s->receive_time);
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
      wakeup(s);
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
  int count, next;
  uint64 used;
  int kernel_source;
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

static struct udp_packet *
make_datagram(struct socket_iov *iov, uint len, struct inet_address from, int *error)
{
  struct udp_packet *packet = (void *)kalloc();
  if (!packet) { *error = -12; return 0; }
  *packet = (struct udp_packet){.from = from, .len = len};
  struct udp_chunk **link = &packet->data;
  for (uint left = len; left;) {
    struct udp_chunk *chunk = (void *)kalloc();
    if (!chunk) { *error = -12; free_packet(packet); return 0; }
    *link = chunk;
    chunk->next = 0;
    uint n = left < sizeof(chunk->data) ? left : sizeof(chunk->data);
    *error = socket_copy(iov, chunk->data, n, 0);
    if (*error) { free_packet(packet); return 0; }
    link = &chunk->next;
    left -= n;
  }
  return packet;
}

static void
queue_datagram(struct linux_socket *dest, struct udp_packet *packet)
{
  int was_empty = dest->domain == AF_INET && !dest->head;
  if (dest->tail) dest->tail->next = packet;
  else dest->head = packet;
  dest->tail = packet;
  dest->packets++;
  dest->bytes += packet->len;
  if (was_empty) socket_poll_notify(dest, READ_EVENTS);
  wakeup(dest);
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
    int error = socket_wait(s, nonblock, s->send_time);
    if (error) return error;
  }
  int error;
  struct udp_packet *packet = make_datagram(iov, len, (struct inet_address){0}, &error);
  if (!packet) return error;
  queue_datagram(dest, packet);
  return len;
}

static int
udp_queue_full(const struct linux_socket *s, uint len)
{
  return s->packets >= UDP_QUEUE_LIMIT || s->bytes + len > s->receive_buffer;
}

static long
send_datagram(struct linux_socket *s, struct socket_iov *iov, uint len,
              const struct inet_address *address, int nonblock)
{
  if (s->domain == AF_UNIX) return send_unix_datagram(s, iov, len, nonblock);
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
  // Validate and copy the datagram before publishing it or reporting a drop.
  int error;
  struct udp_packet *packet = make_datagram(iov, len, from, &error);
  if (!packet) return error;
  if (dest && dest != s && !dest->read_closed && len <= dest->receive_buffer &&
      udp_queue_full(dest, len) && !nonblock && boot_info.cpu_count == 1 &&
      proc_sched_policy(0) == SCHED_OTHER) {
    // The file pins the sender. Resolve the receiver again after dropping
    // the registry lock because it can close or rebind during the yield.
    release(&loopback.lock);
    yield();
    acquire(&loopback.lock);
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
      socket_poll_notify(s, LINUX_POLLERR);
      wakeup(s);
    }
    free_packet(packet);
    return len;
  }
  queue_datagram(dest, packet);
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
    int error = socket_wait(s, nonblock, s->receive_time);
    if (error) return error;
  }
  struct udp_packet *packet = s->head;
  uint n = len < packet->len ? len : packet->len;
  uint left = n;
  for (struct udp_chunk *chunk = packet->data; left; chunk = chunk->next) {
    uint part = left < sizeof(chunk->data) ? left : sizeof(chunk->data);
    int error = socket_copy(iov, chunk->data, part, 1);
    if (error) return error;
    left -= part;
  }
  int error = !address ? 0 : s->domain == AF_UNIX ?
    copy_socket_value(address, length, 0, 0, 1) :
    write_address(address, length, packet->from);
  if (error) return error;
  long result = flags & MSG_TRUNC ? packet->len : n;
  if (!(flags & MSG_PEEK)) {
    s->head = packet->next;
    if (!s->head) s->tail = 0;
    s->packets--;
    s->bytes -= packet->len;
    free_packet(packet);
    if (s->domain == AF_UNIX && s->peer) wakeup(s->peer);
  }
  return result;
}

// Nonblocking/exceptional operations return the committed prefix, if any.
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
      int error = socket_wait(s, nonblock, s->send_time);
      if (error) return done ? (long)done : error;
      continue;
    }
    stream_extend_empty(peer, window);
    uint end = (peer->stream_start + peer->stream_count) & (stream_capacity(peer) - 1);
    uint offset = end % PGSIZE;
    char **page = stream_slot(peer, end);
    if (!*page && !(*page = kalloc())) return done ? (long)done : -12;
    uint n = window - peer->stream_count;
    if (n > PGSIZE - offset) n = PGSIZE - offset;
    if (n > len - done) n = len - done;
    int error = socket_copy(iov, *page + offset, n, 0);
    if (error) return done ? (long)done : error;
    peer->stream_count += n;
    done += n;
    if (peer->stream_count == n && peer->poll_watches)
      socket_poll_notify(peer, READ_EVENTS);
    wakeup(peer);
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
      int error = socket_wait(s, nonblock, s->receive_time);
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
    uint n = PGSIZE - offset;
    if (n > ready) n = ready;
    if (n > len - done) n = len - done;
    int error = socket_copy(iov, *stream_slot(s, start) + offset, n, 1);
    if (error) return done ? (long)done : error;
    if (!(flags & MSG_PEEK)) {
      uint before = s->stream_count;
      s->stream_start = (s->stream_start + n) & (capacity - 1);
      s->stream_count -= n;
      if (!s->stream_count) s->stream_start = 0;
      if (s->peer) {
        if (s->peer->poll_watches) {
          uint window = stream_window(s->peer);
          if (before >= window && s->stream_count < window)
            socket_poll_notify(s->peer, WRITE_EVENTS);
        }
        wakeup(s->peer);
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
    result = socket_wait(s, nonblock, writing ? s->send_time : s->receive_time);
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

uint64
sys_linux_sendto(void)
{
  int fd, flags, addrlen, family, result;
  uint64 buffer, len, address;
  argint(0, &fd); argaddr(1, &buffer); argaddr(2, &len);
  argint(3, &flags); argaddr(4, &address); argint(5, &addrlen);
  if (flags & ~(MSG_DONTWAIT | MSG_NOSIGNAL)) return -95;
  struct file *file = get_socket(fd, &result);
  if (!file) return result;
  struct inet_address remote, *dest = 0;
  if (address && file->socket->type == SOCK_DGRAM) {
    if (file->socket->domain == AF_UNIX) { fileclose(file); return -95; }
    result = addrlen < 0 ? -22 : read_address(address, addrlen, &remote, &family);
    if (!result && family != AF_INET) result = -97;
    if (result) { fileclose(file); return result; }
    dest = &remote;
  }
  if (len > 0x7ffff000UL) len = 0x7ffff000UL;
  struct file_iovec vector = {buffer, len}, *pages[] = {&vector};
  struct socket_iov iov = {.pages = pages, .count = 1};
  long n = socket_io(file, &iov, len, 1, flags, dest, 0, 0);
  fileclose(file);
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
  struct file *file = get_socket(fd, &result);
  if (!file) return result;
  if (len > 0x7ffff000UL) len = 0x7ffff000UL;
  struct file_iovec vector = {buffer, len}, *pages[] = {&vector};
  struct socket_iov iov = {.pages = pages, .count = 1};
  long n = socket_io(file, &iov, len, 0, flags, 0, address, addrlen);
  fileclose(file);
  return n;
}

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
  uint limit = s->type == SOCK_STREAM ? STREAM_LIMIT : UDP_BYTES_LIMIT;
  uint size = value < 0 ? 0 : (uint)value;
  size = size > limit / 2 ? limit : size * 2;
  if (size < PGSIZE) size = PGSIZE;
  if (option == SO_SNDBUF) {
    s->send_buffer = size;
    if (s->poll_watches) socket_poll_notify(s, socket_poll_events(s) & WRITE_EVENTS);
    wakeup(s);
  } else {
    s->receive_buffer = size;
    if (s->peer) {
      if (s->peer->poll_watches)
        socket_poll_notify(s->peer, socket_poll_events(s->peer) & WRITE_EVENTS);
      wakeup(s->peer);
    }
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
    if (s->poll_watches) socket_poll_notify(s, socket_poll_events(s));
    wakeup(s);
    if (s->peer) {
      if (s->peer->poll_watches) socket_poll_notify(s->peer, socket_poll_events(s->peer));
      wakeup(s->peer);
    }
  }
  release(&loopback.lock);
  fileclose(file);
  return result;
}

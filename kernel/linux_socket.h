#ifndef WHU_LINUX_SOCKET_H
#define WHU_LINUX_SOCKET_H

#define LINUX_IPV4_DGRAM_PAYLOAD_MAX 65507U

struct file;
struct file_iovec;
struct linux_socket;
struct proc;

struct linux_socket_poll_watch {
  struct file *file;
  int events;
  // Linked under the loopback lock only for the duration of a wait.
  struct linux_socket *socket;
  struct linux_socket_poll_watch *next;
  struct proc *task;
};

void linux_socket_init(void);
void linux_socket_close(struct linux_socket *);
int linux_socket_poll(struct linux_socket *);
int linux_socket_poll_watchable(struct file *);
void linux_socket_poll_wait(struct linux_socket_poll_watch *, uint, int);
uint64 linux_socket_inode(struct linux_socket *);
long linux_socket_vector(struct file *, struct file_iovec **, int, int, int);
long linux_socket_file_vector(struct file *, struct file_iovec **, int, int);

uint64 sys_linux_socket(void);
uint64 sys_linux_socketpair(void);
uint64 sys_linux_bind(void);
uint64 sys_linux_listen(void);
uint64 sys_linux_accept(void);
uint64 sys_linux_accept4(void);
int linux_unix_path_write_access(const char *);
int linux_unix_socket_create(const char *, struct file *);
int linux_unix_socket_lookup(const char *, struct file *);
void linux_unix_socket_put(struct file *);
uint64 sys_linux_connect(void);
uint64 sys_linux_getsockname(void);
uint64 sys_linux_getpeername(void);
uint64 sys_linux_sendto(void);
uint64 sys_linux_recvfrom(void);
uint64 sys_linux_setsockopt(void);
uint64 sys_linux_getsockopt(void);
uint64 sys_linux_shutdown(void);

#endif

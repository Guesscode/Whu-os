#ifndef WHU_LINUX_SOCKET_H
#define WHU_LINUX_SOCKET_H

#define LINUX_IPV4_DGRAM_PAYLOAD_MAX 65507U

struct file;
struct file_iovec;
struct linux_socket;
struct proc;

void linux_socket_init(void);
int linux_socket_ioctl(uint request, uint64 address);
int linux_socket_user_ready(struct proc *, int);
void linux_socket_close(struct linux_socket *);
int linux_socket_poll(struct linux_socket *);
int linux_socket_fd_events(struct proc *, int);
int linux_socket_fd_events_irqoff(struct proc *, int);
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
uint64 sys_linux_sendmsg(void);
uint64 sys_linux_recvmsg(void);
uint64 sys_linux_sendmmsg(void);
uint64 sys_linux_recvmmsg(void);
uint64 sys_linux_setsockopt(void);
uint64 sys_linux_getsockopt(void);
uint64 sys_linux_shutdown(void);

#endif

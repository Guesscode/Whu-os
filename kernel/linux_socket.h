#ifndef WHU_LINUX_SOCKET_H
#define WHU_LINUX_SOCKET_H

struct file;
struct file_iovec;
struct linux_socket;

void linux_socket_init(void);
void linux_socket_close(struct linux_socket *);
int linux_socket_poll(struct linux_socket *);
uint64 linux_socket_inode(struct linux_socket *);
long linux_socket_vector(struct file *, struct file_iovec **, int, int, int);

uint64 sys_linux_socket(void);
uint64 sys_linux_socketpair(void);
uint64 sys_linux_bind(void);
uint64 sys_linux_listen(void);
uint64 sys_linux_accept(void);
uint64 sys_linux_accept4(void);
uint64 sys_linux_connect(void);
uint64 sys_linux_getsockname(void);
uint64 sys_linux_getpeername(void);
uint64 sys_linux_sendto(void);
uint64 sys_linux_recvfrom(void);
uint64 sys_linux_setsockopt(void);
uint64 sys_linux_getsockopt(void);
uint64 sys_linux_shutdown(void);

#endif

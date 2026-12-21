#ifndef HOST_STUB_SYS_SOCKET_H
#define HOST_STUB_SYS_SOCKET_H
#include <sys/types.h>
#define AF_UNIX 1
#define SOCK_STREAM 1
#define SOCK_CLOEXEC 1
#define MSG_NOSIGNAL 0
int socketpair(int domain, int type, int protocol, int sv[2]);
ssize_t send(int fd, const void *buf, size_t len, int flags);
ssize_t recv(int fd, void *buf, size_t len, int flags);
#endif

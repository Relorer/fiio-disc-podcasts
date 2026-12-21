#include <stddef.h>
#include <sys/types.h>
#include <signal.h>
int kill(pid_t pid, int sig);
void explicit_bzero(void *ptr, size_t len);
#ifndef SIGKILL
#define SIGKILL 9
#endif
#include <fcntl.h>
#include <unistd.h>
#ifndef O_CLOEXEC
#define O_CLOEXEC 0x2000000
#endif
#ifndef O_NONBLOCK
#define O_NONBLOCK 0x4000
#endif
#ifndef F_SETFL
#define F_SETFL 4
#endif
#ifndef ESTRPIPE
#define ESTRPIPE 86
#endif
struct sigaction { void (*sa_handler)(int); unsigned long sa_mask; int sa_flags; void (*sa_restorer)(void); };
int sigemptyset(void *set);
int sigaction(int sig, const struct sigaction *act, struct sigaction *old);
void sync(void);
ssize_t readlink(const char *path, char *buf, size_t size);
int fcntl(int fd, int cmd, ...);
int fork(void);
int setpgid(pid_t pid, pid_t pgid);



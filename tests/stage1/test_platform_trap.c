// Model a system filter inherited by an Android application. The runtime
// must report a rejected operation, never reissue it from the handler.
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/epoll.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(int argc, char **argv) {
    if (argc == 1) {
        if (syscall(SYS_getppid) != -1 || errno != ENOSYS) return 1;
#if defined(__x86_64__)
        assert(syscall(SYS_getpgrp) == getpgid(0));
        int fd = open("/bin/true", O_RDONLY | O_CLOEXEC);
        assert(fd >= 0);
        assert(syscall(SYS_dup2, fd, fd) == fd);
        assert(fcntl(fd, F_GETFD) & FD_CLOEXEC);
        assert(syscall(SYS_dup2, fd, 40) == 40);
        assert(fcntl(40, F_GETFD) == 0);
        close(40);
        close(fd);
        assert(syscall(SYS_dup2, fd, fd) == -1 && errno == EBADF);
        struct pollfd item = {STDOUT_FILENO, POLLOUT, 0};
        assert(syscall(SYS_poll, &item, 1, 200) == 1 && (item.revents & POLLOUT));
        assert(syscall(SYS_poll, NULL, 0, 0) == 0);
        int ep = epoll_create1(EPOLL_CLOEXEC);
        struct epoll_event event;
        assert(ep >= 0 && syscall(SYS_epoll_wait, ep, &event, 1, 0) == 0);
        close(ep);
#endif
        puts("PLATFORM_TRAP_PASS");
        return 0;
    }
    struct sock_filter rules[] = {
        BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(struct seccomp_data, nr)),
#if defined(__x86_64__)
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getpgrp, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_dup2, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_poll, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP),
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_epoll_wait, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP),
#endif
        BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, SYS_getppid, 0, 1),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_TRAP),
        BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
    };
    struct sock_fprog filter = {sizeof rules / sizeof rules[0], rules};
    if (prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) ||
        prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &filter)) return 2;
    execv(argv[1], argv + 1);
    perror("execv");
    return 3;
}

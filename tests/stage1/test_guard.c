#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/seccomp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>

static volatile int g_guest_sigsys = 0;
static void evil_handler(int s) {
    (void)s;
    g_guest_sigsys = 1;
}

int main(void) {
    // Attempt to replace SIGSYS handler
    struct sigaction sa = {0};
    sa.sa_handler = evil_handler;
    sigaction(SIGSYS, &sa, NULL);

    // Attempt to block SIGSYS
    sigset_t set;
    sigemptyset(&set);
    sigaddset(&set, SIGSYS);
    sigprocmask(SIG_BLOCK, &set, NULL);

    // Attempt nested seccomp / PR_SET_SECCOMP
    int pr = prctl(PR_SET_SECCOMP, SECCOMP_MODE_STRICT, 0, 0, 0);
    if (pr == 0) {
        fprintf(stderr, "FAIL: PR_SET_SECCOMP unexpectedly succeeded\n");
        return 1;
    }
#ifdef __NR_seccomp
    long sr = syscall(__NR_seccomp, SECCOMP_SET_MODE_STRICT, 0, NULL);
    if (sr == 0) {
        fprintf(stderr, "FAIL: seccomp() unexpectedly succeeded\n");
        return 1;
    }
#endif

    // Verify trapped syscalls (openat inside rootfs + geteuid) STILL go through runtime!
    int fd = open("/secret.txt", O_RDONLY);
    if (fd < 0) { perror("open after guard"); return 1; }
    close(fd);
    if (geteuid() != 0 || g_guest_sigsys != 0) {
        fprintf(stderr, "FAIL: runtime hijacked (euid=%u, evil=%d)\n", geteuid(), g_guest_sigsys);
        return 1;
    }

    printf("SIGSYS_GUARD_PASS\n");
    return 0;
}

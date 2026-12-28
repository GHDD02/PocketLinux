#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <unistd.h>

int main(void) {
    if (getuid() != 0 || geteuid() != 0 || getgid() != 0 || getegid() != 0) {
        fprintf(stderr, "FAIL: expected uid/euid/gid/egid == 0\n");
        return 1;
    }

    const char* path = "/tmp/fk_test";
    unlink(path);
    int fd = open(path, O_CREAT | O_RDWR | O_TRUNC, 0644);
    if (fd < 0) { perror("open fk_test"); return 1; }
    if (write(fd, "abc", 3) != 3) { perror("write"); return 1; }

    if (chown(path, 1234, 5678) != 0) { perror("chown"); return 1; }
    if (chmod(path, 04755) != 0) { perror("chmod"); return 1; }

    struct stat st = {0};
    if (stat(path, &st) != 0) { perror("stat"); return 1; }
    if (st.st_uid != 1234 || st.st_gid != 5678 || (st.st_mode & 07777) != 04755) {
        fprintf(stderr, "FAIL stat: uid=%u gid=%u mode=%o\n", st.st_uid, st.st_gid, st.st_mode & 07777);
        return 1;
    }

    struct stat fst = {0};
    if (fstat(fd, &fst) != 0) { perror("fstat"); return 1; }
    close(fd);
    if (fst.st_uid != 1234 || fst.st_gid != 5678 || (fst.st_mode & 07777) != 04755) {
        fprintf(stderr, "FAIL fstat: uid=%u gid=%u mode=%o\n", fst.st_uid, fst.st_gid, fst.st_mode & 07777);
        return 1;
    }

    struct stat lst = {0};
    if (lstat(path, &lst) != 0 || lst.st_uid != 1234 || lst.st_gid != 5678) {
        fprintf(stderr, "FAIL lstat\n");
        return 1;
    }

#ifdef __NR_statx
    struct statx stx = {0};
    if (syscall(__NR_statx, AT_FDCWD, path, 0, STATX_BASIC_STATS, &stx) != 0) {
        perror("statx");
        return 1;
    }
    if (stx.stx_uid != 1234 || stx.stx_gid != 5678 || (stx.stx_mode & 07777) != 04755) {
        fprintf(stderr, "FAIL statx: uid=%u gid=%u mode=%o\n", stx.stx_uid, stx.stx_gid, stx.stx_mode & 07777);
        return 1;
    }
#endif

    // Verify FIFO creation
    umask(0007);  // Keep the requested group bits on every build host.
    unlink("/tmp/fk_fifo");
    if (mkfifo("/tmp/fk_fifo", 0660) != 0) { perror("mkfifo"); return 1; }
    if (stat("/tmp/fk_fifo", &st) != 0 || !S_ISFIFO(st.st_mode)) {
        fprintf(stderr, "FAIL fifo mode=%o\n", st.st_mode);
        return 1;
    }

    // Verify char-device placeholder via mknod (succeeds without root via xattr!)
    unlink("/tmp/fk_chr");
    if (mknod("/tmp/fk_chr", S_IFCHR | 0660, makedev(1, 3)) != 0) { perror("mknod chr"); return 1; }
    if (stat("/tmp/fk_chr", &st) != 0 || !S_ISCHR(st.st_mode) || (st.st_mode & 0777) != 0660) {
        fprintf(stderr, "FAIL chr placeholder mode=%o\n", st.st_mode);
        return 1;
    }

    unlink(path);
    unlink("/tmp/fk_fifo");
    unlink("/tmp/fk_chr");
    printf("FAKEROOT_PASS\n");
    return 0;
}

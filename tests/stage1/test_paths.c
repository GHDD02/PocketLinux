#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(void) {
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) { perror("readlink /proc/self/exe"); return 1; }
    exe[n] = '\0';
    printf("exe=%s\n", exe);
    if (strcmp(exe, "/tests/test_paths") != 0) {
        fprintf(stderr, "FAIL: expected /tests/test_paths, got %s\n", exe);
        return 1;
    }

    // Escape attempt via ../../../../..
    int fd = open("/../../../../../../secret.txt", O_RDONLY);
    if (fd < 0) { perror("open escaped secret.txt"); return 1; }
    char buf[128] = {0};
    ssize_t r = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (r <= 0 || strstr(buf, "INSIDE_ROOTFS") == NULL) {
        fprintf(stderr, "FAIL: escape read gave '%s'\n", buf);
        return 1;
    }
    printf("escape_ok=%s", buf);

    // Absolute symlink inside rootfs
    char linkbuf[4096];
    ssize_t ln = readlink("/tests/abs_link", linkbuf, sizeof(linkbuf) - 1);
    if (ln <= 0) { perror("readlink abs_link"); return 1; }
    linkbuf[ln] = '\0';
    printf("abs_link_target=%s\n", linkbuf);
    fd = open("/tests/abs_link", O_RDONLY);
    if (fd < 0) { perror("open abs_link"); return 1; }
    memset(buf, 0, sizeof(buf));
    r = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (r <= 0 || strstr(buf, "INSIDE_ROOTFS") == NULL) {
        fprintf(stderr, "FAIL: abs_link read '%s'\n", buf);
        return 1;
    }

    // Relative symlink inside rootfs
    fd = open("/tests/rel_link", O_RDONLY);
    if (fd < 0) { perror("open rel_link"); return 1; }
    memset(buf, 0, sizeof(buf));
    r = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (r <= 0 || strstr(buf, "INSIDE_ROOTFS") == NULL) {
        fprintf(stderr, "FAIL: rel_link read '%s'\n", buf);
        return 1;
    }

    // Verify /proc/self/fd/N maps back inside rootfs
    fd = open("/secret.txt", O_RDONLY);
    if (fd < 0) { perror("open /secret.txt"); return 1; }
    char fdlink[64], fdtarget[4096];
    snprintf(fdlink, sizeof(fdlink), "/proc/self/fd/%d", fd);
    ssize_t fn = readlink(fdlink, fdtarget, sizeof(fdtarget) - 1);
    close(fd);
    if (fn <= 0) { perror("readlink fd"); return 1; }
    fdtarget[fn] = '\0';
    printf("fd_target=%s\n", fdtarget);
    if (strcmp(fdtarget, "/secret.txt") != 0) {
        fprintf(stderr, "FAIL: fd_target expected /secret.txt, got %s\n", fdtarget);
        return 1;
    }

    // Verify chdir + getcwd stay inside virtual root
    if (chdir("/tests") != 0) { perror("chdir /tests"); return 1; }
    char cwd[4096];
    if (!getcwd(cwd, sizeof(cwd)) || strcmp(cwd, "/tests") != 0) {
        fprintf(stderr, "FAIL: getcwd expected /tests, got %s\n", cwd);
        return 1;
    }
    if (chdir("../../../../../..") != 0 || !getcwd(cwd, sizeof(cwd)) || strcmp(cwd, "/") != 0) {
        fprintf(stderr, "FAIL: escaped chdir getcwd='%s'\n", cwd);
        return 1;
    }
    printf("PATHS_PASS\n");
    return 0;
}

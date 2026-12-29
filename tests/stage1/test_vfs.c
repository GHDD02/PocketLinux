#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/xattr.h>
#include <unistd.h>

static int failures;
#define CHECK(expr) do { \
    errno = 0; \
    if (!(expr)) { \
        fprintf(stderr, "line %d: %s (%s)\n", __LINE__, #expr, strerror(errno)); \
        ++failures; \
    } \
} while (0)

static void check_paths(void) {
    struct stat st;
    CHECK(stat("data/", &st) == -1 && errno == ENOTDIR);
    CHECK(stat("data/.", &st) == -1 && errno == ENOTDIR);
    CHECK(stat("data/../data", &st) == -1 && errno == ENOTDIR);
    CHECK(stat("missing/../data", &st) == -1 && errno == ENOENT);
    CHECK(mkdir("dir/", 0755) == 0);
    CHECK(symlink("/tmp/vfs/dir", "absolute") == 0);
    CHECK(lstat("absolute/", &st) == 0 && S_ISDIR(st.st_mode));
    CHECK(symlink("data", "relative") == 0);
    CHECK(unlink("relative/") == -1 && errno == ENOTDIR);
    CHECK(lstat("relative", &st) == 0 && S_ISLNK(st.st_mode));
    CHECK(symlink("missing-target", "dangling") == 0);
    int fd = open("dangling", O_CREAT | O_EXCL | O_WRONLY, 0600);
    int open_error = errno;
    CHECK(fd == -1 && open_error == EEXIST);
    if (fd >= 0) close(fd);
    CHECK(lstat("missing-target", &st) == -1 && errno == ENOENT);
    char buf[64];
    fd = open("dangling", O_PATH | O_NOFOLLOW);
    CHECK(fd >= 0);
    CHECK(readlinkat(fd, "", buf, sizeof(buf)) == 14 && !memcmp(buf, "missing-target", 14));
    close(fd);
    fd = open("data", O_RDONLY);
    CHECK(fd >= 0);
    CHECK(fstatat(fd, "../data", &st, 0) == -1 && errno == ENOTDIR);
    char proc[80];
    snprintf(proc, sizeof(proc), "/proc/self/fd/%d", fd);
    CHECK(readlink(proc, buf, 6) == 6 && !memcmp(buf, "/tmp/v", 6));
    close(fd);
    CHECK(fstatat(fd, "data", &st, 0) == -1 && errno == EBADF);
    CHECK(symlink("cycle", "cycle") == 0);
    CHECK(stat("cycle", &st) == -1 && errno == ELOOP);
}

static void check_metadata(void) {
    struct stat st;
    umask(0027);
    CHECK(mkdirat(AT_FDCWD, "mode-dir", 0777) == 0);
    CHECK(stat("mode-dir", &st) == 0 && (st.st_mode & 07777) == 0750);
    CHECK(mkdir("limited", 0500) == 0);
    CHECK(stat("limited", &st) == 0 && (st.st_mode & 07777) == 0500);
    CHECK(umask(0027) == 0027);
    int fd = open("new", O_CREAT | O_RDWR, 0444);
    CHECK(fd >= 0);
    CHECK(fstat(fd, &st) == 0 && (st.st_mode & 07777) == 0440);
    CHECK(fchmod(fd, 0640) == 0 && fchown(fd, 123, 456) == 0);
    close(fd);
    fd = open("new", O_WRONLY | O_CREAT | O_APPEND, 0400);
    CHECK(fd >= 0);
    CHECK(fstat(fd, &st) == 0 && (st.st_mode & 07777) == 0640 && st.st_uid == 123 && st.st_gid == 456);
#ifdef SYS_fchmodat2
    // Debian systemd-sysusers copies permissions to an already open file.
    CHECK(syscall(SYS_fchmodat2, fd, "", 0600, AT_EMPTY_PATH) == 0);
    CHECK(fstat(fd, &st) == 0 && (st.st_mode & 07777) == 0600 && st.st_uid == 123);
    CHECK(syscall(SYS_fchmodat2, fd, "", 0640, AT_EMPTY_PATH) == 0);
    CHECK(syscall(SYS_fchmodat2, fd, "", 0666, 0) == -1 && errno == ENOENT);
    CHECK(syscall(SYS_fchmodat2, -1, "", 0600, AT_EMPTY_PATH) == -1 && errno == EBADF);
#endif
    close(fd);
    fd = open("new", O_PATH);
    CHECK(fd >= 0);
    CHECK(fstatat(fd, "", &st, AT_EMPTY_PATH) == 0 && st.st_uid == 123 && st.st_gid == 456);
#ifdef SYS_fchmodat2
    CHECK(syscall(SYS_fchmodat2, fd, "", 0470, AT_EMPTY_PATH) == 0);
    CHECK(stat("new", &st) == 0 && (st.st_mode & 07777) == 0470);
    CHECK(fchmod(fd, 0644) == -1 && errno == EBADF);
#endif
    CHECK(fchownat(fd, "", 890, (gid_t)-1, AT_EMPTY_PATH) == 0);
    CHECK(stat("new", &st) == 0 && st.st_uid == 890 && st.st_gid == 456);
    close(fd);
    CHECK(link("new", "hard") == 0);
    CHECK(rename("new", "replaced") == 0);
    CHECK(chmod("hard", 04700) == 0);
    CHECK(stat("replaced", &st) == 0 && st.st_nlink == 2 && (st.st_mode & 07777) == 04700);
    CHECK(setegid(55) == 0 && seteuid(44) == 0);
    fd = open("owned", O_CREAT | O_EXCL | O_RDWR, 0666);
    CHECK(fd >= 0);
    CHECK(fstat(fd, &st) == 0 && st.st_uid == 44 && st.st_gid == 55 && (st.st_mode & 0777) == 0640);
    close(fd);
    CHECK(mkdir("owned-dir", 0755) == 0);
    CHECK(stat("owned-dir", &st) == 0 && st.st_uid == 44 && st.st_gid == 55);
    CHECK(seteuid(0) == 0 && setegid(0) == 0);
    umask(0022);
}

static void check_xattrs(void) {
    const char *path = "/tmp/vfs/replaced";
    int fd = open(path, O_RDONLY);
    CHECK(fd >= 0);
    const char key[] = "user.plx-test";
    char buf[64];
    CHECK(setxattr(path, key, "ok", 2, XATTR_CREATE) == 0);
    CHECK(fgetxattr(fd, key, buf, sizeof(buf)) == 2 && !memcmp(buf, "ok", 2));
    CHECK(symlink(path, "metadata") == 0);
    CHECK(getxattr("metadata", key, buf, sizeof(buf)) == 2 && !memcmp(buf, "ok", 2));
    CHECK(lgetxattr("metadata", key, buf, sizeof(buf)) == -1 && errno == ENODATA);
    CHECK(fsetxattr(fd, "user.plx.stat", "bad", 3, 0) == -1 && errno == EPERM);
    CHECK(getxattr(path, "user.plx.stat", NULL, 0) == -1 && errno == ENODATA);
    CHECK(removexattr(path, "user.plx.stat") == -1 && errno == ENODATA);
    ssize_t size = listxattr(path, NULL, 0);
    CHECK(size >= (ssize_t)sizeof(key));
    CHECK(flistxattr(fd, buf, 1) == -1 && errno == ERANGE);
    // Exercise the long list path too, including a request for the exact size.
    for (int i = 0; i < 32; ++i) {
        snprintf(buf, sizeof(buf), "user.pocketlinux.attribute%d", i);
        CHECK(fsetxattr(fd, buf, "x", 1, 0) == 0);
    }
    size = flistxattr(fd, NULL, 0);
    CHECK(size > 512 && size <= 65536);
    if (size > 512 && size <= 65536) {
        char *names = malloc(size);
        CHECK(listxattr(path, names, size) == size);
        int found = 0;
        for (ssize_t i = 0; i < size; i += strlen(names + i) + 1) {
            CHECK(strcmp(names + i, "user.plx.stat") != 0);
            if (!strcmp(names + i, key)) found++;
        }
        CHECK(found == 1);
        free(names);
    }
    CHECK(system("/bin/cp -a /tmp/vfs/replaced /tmp/vfs/copy") == 0);
    CHECK(getxattr("copy", key, buf, sizeof(buf)) == 2 && !memcmp(buf, "ok", 2));
    CHECK(removexattr("hard", key) == 0);
    CHECK(fgetxattr(fd, key, buf, sizeof(buf)) == -1 && errno == ENODATA);
    struct stat st;
    CHECK(stat("copy", &st) == 0 && st.st_uid == 890 && st.st_gid == 456 && (st.st_mode & 07777) == 04700);
    CHECK(fstat(fd, &st) == 0 && st.st_uid == 890 && st.st_gid == 456 && (st.st_mode & 07777) == 04700);
    close(fd);
}

static void check_events(void) {
    int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    CHECK(fd >= 0);
    int wd = inotify_add_watch(fd, "absolute", IN_MOVED_FROM | IN_MOVED_TO | IN_CREATE | IN_DELETE);
    CHECK(wd >= 0);
    int symlink_wd = inotify_add_watch(fd, "absolute", IN_DONT_FOLLOW | IN_DELETE_SELF);
    CHECK(symlink_wd >= 0 && symlink_wd != wd);
    int file = open("dir/before", O_CREAT | O_EXCL | O_WRONLY, 0600);
    CHECK(file >= 0);
    close(file);
    CHECK(rename("dir/before", "dir/after") == 0);
    CHECK(unlink("dir/after") == 0);
    CHECK(unlink("absolute") == 0);
    char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
    ssize_t n = read(fd, buf, sizeof(buf));
    unsigned mask = 0, cookie = 0;
    int removed_link = 0;
    for (ssize_t i = 0; i < n;) {
        const struct inotify_event *event = (const struct inotify_event *)(buf + i);
        if (event->wd == wd) {
            mask |= event->mask;
            if (event->mask & IN_MOVED_FROM) cookie = event->cookie;
            if (event->mask & IN_MOVED_TO) CHECK(cookie && event->cookie == cookie);
        }
        if (event->wd == symlink_wd && (event->mask & IN_DELETE_SELF)) removed_link = 1;
        i += sizeof(*event) + event->len;
    }
    const unsigned expected = IN_CREATE | IN_MOVED_FROM | IN_MOVED_TO | IN_DELETE;
    CHECK((mask & expected) == expected && removed_link);
    close(fd);
}

static void check_phone_storage(void) {
    // The test runner supplies a disposable sibling directory as shared phone storage.
    int fd = open("/mnt/phone/shared", O_CREAT | O_EXCL | O_RDWR, 0600);
    CHECK(fd >= 0);
    CHECK(write(fd, "ok", 2) == 2);
    CHECK(fchmod(fd, 0400) == 0);
    close(fd);
    CHECK(chdir("/mnt/phone") == 0);
    char cwd[128];
    CHECK(getcwd(cwd, sizeof(cwd)) && !strcmp(cwd, "/mnt/phone"));
    fd = open("shared", O_RDONLY);
    CHECK(fd >= 0 && read(fd, cwd, 2) == 2 && !memcmp(cwd, "ok", 2));
    close(fd);
}

int main(void) {
    if (mkdir("/tmp/vfs", 0755) || chdir("/tmp/vfs")) return 1;
    int fd = open("data", O_CREAT | O_EXCL | O_WRONLY, 0644);
    if (fd < 0) return 1;
    close(fd);
    check_paths();
    check_metadata();
    check_events();
    check_xattrs();
    check_phone_storage();
    if (failures) return 1;
    puts("VFS_PASS paths metadata hardlinks inotify xattrs");
    return 0;
}

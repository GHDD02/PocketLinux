#include <fcntl.h>
#include <pthread.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

static void* worker_fork_exec(void* arg) {
    (void)arg;
    pid_t pid = fork();
    if (pid < 0) return (void*)1;
    if (pid == 0) {
        execl("/bin/true", "true", (char*)NULL);
        _exit(127);
    }
    int st = 0;
    if (waitpid(pid, &st, 0) != pid || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        return (void*)2;
    }
    return NULL;
}

int main(void) {
    pid_t pid = -1;
    char* argv[] = {"/bin/true", NULL};
    int rc = posix_spawn(&pid, "/bin/true", NULL, NULL, argv, environ);
    if (rc != 0 || pid <= 0) {
        fprintf(stderr, "posix_spawn failed: rc=%d pid=%d\n", rc, (int)pid);
        return 1;
    }
    int st = 0;
    if (waitpid(pid, &st, 0) != pid || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        fprintf(stderr, "posix_spawn waitpid failed: status=0x%x\n", st);
        return 2;
    }

    pid_t vpid = vfork();
    if (vpid < 0) {
        perror("vfork");
        return 3;
    }
    if (vpid == 0) {
        execl("/bin/true", "true", (char*)NULL);
        _exit(127);
    }
    st = 0;
    if (waitpid(vpid, &st, 0) != vpid || !WIFEXITED(st) || WEXITSTATUS(st) != 0) {
        fprintf(stderr, "vfork waitpid failed: status=0x%x\n", st);
        return 4;
    }

    // Worker pthread fork()+execve() test (kernel resets sigaltstack on CLONE_THREAD).
    pthread_t th;
    if (pthread_create(&th, NULL, worker_fork_exec, NULL) != 0) {
        perror("pthread_create");
        return 5;
    }
    void* tret = NULL;
    pthread_join(th, &tret);
    if (tret != NULL) {
        fprintf(stderr, "worker_fork_exec failed: %p\n", tret);
        return 6;
    }

    // fchdir() + relative open() + O_CREAT(0400) fakeroot + inotify_add_watch().
    mkdir("/tmp/plx_fchdir", 0755);
    int dfd = open("/tmp/plx_fchdir", O_RDONLY | O_DIRECTORY);
    if (dfd < 0 || fchdir(dfd) != 0) {
        perror("fchdir");
        return 7;
    }
    close(dfd);
    int fd = open("ro.txt", O_CREAT | O_RDWR | O_TRUNC, 0400);
    if (fd < 0) {
        perror("open ro.txt");
        return 8;
    }
    if (write(fd, "OK", 2) != 2) {
        perror("write ro.txt");
        return 9;
    }
    close(fd);
    struct stat sb;
    if (stat("/tmp/plx_fchdir/ro.txt", &sb) != 0 || (sb.st_mode & 0777) != 0400) {
        fprintf(stderr, "stat ro.txt mode mismatch: %o\n", (unsigned)(sb.st_mode & 0777));
        return 10;
    }
    int ifd = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (ifd < 0) {
        perror("inotify_init1");
        return 11;
    }
    int wd = inotify_add_watch(ifd, "/tmp/plx_fchdir", IN_CREATE | IN_MODIFY);
    if (wd < 0) {
        perror("inotify_add_watch");
        close(ifd);
        return 12;
    }
    close(ifd);
    unlink("/tmp/plx_fchdir/ro.txt");
    rmdir("/tmp/plx_fchdir");

    printf("SPAWN_VFORK_PASS\n");
    return 0;
}

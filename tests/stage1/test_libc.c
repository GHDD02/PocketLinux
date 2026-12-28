#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/auxv.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

static _Thread_local int value = 11;
static pthread_barrier_t barrier;
static volatile sig_atomic_t delivered;

static void handler(int sig) {
    delivered = sig;
}

static void *worker(void *arg) {
    int id = *(int *)arg;
    assert(value == 11);
    value = id;
    errno = id;
    pthread_barrier_wait(&barrier);
    assert(value == id && errno == id);
    int fd = open("/bin/true", O_RDONLY);
    assert(fd >= 0);
    close(fd);
    assert(value == id);
    return NULL;
}

static void run_by_fd(void) {
    int fd = open("/bin/sh", O_RDONLY | O_CLOEXEC);
    assert(fd >= 0);
    pid_t pid = fork();
    assert(pid >= 0);
    if (pid == 0) {
        char *const argv[] = {"sh", "-c", "test \"$PLX_EXEC\" = passed && exit 42", NULL};
        char *const env[] = {"PLX_EXEC=passed", NULL};
        execveat(fd, "", argv, env, AT_EMPTY_PATH);
        perror("execveat");
        _exit(127);
    }
    close(fd);
    int status;
    assert(waitpid(pid, &status, 0) == pid);
    assert(WIFEXITED(status) && WEXITSTATUS(status) == 42);
}

int main(void) {
    long page = sysconf(_SC_PAGESIZE);
    assert(page > 0 && (unsigned long)page == getauxval(AT_PAGESZ));
    char *buf = mmap(NULL, 2 * page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(buf != MAP_FAILED);
    memset(buf, 1, 2 * page);
    assert(mprotect(buf + page, page, PROT_READ) == 0);
    assert(buf[2 * page - 1] == 1);
    assert(munmap(buf, 2 * page) == 0);
    assert(signal(SIGUSR1, handler) != SIG_ERR);
    assert(raise(SIGUSR1) == 0 && delivered == SIGUSR1);
    pthread_t threads[3];
    int ids[] = {41, 42, 43};
    value = 23;
    assert(pthread_barrier_init(&barrier, NULL, 3) == 0);
    for (int i = 0; i < 3; ++i)
        assert(pthread_create(&threads[i], NULL, worker, &ids[i]) == 0);
    for (int i = 0; i < 3; ++i)
        assert(pthread_join(threads[i], NULL) == 0);
    assert(pthread_barrier_destroy(&barrier) == 0);
    assert(value == 23);
    run_by_fd();
    printf("LIBC_PASS pagesize=%ld tls signals execveat\n", page);
    return 0;
}

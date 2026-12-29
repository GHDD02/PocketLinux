#define _GNU_SOURCE
#include <assert.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

// Firefox ESR installs a 16 KiB alternate signal stack in worker threads.
// Guard both ends so an overflow fails here instead of corrupting the heap.
enum { STACK_BYTES = 16384, WORKERS = 8 };
static pthread_barrier_t start;

static void *worker(void *unused) {
    long page = sysconf(_SC_PAGESIZE);
    size_t bytes = STACK_BYTES + 2 * page;
    char *area = mmap(NULL, bytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    assert(area != MAP_FAILED);
    assert(mprotect(area + page, STACK_BYTES, PROT_READ | PROT_WRITE) == 0);
    stack_t stack = {.ss_sp = area + page, .ss_size = STACK_BYTES}, old, current;
    assert(sigaltstack(&stack, &old) == 0);
    pthread_barrier_wait(&start);
    for (int i = 0; i < 32; ++i) {
        char path[128], target[128];
        snprintf(path, sizeof(path), "/proc/self/task/%d/stat", gettid());
        int fd = open(path, O_RDONLY);
        assert(fd >= 0);
        close(fd);
        fd = open("/bin", O_DIRECTORY | O_RDONLY);
        assert(fd >= 0);
        struct stat st;
        assert(fstatat(fd, "true", &st, 0) == 0 && S_ISREG(st.st_mode));
        close(fd);
        assert(readlink("/proc/self/exe", target, sizeof(target)) > 0);
    }
    assert(sigaltstack(&old, &current) == 0);
    assert(current.ss_sp == stack.ss_sp && current.ss_size == STACK_BYTES);
    assert(munmap(area, bytes) == 0);
    return NULL;
}

int main(void) {
    pthread_t workers[WORKERS];
    assert(pthread_barrier_init(&start, NULL, WORKERS) == 0);
    for (int i = 0; i < WORKERS; ++i) assert(!pthread_create(&workers[i], NULL, worker, NULL));
    for (int i = 0; i < WORKERS; ++i) assert(!pthread_join(workers[i], NULL));
    assert(!pthread_barrier_destroy(&start));
    puts("ALTSTACK_PASS 16 KiB guarded stacks, concurrent path operations");
}

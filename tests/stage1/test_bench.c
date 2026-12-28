#include <fcntl.h>
#include <stdio.h>
#include <time.h>
#include <unistd.h>

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}

int main(void) {
    const int N = 100000;
    int fd = open("/dev/null", O_RDONLY);
    if (fd < 0) { perror("open /dev/null"); return 1; }

    char buf[16];
    double t0 = now_ms();
    volatile long acc = 0;
    for (int i = 0; i < N; ++i) {
        acc += getpid();
        if (read(fd, buf, sizeof(buf)) < 0) { perror("read"); return 1; }
    }
    double elapsed = now_ms() - t0;
    close(fd);
    printf("BENCH_PASS iterations=%d elapsed_ms=%.2f (hot-path getpid+read)\n", N, elapsed);
    (void)acc;
    return 0;
}

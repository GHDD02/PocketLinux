#include <errno.h>
#include <linux/futex.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <bit>

#include "../../driver/common/sound.hpp"

using namespace sound;

namespace {
Shared* g_shared = nullptr;
volatile sig_atomic_t g_stop = 0;

void on_term(int) { g_stop = 1; }

long futex(std::atomic<uint32_t>& w, int op, uint32_t val, const timespec* ts = nullptr) {
    return syscall(SYS_futex, reinterpret_cast<uint32_t*>(&w), op, val, ts, nullptr, 0);
}

float fval(const std::atomic<uint32_t>& bits) {
    return std::bit_cast<float>(bits.load(std::memory_order_relaxed));
}

void mix_period(Frame* out, uint32_t n) {
    memset(out, 0, n * sizeof(Frame));
    for (uint32_t i = 0; i < kStreams; ++i) {
        Stream& s = g_shared->streams[i];
        if (!s.pid.load() || !s.running.load() || s.recording.load()) continue;
        uint64_t at = s.read.load(std::memory_order_relaxed);
        uint64_t there = s.written.load(std::memory_order_acquire);
        uint32_t k = there > at ? static_cast<uint32_t>(std::min<uint64_t>(n, there - at)) : 0;
        const Frame* r = sound::ring(g_shared, i);
        float gl = fval(s.gain[0]), gr = fval(s.gain[1]);
        for (uint32_t j = 0; j < k; ++j) {
            const Frame& f = r[(at + j) % kRingFrames];
            out[j].left += f.left * gl;
            out[j].right += f.right * gr;
        }
        s.read.compare_exchange_strong(at, at + k, std::memory_order_release);
    }
}

uint64_t now_ns() {
    struct timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<uint64_t>(t.tv_sec) * 1000000000ull + static_cast<uint64_t>(t.tv_nsec);
}
}  // namespace

int main() {
    signal(SIGTERM, on_term);
    signal(SIGINT, on_term);
    void* p = mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_SHARED, 3, 0);
    if (p == MAP_FAILED) {
        perror("[mock_sound] mmap fd 3");
        return 1;
    }
    g_shared = static_cast<Shared*>(p);
    g_shared->wanted.store(0, std::memory_order_release);
    g_shared->alive.store(1, std::memory_order_release);

    const char* out_path = getenv("PLX_SOUND_RESULT");
    uint64_t total_nonzero = 0;
    double sum_sq = 0.0;
    uint64_t start = now_ns();
    uint64_t idle_since = 0;

    Frame buf[kPeriod];
    while (!g_stop && now_ns() - start < 6000000000ull) {
        mix_period(buf, kPeriod);
        g_shared->tick.fetch_add(1, std::memory_order_release);
        futex(g_shared->tick, FUTEX_WAKE, 0x7FFFFFFF);

        uint64_t nz = 0;
        for (uint32_t i = 0; i < kPeriod; ++i) {
            double l = buf[i].left;
            double r = buf[i].right;
            if (fabs(l) > 1e-4 || fabs(r) > 1e-4) {
                ++nz;
                sum_sq += 0.5 * (l * l + r * r);
            }
        }
        total_nonzero += nz;

        bool any_active = false;
        for (const Stream& s : g_shared->streams) {
            if (s.pid.load() && s.running.load()) { any_active = true; break; }
        }
        if (total_nonzero >= 4000 && !any_active) {
            if (idle_since == 0) idle_since = now_ns();
            else if (now_ns() - idle_since > 200000000ull) break;
        } else {
            idle_since = 0;
        }
        usleep(10000);
    }

    double rms = total_nonzero > 0 ? sqrt(sum_sq / static_cast<double>(total_nonzero)) : 0.0;
    const char* verdict = (total_nonzero >= 4000 && rms > 0.1) ? "SOUND_DAEMON_PASS" : "SOUND_DAEMON_FAIL";
    char line[256];
    snprintf(line, sizeof(line), "frames=%llu rms=%.4f %s\n",
             static_cast<unsigned long long>(total_nonzero), rms, verdict);
    if (out_path && out_path[0]) {
        FILE* f = fopen(out_path, "w");
        if (f) { fputs(line, f); fclose(f); }
    }
    fprintf(stderr, "[mock_sound] %s", line);
    g_shared->alive.store(0, std::memory_order_release);
    return (total_nonzero >= 4000 && rms > 0.1) ? 0 : 2;
}

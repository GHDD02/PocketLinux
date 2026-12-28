// ALSA external PCM ioplug module bridging Debian 13 audio to PocketLinux's
// libpntsound.so AAudio mixer via /run/pocket/sound.shm (driver/common/sound.hpp).
// Built with -nostdlib++ -fno-exceptions -fno-rtti so it has zero libstdc++ dependency.
#ifndef PIC
#define PIC 1
#endif
#include <alsa/asoundlib.h>
#include <alsa/pcm_external.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/futex.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>

#include "../../driver/common/sound.hpp"

namespace {

constexpr const char* kSoundShmPath = "/run/pocket/sound.shm";
constexpr const char* kControlSockPath = "/run/pocket/control.sock";
constexpr uint32_t kOneFloatBits = 0x3F800000u;  // 1.0f

struct PocketPcm {
    snd_pcm_ioplug_t io;
    int shm_fd;
    int tfd;
    sound::Shared* shared;
    int slot;
    bool recording;
    uint64_t start_pos;
};

void futex_wake_all(std::atomic<uint32_t>& w) {
    syscall(SYS_futex, reinterpret_cast<uint32_t*>(&w), FUTEX_WAKE, 0x7FFFFFFF, nullptr, nullptr, 0);
}

void futex_wait_ms(std::atomic<uint32_t>& w, uint32_t expected, long ms) {
    struct timespec ts{};
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    syscall(SYS_futex, reinterpret_cast<uint32_t*>(&w), FUTEX_WAIT, expected, &ts, nullptr, 0);
}

void arm_timer(PocketPcm* p, bool on) {
    if (p->tfd < 0) return;
    struct itimerspec its{};
    if (on) {
        its.it_value.tv_nsec = 10000000L;     // 10 ms period
        its.it_interval.tv_nsec = 10000000L;
    }
    timerfd_settime(p->tfd, 0, &its, nullptr);
}

void notify_host_sound(bool recording) {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return;
    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, kControlSockPath, sizeof(addr.sun_path) - 1);
    if (connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) == 0) {
        const char* msg = recording ? "sound record\n" : "sound\n";
        ssize_t ignored = write(fd, msg, strlen(msg));
        (void)ignored;
    }
    close(fd);
}

void wake_daemon(PocketPcm* p) {
    p->shared->wake.fetch_add(1, std::memory_order_release);
    futex_wake_all(p->shared->wake);
    if (p->shared->alive.load(std::memory_order_acquire) == 0) {
        p->shared->wanted.store(1, std::memory_order_release);
        notify_host_sound(p->recording);
    }
}

int pocket_start(snd_pcm_ioplug_t* io) {
    auto* p = static_cast<PocketPcm*>(io->private_data);
    sound::Stream& s = p->shared->streams[p->slot];
    s.running.store(1, std::memory_order_release);
    arm_timer(p, true);
    wake_daemon(p);
    return 0;
}

int pocket_stop(snd_pcm_ioplug_t* io) {
    auto* p = static_cast<PocketPcm*>(io->private_data);
    sound::Stream& s = p->shared->streams[p->slot];
    s.running.store(0, std::memory_order_release);
    arm_timer(p, false);
    p->shared->wake.fetch_add(1, std::memory_order_release);
    futex_wake_all(p->shared->wake);
    return 0;
}

int pocket_prepare(snd_pcm_ioplug_t* io) {
    auto* p = static_cast<PocketPcm*>(io->private_data);
    sound::Stream& s = p->shared->streams[p->slot];
    s.running.store(0, std::memory_order_release);
    arm_timer(p, false);
    s.written.store(0, std::memory_order_release);
    s.read.store(0, std::memory_order_release);
    p->start_pos = 0;
    return 0;
}

int pocket_drain(snd_pcm_ioplug_t* io) {
    auto* p = static_cast<PocketPcm*>(io->private_data);
    sound::Stream& s = p->shared->streams[p->slot];
    if (!p->recording) {
        if (s.running.load(std::memory_order_acquire) == 0) {
            s.running.store(1, std::memory_order_release);
            wake_daemon(p);
        }
        struct timespec t0{}, now{};
        clock_gettime(CLOCK_MONOTONIC, &t0);
        for (;;) {
            uint64_t w = s.written.load(std::memory_order_acquire);
            uint64_t r = s.read.load(std::memory_order_acquire);
            if (r >= w) break;
            clock_gettime(CLOCK_MONOTONIC, &now);
            long elapsed_ms = (now.tv_sec - t0.tv_sec) * 1000L + (now.tv_nsec - t0.tv_nsec) / 1000000L;
            if (elapsed_ms > 3000) break;
            uint32_t tick = p->shared->tick.load(std::memory_order_acquire);
            futex_wait_ms(p->shared->tick, tick, 15);
        }
    }
    return pocket_stop(io);
}

int pocket_poll_count(snd_pcm_ioplug_t*) {
    return 1;
}

int pocket_poll_fds(snd_pcm_ioplug_t* io, struct pollfd* pfds, unsigned int space) {
    auto* p = static_cast<PocketPcm*>(io->private_data);
    if (space < 1 || p->tfd < 0) return 0;
    pfds[0].fd = p->tfd;
    pfds[0].events = POLLIN;
    return 1;
}

int pocket_poll_revents(snd_pcm_ioplug_t* io, struct pollfd* pfds, unsigned int nfds, unsigned short* revents) {
    auto* p = static_cast<PocketPcm*>(io->private_data);
    *revents = 0;
    if (nfds >= 1 && (pfds[0].revents & POLLIN)) {
        uint64_t exp = 0;
        ssize_t ignored = read(p->tfd, &exp, sizeof(exp));
        (void)ignored;
        *revents = p->recording ? POLLIN : POLLOUT;
    }
    return 0;
}

snd_pcm_sframes_t pocket_pointer(snd_pcm_ioplug_t* io) {
    auto* p = static_cast<PocketPcm*>(io->private_data);
    sound::Stream& s = p->shared->streams[p->slot];
    if (io->buffer_size == 0) return 0;
    uint64_t pos = p->recording
        ? s.written.load(std::memory_order_acquire)
        : s.read.load(std::memory_order_acquire);
    return static_cast<snd_pcm_sframes_t>((pos - p->start_pos) % io->buffer_size);
}

inline uint8_t* sample_ptr(const snd_pcm_channel_area_t* area, snd_pcm_uframes_t frame) {
    return static_cast<uint8_t*>(area->addr) + (area->first + frame * area->step) / 8;
}

snd_pcm_sframes_t pocket_transfer(snd_pcm_ioplug_t* io,
                                  const snd_pcm_channel_area_t* areas,
                                  snd_pcm_uframes_t offset,
                                  snd_pcm_uframes_t size) {
    auto* p = static_cast<PocketPcm*>(io->private_data);
    sound::Stream& s = p->shared->streams[p->slot];
    sound::Frame* ring = sound::ring(p->shared, static_cast<uint32_t>(p->slot));

    if (!p->recording) {
        if (s.running.load(std::memory_order_acquire) == 0) {
            s.running.store(1, std::memory_order_release);
            arm_timer(p, true);
            wake_daemon(p);
        } else if (p->shared->alive.load(std::memory_order_acquire) == 0) {
            wake_daemon(p);
        }

        uint64_t w = s.written.load(std::memory_order_relaxed);
        uint64_t r = s.read.load(std::memory_order_acquire);
        uint64_t used = (w >= r) ? (w - r) : 0;
        uint64_t avail = (used < sound::kRingFrames) ? (sound::kRingFrames - used) : 0;

        if (avail == 0) {
            if (io->nonblock) return -EAGAIN;
            uint32_t tick = p->shared->tick.load(std::memory_order_acquire);
            futex_wait_ms(p->shared->tick, tick, 15);
            r = s.read.load(std::memory_order_acquire);
            used = (w >= r) ? (w - r) : 0;
            avail = (used < sound::kRingFrames) ? (sound::kRingFrames - used) : 0;
            if (avail == 0) return 0;
        }

        snd_pcm_uframes_t n = static_cast<snd_pcm_uframes_t>(std::min<uint64_t>(size, avail));
        if (io->format == SND_PCM_FORMAT_FLOAT_LE) {
            for (snd_pcm_uframes_t i = 0; i < n; ++i) {
                float l = 0.0f, rv = 0.0f;
                memcpy(&l, sample_ptr(&areas[0], offset + i), sizeof(float));
                memcpy(&rv, sample_ptr(&areas[1], offset + i), sizeof(float));
                ring[(w + i) % sound::kRingFrames] = {l, rv};
            }
        } else if (io->format == SND_PCM_FORMAT_S16_LE) {
            constexpr float kScale = 1.0f / 32768.0f;
            for (snd_pcm_uframes_t i = 0; i < n; ++i) {
                int16_t l = 0, rv = 0;
                memcpy(&l, sample_ptr(&areas[0], offset + i), sizeof(int16_t));
                memcpy(&rv, sample_ptr(&areas[1], offset + i), sizeof(int16_t));
                ring[(w + i) % sound::kRingFrames] = {l * kScale, rv * kScale};
            }
        } else {
            return -EINVAL;
        }
        s.written.store(w + n, std::memory_order_release);
        return static_cast<snd_pcm_sframes_t>(n);
    } else {
        uint64_t r = s.read.load(std::memory_order_relaxed);
        uint64_t w = s.written.load(std::memory_order_acquire);
        uint64_t avail = (w > r) ? (w - r) : 0;
        if (avail == 0) {
            if (io->nonblock) return -EAGAIN;
            uint32_t tick = p->shared->tick.load(std::memory_order_acquire);
            futex_wait_ms(p->shared->tick, tick, 15);
            w = s.written.load(std::memory_order_acquire);
            avail = (w > r) ? (w - r) : 0;
            if (avail == 0) return 0;
        }
        snd_pcm_uframes_t n = static_cast<snd_pcm_uframes_t>(std::min<uint64_t>(size, avail));
        if (io->format == SND_PCM_FORMAT_FLOAT_LE) {
            for (snd_pcm_uframes_t i = 0; i < n; ++i) {
                const sound::Frame& f = ring[(r + i) % sound::kRingFrames];
                memcpy(sample_ptr(&areas[0], offset + i), &f.left, sizeof(float));
                memcpy(sample_ptr(&areas[1], offset + i), &f.right, sizeof(float));
            }
        } else if (io->format == SND_PCM_FORMAT_S16_LE) {
            for (snd_pcm_uframes_t i = 0; i < n; ++i) {
                const sound::Frame& f = ring[(r + i) % sound::kRingFrames];
                int16_t l = static_cast<int16_t>(std::clamp(f.left, -1.0f, 1.0f) * 32767.0f);
                int16_t rv = static_cast<int16_t>(std::clamp(f.right, -1.0f, 1.0f) * 32767.0f);
                memcpy(sample_ptr(&areas[0], offset + i), &l, sizeof(int16_t));
                memcpy(sample_ptr(&areas[1], offset + i), &rv, sizeof(int16_t));
            }
        } else {
            return -EINVAL;
        }
        s.read.store(r + n, std::memory_order_release);
        return static_cast<snd_pcm_sframes_t>(n);
    }
}

int pocket_close(snd_pcm_ioplug_t* io) {
    auto* p = static_cast<PocketPcm*>(io->private_data);
    if (p) {
        arm_timer(p, false);
        if (p->tfd >= 0) close(p->tfd);
        if (p->shared && p->slot >= 0) {
            sound::Stream& s = p->shared->streams[p->slot];
            s.running.store(0, std::memory_order_release);
            s.pid.store(0, std::memory_order_release);
            p->shared->wake.fetch_add(1, std::memory_order_release);
            futex_wake_all(p->shared->wake);
        }
        if (p->shared && p->shared != MAP_FAILED) munmap(p->shared, sound::kSize);
        if (p->shm_fd >= 0) close(p->shm_fd);
        free(p);
    }
    return 0;
}

snd_pcm_ioplug_callback_t make_callbacks() {
    snd_pcm_ioplug_callback_t cb{};
    cb.start = pocket_start;
    cb.stop = pocket_stop;
    cb.pointer = pocket_pointer;
    cb.transfer = pocket_transfer;
    cb.close = pocket_close;
    cb.prepare = pocket_prepare;
    cb.drain = pocket_drain;
    cb.poll_descriptors_count = pocket_poll_count;
    cb.poll_descriptors = pocket_poll_fds;
    cb.poll_revents = pocket_poll_revents;
    return cb;
}

const snd_pcm_ioplug_callback_t kCallbacks = make_callbacks();

int pocket_set_constraints(PocketPcm* p) {
    static const unsigned int kAccess[] = {
        SND_PCM_ACCESS_RW_INTERLEAVED,
        SND_PCM_ACCESS_MMAP_INTERLEAVED,
    };
    static const unsigned int kFormats[] = {
        SND_PCM_FORMAT_FLOAT_LE,
        SND_PCM_FORMAT_S16_LE,
    };
    int err;
    if ((err = snd_pcm_ioplug_set_param_list(&p->io, SND_PCM_IOPLUG_HW_ACCESS, 2, kAccess)) < 0) return err;
    if ((err = snd_pcm_ioplug_set_param_list(&p->io, SND_PCM_IOPLUG_HW_FORMAT, 2, kFormats)) < 0) return err;
    if ((err = snd_pcm_ioplug_set_param_minmax(&p->io, SND_PCM_IOPLUG_HW_CHANNELS, 2, 2)) < 0) return err;
    if ((err = snd_pcm_ioplug_set_param_minmax(&p->io, SND_PCM_IOPLUG_HW_RATE, sound::kRate, sound::kRate)) < 0) return err;
    if ((err = snd_pcm_ioplug_set_param_minmax(&p->io, SND_PCM_IOPLUG_HW_PERIOD_BYTES,
                                               sound::kPeriod * 4, sound::kPeriod * 32)) < 0) return err;
    if ((err = snd_pcm_ioplug_set_param_minmax(&p->io, SND_PCM_IOPLUG_HW_PERIODS, 2, 16)) < 0) return err;
    return 0;
}

}  // namespace

extern "C" {

SND_PCM_PLUGIN_DEFINE_FUNC(pocket) {
    (void)root;
    (void)conf;
    int fd = open(kSoundShmPath, O_RDWR | O_CLOEXEC);
    if (fd < 0) {
        SNDERR("pocket: cannot open %s: %s", kSoundShmPath, strerror(errno));
        return -errno;
    }
    void* mem = mmap(nullptr, sound::kSize, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        int e = errno;
        close(fd);
        SNDERR("pocket: mmap failed: %s", strerror(e));
        return -e;
    }
    auto* shared = static_cast<sound::Shared*>(mem);
    uint32_t my_pid = static_cast<uint32_t>(getpid());
    int slot = -1;
    for (uint32_t i = 0; i < sound::kStreams; ++i) {
        uint32_t expected = 0;
        if (shared->streams[i].pid.compare_exchange_strong(expected, my_pid, std::memory_order_acq_rel)) {
            slot = static_cast<int>(i);
            break;
        }
    }
    if (slot < 0) {
        munmap(mem, sound::kSize);
        close(fd);
        return -EBUSY;
    }

    auto* p = static_cast<PocketPcm*>(calloc(1, sizeof(PocketPcm)));
    if (!p) {
        shared->streams[slot].pid.store(0, std::memory_order_release);
        munmap(mem, sound::kSize);
        close(fd);
        return -ENOMEM;
    }
    p->shm_fd = fd;
    p->tfd = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
    p->shared = shared;
    p->slot = slot;
    p->recording = (stream == SND_PCM_STREAM_CAPTURE);

    sound::Stream& s = shared->streams[slot];
    s.recording.store(p->recording ? 1u : 0u, std::memory_order_release);
    s.running.store(0, std::memory_order_release);
    s.restart.store(0, std::memory_order_release);
    s.gain[0].store(kOneFloatBits, std::memory_order_relaxed);
    s.gain[1].store(kOneFloatBits, std::memory_order_relaxed);
    s.written.store(0, std::memory_order_release);
    s.read.store(0, std::memory_order_release);

    p->io.version = SND_PCM_IOPLUG_VERSION;
    p->io.name = "PocketLinux Audio Bridge";
    p->io.mmap_rw = 0;
    p->io.callback = &kCallbacks;
    p->io.private_data = p;

    int err = snd_pcm_ioplug_create(&p->io, name, stream, mode);
    if (err < 0) {
        pocket_close(&p->io);
        return err;
    }
    if ((err = pocket_set_constraints(p)) < 0) {
        snd_pcm_ioplug_delete(&p->io);
        return err;
    }
    *pcmp = p->io.pcm;
    return 0;
}

SND_PCM_PLUGIN_SYMBOL(pocket);

}  // extern "C"

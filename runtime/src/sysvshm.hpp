#pragma once

#include <atomic>
#include <stddef.h>
#include <stdint.h>

namespace plx {

// Shared between runtimes launched by one display host. The kernel zeroes the
// session memfd once. A standalone console uses an anonymous shared mapping.
constexpr size_t kMaxShmSlots = 256;

struct ShmSlot {
    uint32_t used;
    int32_t key;
    int32_t shmid;
    uint32_t mode;
    uint32_t uid;
    uint32_t gid;
    uint32_t cuid;
    uint32_t cgid;
    int32_t cpid;
    int32_t lpid;
    uint32_t marked_rm;
    uint32_t nattch;
    uint64_t size;
};

struct ShmTable {
    std::atomic<uint32_t> lock;
    int32_t next_id;
    ShmSlot slots[kMaxShmSlots];
};

bool sysvshm_init(int fd);
void sysvshm_detach_all();

long sys_shmget(int key, size_t size, int shmflg);
long sys_shmat(int shmid, const void* shmaddr, int shmflg);
long sys_shmdt(const void* shmaddr);
long sys_shmctl(int shmid, int cmd, void* buf);

}  // namespace plx

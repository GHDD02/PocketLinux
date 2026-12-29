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

// A client announces the virtual identity used at connect() to other
// runtimes in this desktop only. Include the PID in both words so a slot
// collision cannot attribute one process's IDs to another.
struct UnixPeer {
    std::atomic<uint64_t> uid;
    std::atomic<uint64_t> gid;
};
constexpr size_t kPeerSlots = 512;

// Names of AF_UNIX clients in this session. A busy slot must never block
// a nested syscall handler. Long names and collisions fall back to procfs.
struct PeerImage {
    std::atomic<uint32_t> busy;
    uint32_t pid;
    char path[512];
};

struct ShmTable {
    std::atomic<uint32_t> lock;
    int32_t next_id;
    ShmSlot slots[kMaxShmSlots];
    UnixPeer peers[kPeerSlots];
    PeerImage images[kPeerSlots];
};

bool sysvshm_init(int fd);
void sysvshm_detach_all();
void set_peer_image(uint32_t pid, const char* path);
bool get_peer_image(uint32_t pid, char* out, size_t capacity);

long sys_shmget(int key, size_t size, int shmflg);
long sys_shmat(int shmid, const void* shmaddr, int shmflg);
long sys_shmdt(const void* shmaddr);
long sys_shmctl(int shmid, int cmd, void* buf);

}  // namespace plx

#pragma once

#include <atomic>
#include <stddef.h>
#include <stdint.h>

namespace plx {

constexpr size_t kMaxPath = 4096;
constexpr size_t kMaxRanges = 32;
constexpr size_t kAltStackSize = 256 * 1024;

struct AddrRange {
    uint64_t start;
    uint64_t end;
};

struct ShmTable;

struct PlxState {
    char rootfs[kMaxPath];
    size_t rootfs_len;
    char phone_dir[kMaxPath];
    size_t phone_dir_len;
    char exe_vpath[kMaxPath];
    char cwd_vpath[kMaxPath];

    uint64_t page_size;
    uint64_t hwcap;
    uint64_t hwcap2;
    uint64_t vdso_addr;
    uint64_t clktck;

    AddrRange host_ranges[kMaxRanges];
    size_t host_range_count;
    AddrRange runtime_ranges[kMaxRanges];
    size_t runtime_range_count;

    uint64_t altstack_base;
    uint64_t altstack_size;

    uint32_t vuid;
    uint32_t veuid;
    uint32_t vsuid;
    uint32_t vgid;
    uint32_t vegid;
    uint32_t vsgid;
    uint32_t ngroups;
    uint32_t groups[32];

    std::atomic<uint32_t> creation_mask;
    bool fakeroot;
    bool verbose;
    int log_fd;
    int self_pid;

    ShmTable* shm_table;
    uint64_t shm_table_size;
};

extern PlxState g_state;

}  // namespace plx
